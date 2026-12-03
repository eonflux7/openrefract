#!/usr/bin/env python3
"""Run rend-rewrite input scripts against the Linux client and report one verdict per run.

    tools/rendvk/run.py --suite quick
    tools/rendvk/run.py reload fushe karkand
    tools/rendvk/run.py --show 'terrain maps|stitched' --env BF2_REND_VK_HEIGHTFIELD_CHECK=1 reload
    tools/rendvk/run.py --list

Builds the client first (a no-op when it is up to date), then runs each script in turn through
tools/linux/client.py with a warm cache (the GPU driver's pipeline cache), watches the log itself (fails fast on an unreadable
script, a script TIMEOUT or a crash; stops a run whose log goes silent), checks the run against the
script's header and the default checks, makes a contact sheet of the captures and compares them
with the script's baseline. It prints a few lines per run at the end and exits 0 only when every
run passed. It is meant to run as one background job: no log watching is needed beside it.

Script header lines (comments to the client, read only here):
    #@ map NAME              host this single-player map (--singleplayer-map)
    #@ env NAME=VALUE        extra environment ({session} is replaced by the session directory,
                             {script} by the script's name; --env values too)
    #@ seconds N             hard time limit of the run (default 600)
    #@ expect REGEX          the log must match REGEX at least once
    #@ expect-count N REGEX  the log must match REGEX exactly N times
    #@ reject REGEX          the log must not match REGEX
    #@ show REGEX            print the matching lines in the report
    #@ intros                play the intro movies (no --skip-intros)
    #@ suite NAME...         the suites the script belongs to (--suite NAME runs them)
    #@ realtime              under --soak, keep the 100 fps cap (time-based content, such as a fight)

Script lines run.py resolves before the client reads the script (the expanded copy is
<session>/<script>.script.txt):
    include NAME             tools/rendvk/inc/NAME.txt (join, spawn, quit), its #@ lines included
    unlock-fps               exec game.lockFps 0 (kept capped under --soak for #@ realtime scripts)
    soak-ms N                wait-ms N with --soak or --timing; dropped otherwise
--timing also drops the capture lines.

Default checks for every run: the script loaded; no script TIMEOUT or parse error; no [FRONTIER]
line, abort trace or segmentation fault; exit code 0 within the time limit; every validation count
is 0 errors.

Directories (BF2_AGENT_DIR, default ~/games/openbf2/agent): state/ (a copy of the profile state,
made once from ~/games/openbf2/state), cache/<build>/ (the warm cache: the GPU driver's pipeline
cache, since the Vulkan build compiles no effects; --cold uses a fresh one), runs/<session>/
(reports, sheets and the client's run directories; the newest 30 are kept) and baselines/<script>/
(captures saved with --baseline, compared by later runs).
"""

import argparse
import fcntl
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "tools/rendvk"
HOME = Path.home()
AGENT = Path(os.environ.get("BF2_AGENT_DIR", HOME / "games/openbf2/agent"))
CONTENT = Path(os.environ.get("BF2_GAME_DIR", HOME / "games/openbf2/bf2"))
SOURCE_STATE = HOME / "games/openbf2/state"
MOUNT = Path(os.environ.get("BF2_MOUNT_CMD", HOME / "games/openbf2/mount.sh"))
KEEP_SESSIONS = 30

SCRIPT_LINE = re.compile(r"\[INPUT-SCRIPT\] t=([\d.]+)s frame=(\d+) (.*)$")
STEP = re.compile(r"line (\d+): (.*)$")
DEVICE = re.compile(r"device destroyed after (\d+) presents.*validation: (\d+) errors?, (\d+) warnings?")
VALIDATION = re.compile(r"validation: (\d+) errors?")
SCRIPT_BROKEN = re.compile(r"\[INPUT-SCRIPT\].*(cannot read .*script off|unknown command|unknown key|needs X Y Z)")
SCRIPT_TIMEOUT = re.compile(r"\[INPUT-SCRIPT\].*TIMEOUT after .*script stopped")
CRASH = re.compile(r"\[FRONTIER\]|\[abort-trace\]|Segmentation fault|SIGSEGV")
# The script commands whose step the client reports ("line N: ..."): the last of them marks the
# script's end (a wait-ms or click after it prints nothing).
REPORTED = {"log", "phase", "capture", "exec", "camera", "camera-fov", "camera-off", "wait-log",
            "wait-log-else", "quit"}
CAPTURE_NAME = re.compile(r"^present-\d+-(.*)\.png$")


def log(message):
    print(f"[run.py {datetime.now():%H:%M:%S}] {message}", flush=True)


class Script:
    """One input script, expanded (includes, run.py's own commands), and its #@ header."""

    def __init__(self, spec, args):
        path = Path(spec)
        if not path.is_file():
            path = SCRIPTS / (spec if spec.endswith(".txt") else spec + ".txt")
        if not path.is_file():
            raise SystemExit(f"run.py: no script {spec} (tools/rendvk/run.py --list)")
        self.path = path.resolve()
        self.name = self.path.stem
        self.map, self.seconds, self.intros, self.timeout, self.realtime = None, 600.0, False, 300.0, False
        self.env, self.expect, self.counts, self.reject, self.show, self.suites = {}, [], [], [], [], []
        self.description = ""
        raw = self.expand(self.path, [])
        for number, (line, _) in enumerate(raw, 1):
            if line.startswith("#@"):
                key, _, value = line[2:].strip().partition(" ")
                value = value.strip()
                if key == "map": self.map = value
                elif key == "env": name, _, val = value.partition("="); self.env[name] = val
                elif key == "seconds": self.seconds = float(value)
                elif key == "expect": self.expect.append(value)
                elif key == "expect-count":
                    n, _, rx = value.partition(" ")
                    if (int(n), rx.strip()) not in self.counts: self.counts.append((int(n), rx.strip()))
                elif key == "reject": self.reject.append(value)
                elif key == "show": self.show.append(value)
                elif key == "intros": self.intros = True
                elif key == "realtime": self.realtime = True
                elif key == "suite": self.suites += value.split()
                else: raise SystemExit(f"run.py: {self.path}: unknown header '#@ {key}'")
            elif line.startswith("#"):
                if not self.description and number == 1:
                    self.description = line.lstrip("# ")
        self.raw = raw
        self.args = args

    @staticmethod
    def expand(path, stack):
        """The script's lines with `include NAME` replaced by tools/rendvk/inc/NAME.txt (first) or a
        file beside the script, recursively; each line is (stripped text, source)."""
        if path in stack:
            raise SystemExit(f"run.py: include loop: {' -> '.join(map(str, stack + [path]))}")
        out = []
        for number, raw in enumerate(path.read_text().splitlines(), 1):
            line = raw.strip()
            if line.startswith("include "):
                name = line.split(None, 1)[1].strip()
                name = name if name.endswith(".txt") else name + ".txt"
                found = [c for c in (SCRIPTS / "inc" / name, path.parent / name) if c.is_file() and c != path]
                if not found:
                    raise SystemExit(f"run.py: {path}:{number}: no include {name}")
                out += Script.expand(found[0], stack + [path])
            else:
                out.append((line, f"{path.name}:{number}"))
        return out

    def write(self, target):
        """Writes the script the client runs: run.py's commands resolved for this run's mode
        (unlock-fps, soak-ms; --timing drops the captures). Sets last_line and timeout."""
        args = self.args
        lines, self.last_line, timeouts = [], 0, []
        for line, source in self.raw:
            cmd = line.split()[0] if line and not line.startswith("#") else ""
            if cmd == "unlock-fps":
                keep_lock = self.realtime and args.soak and not args.timing
                line = "# unlock-fps: the frame cap stays (#@ realtime, --soak)" if keep_lock else "exec game.lockFps 0"
            elif cmd == "soak-ms":
                line = f"wait-ms {line.split()[1]}" if (args.soak or args.timing) else f"# {line} (--soak only)"
            elif cmd == "capture" and args.timing:
                line = f"# {line} (--timing: no captures)"
            elif cmd == "timeout":
                timeouts.append(float(line.split()[1]))
            lines.append(line)
            cmd = line.split()[0] if line and not line.startswith("#") else ""
            if cmd in REPORTED:
                self.last_line = len(lines)
        self.timeout = max(timeouts or [300.0])
        target.write_text("\n".join(lines) + "\n")
        return target


class Run:
    """One client run of one script: launch, watch, judge."""

    def __init__(self, script, args, session, name):
        self.script, self.args, self.session, self.name = script, args, session, name
        self.lines, self.phases, self.failures, self.notes = [], [], [], []
        self.dir, self.exit_code, self.stopped, self.duration = None, None, None, 0.0

    def environment(self):
        env = os.environ.copy()
        extra = dict(self.script.env)
        for item in self.args.env:
            name, _, value = item.partition("=")
            extra[name] = value
        for name, value in extra.items():
            env[name] = value.replace("{session}", str(self.session)).replace("{script}", self.name)
        env["BF2_INPUT_SCRIPT"] = str(self.script.write(self.session / f"{self.name}.script.txt"))
        if self.args.timing:
            env["BF2_REND_VK_TIMING"] = str(self.session / f"{self.name}-timing.txt")
        return env

    def command(self, binary, cache):
        cmd = [sys.executable, str(ROOT / "tools/linux/client.py"), str(binary),
               "--content", str(CONTENT), "--state", str(AGENT / "state"),
               "--output-root", str(self.session), "--warm-cache", str(cache),
               "--purpose", f"run.py {self.name}",
               "--seconds", str(self.args.seconds or self.script.seconds),
               "--width", str(self.args.width), "--height", str(self.args.height)]
        if not self.script.intros:
            cmd.append("--skip-intros")
        game_map = self.args.map or self.script.map
        if game_map:
            cmd += ["--singleplayer-map", game_map]
        return cmd

    def execute(self, binary, cache, stop_request):
        out_path = self.session / f"{self.name}.out"
        start = time.monotonic()
        with out_path.open("w") as out:
            proc = subprocess.Popen(self.command(binary, cache), env=self.environment(), cwd=ROOT,
                                    stdout=out, stderr=subprocess.STDOUT, start_new_session=True)
        log_file, offset, pending = None, 0, ""
        last_growth = last_step = time.monotonic()
        script_done_at = None
        stop_reason = None
        while proc.poll() is None:
            time.sleep(0.5)
            now = time.monotonic()
            if self.dir is None:
                match = re.search(r"^Artifacts: (.*)$", out_path.read_text(), re.M)
                if match:
                    self.dir = Path(match.group(1))
                    log_file = self.dir / "client.log"
            if log_file is not None and log_file.exists():
                with log_file.open("rb") as f:
                    f.seek(offset)
                    data = f.read()
                if data:
                    offset += len(data)
                    last_growth = now
                    pending += data.decode("utf-8", "replace")
                    *complete, pending = pending.split("\n")
                    for line in complete:
                        stop = self.take(line)
                        if "[INPUT-SCRIPT]" in line:
                            last_step = now
                            step = STEP.search(line)
                            if step and int(step.group(1)) >= self.script.last_line and script_done_at is None:
                                script_done_at = now
                        stop_reason = stop_reason or stop
            if stop_request():
                stop_reason = stop_reason or "interrupted"
            elif now - last_growth > self.args.stall:
                stop_reason = stop_reason or f"STALL: no log output for {self.args.stall:.0f} s"
            elif now - last_step > self.script.timeout + 60 and script_done_at is None:
                stop_reason = stop_reason or f"STALL: no script step for {now - last_step:.0f} s"
            elif script_done_at is not None and now - script_done_at > 30:
                stop_reason = stop_reason or "script ended; client still running after 30 s"
            if stop_reason:
                self.stopped = stop_reason
                proc.send_signal(signal.SIGTERM)
                try:
                    proc.wait(30)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL)
                    proc.wait()
                break
        self.duration = time.monotonic() - start
        if log_file is not None and log_file.exists():
            with log_file.open("rb") as f:
                f.seek(offset)
                rest = pending + f.read().decode("utf-8", "replace")
            for line in rest.split("\n"):
                if line:
                    self.take(line)
        if self.dir is None:
            self.failures.append("client.py did not start the client: " + out_path.read_text().strip()[-400:])
            return
        try:
            meta = json.loads((self.dir / "run.json").read_text())
            self.exit_code = meta.get("exit_code")
            if meta.get("diagnostic_timeout"):
                self.failures.append(f"hit the {self.args.seconds or self.script.seconds:.0f} s time limit")
        except (OSError, ValueError):
            self.exit_code = proc.returncode

    def take(self, line):
        """Records one log line; returns a reason to stop the run now, if any."""
        self.lines.append(line)
        match = SCRIPT_LINE.search(line)
        if match:
            step = STEP.search(match.group(3))
            if step and step.group(2).startswith("phase "):
                self.phases.append((step.group(2)[6:], float(match.group(1))))
        if SCRIPT_BROKEN.search(line):
            return "script broken: " + line.split("] ", 2)[-1]
        if SCRIPT_TIMEOUT.search(line):
            return "script TIMEOUT: " + line.split("] ", 2)[-1]
        return None

    def judge(self):
        text = "\n".join(self.lines)
        if self.stopped and self.stopped != "script ended; client still running after 30 s":
            self.failures.append(self.stopped)
        broken = self.stopped and self.stopped.startswith("script broken")
        if not broken and not any("[INPUT-SCRIPT]" in l and " loaded " in l for l in self.lines):
            self.failures.append("the script was never loaded")
        crashes = [l for l in self.lines if CRASH.search(l)]
        if crashes:
            self.failures.append("crash/frontier: " + crashes[0].strip()[:300])
        if self.exit_code not in (0, None) and not self.stopped:
            self.failures.append(f"exit code {self.exit_code}")
        for line in self.lines:
            match = VALIDATION.search(line)
            if match and int(match.group(1)):
                self.failures.append("validation errors: " + line.strip()[:300])
        for rx in self.script.expect + self.args.expect:
            if not re.search(rx, text, re.M):
                self.failures.append(f"expected /{rx}/: not found")
        for n, rx in self.script.counts:
            got = len(re.findall(rx, text, re.M))
            if got != n:
                self.failures.append(f"expected /{rx}/ {n} times: {got}")
        for rx in self.script.reject:
            hit = re.search(f".*(?:{rx}).*", text, re.M)
            if hit:
                self.failures.append(f"rejected /{rx}/: {hit.group(0).strip()[:300]}")

    def loads(self):
        """Load times: each 'loading'/'reload' phase to the phase after it."""
        result = []
        for (name, t), (_, t_next) in zip(self.phases, self.phases[1:]):
            if name in ("loading", "reload"):
                result.append(t_next - t)
        return result

    def captures(self):
        if self.dir is None or not (self.dir / "captures").is_dir():
            return []
        found, seen = [], {}
        for path in sorted((self.dir / "captures").glob("present-*.png")):
            match = CAPTURE_NAME.match(path.name)
            label = match.group(1) if match else path.stem
            seen[label] = seen.get(label, 0) + 1
            found.append((label if seen[label] == 1 else f"{label}-{seen[label]}", path))
        return found


def contact_sheet(images, target, columns=4, width=400):
    """Writes a labelled grid of (label, path) images to target as JPEG; returns target or None."""
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        return None
    if not images:
        return None
    thumbs = []
    for label, path in images:
        try:
            with Image.open(path) as image:
                image = image.convert("RGB")
                image.thumbnail((width, width), Image.LANCZOS)
                thumbs.append((label, image.copy()))
        except OSError:
            continue
    if not thumbs:
        return None
    cell_w = max(t.width for _, t in thumbs)
    cell_h = max(t.height for _, t in thumbs) + 16
    rows = (len(thumbs) + columns - 1) // columns
    sheet = Image.new("RGB", (cell_w * min(columns, len(thumbs)), cell_h * rows), (24, 24, 24))
    draw = ImageDraw.Draw(sheet)
    for i, (label, thumb) in enumerate(thumbs):
        x, y = (i % columns) * cell_w, (i // columns) * cell_h
        sheet.paste(thumb, (x, y + 16))
        draw.text((x + 4, y + 2), label, fill=(230, 230, 230))
    sheet.save(target, quality=82)
    return target


def compare(images, baseline, target, threshold):
    """Scores each capture against the baseline's capture of the same label (mean absolute
    difference of 160x100 RGB thumbnails, 0-255). Writes a baseline|current|difference sheet of
    the captures over threshold. Returns (scores, missing, sheet path or None)."""
    try:
        from PIL import Image, ImageChops, ImageStat
    except ImportError:
        return None, [], None
    scores, missing, rows = {}, [], []
    for label, path in images:
        ref = baseline / f"{label}.png"
        if not ref.is_file():
            missing.append(label)
            continue
        with Image.open(ref) as a, Image.open(path) as b:
            a, b = a.convert("RGB"), b.convert("RGB")
            small_a, small_b = a.resize((160, 100), Image.BILINEAR), b.resize((160, 100), Image.BILINEAR)
            score = sum(ImageStat.Stat(ImageChops.difference(small_a, small_b)).mean) / 3
            scores[label] = score
            if score > threshold and len(rows) < 24:  # 8 captures, three images each
                diff = ImageChops.difference(a.resize(b.size), b).point(lambda v: min(255, v * 4))
                rows.extend([(f"{label} baseline", a), (f"{label} now ({score:.1f})", b), (f"{label} x4 diff", diff)])
    sheet = None
    if rows:
        tmp = target.parent / (target.stem + "-tmp")
        tmp.mkdir(exist_ok=True)
        items = []
        for i, (label, image) in enumerate(rows):
            p = tmp / f"{i:03d}.png"
            image.save(p)
            items.append((label, p))
        sheet = contact_sheet(items, target, columns=3)
        shutil.rmtree(tmp, ignore_errors=True)
    return scores, missing, sheet


def ensure_content():
    marker = CONTENT / ".openbf2-linux-test-content.json"
    if not marker.is_file() and MOUNT.is_file():
        log(f"content not mounted; running {MOUNT}")
        subprocess.run(["bash", str(MOUNT)], check=False)
    if not marker.is_file():
        raise SystemExit(f"run.py: {CONTENT} is not a prepared test copy (mounted?)")


def build(build_dir):
    log(f"building bf2_client in {build_dir}")
    proc = subprocess.run(["cmake", "--build", str(build_dir), "--target", "bf2_client", "-j", str(os.cpu_count() or 8)],
                          cwd=ROOT, capture_output=True, text=True)
    if proc.returncode:
        errors = [l for l in proc.stdout.splitlines() if "error" in l.lower() or "FAILED" in l]
        raise SystemExit("run.py: build failed\n" + "\n".join((errors or proc.stdout.splitlines())[-25:]))


def prune(runs):
    sessions = sorted(p for p in runs.iterdir() if p.is_dir())
    for old in sessions[:-KEEP_SESSIONS]:
        shutil.rmtree(old, ignore_errors=True)


def all_scripts(args):
    return [Script(str(path), args) for path in sorted(SCRIPTS.glob("*.txt"))]


def list_scripts(args):
    for s in all_scripts(args):
        extra = " ".join(filter(None, [s.suites and "[" + ",".join(s.suites) + "]", s.map and f"map {s.map}",
                                       s.env and "env " + ",".join(s.env)]))
        print(f"{s.name:18} {extra:58} {s.description[:64]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("scripts", nargs="*", help="script names in tools/rendvk (reload, flyover, ...) or paths")
    parser.add_argument("--list", action="store_true", help="list the scripts and their headers")
    parser.add_argument("--suite", action="append", default=[], metavar="NAME",
                        help="run every script whose '#@ suite' names NAME (quick, maps, features)")
    parser.add_argument("--soak", action="store_true",
                        help="full-length runs: keep soak-ms waits and the frame cap of '#@ realtime' scripts")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "out/build/rend-vk")
    parser.add_argument("--no-build", action="store_true")
    parser.add_argument("--env", action="append", default=[], metavar="NAME=VALUE", help="extra environment, every run")
    parser.add_argument("--map", help="override the scripts' #@ map")
    parser.add_argument("--width", type=int, default=1920, help="window width (the scripts' positions are for 1920x1080)")
    parser.add_argument("--height", type=int, default=1080, help="window height")
    parser.add_argument("--expect", action="append", default=[], metavar="REGEX", help="extra expectation, every run")
    parser.add_argument("--show", action="append", default=[], metavar="REGEX", help="report matching log lines")
    parser.add_argument("--seconds", type=float, help="override the time limit of each run")
    parser.add_argument("--stall", type=float, default=90, help="stop a run whose log is silent this long (s)")
    parser.add_argument("--cold", action="store_true", help="use a fresh cache (measures the driver's pipeline compiles)")
    parser.add_argument("--timing", action="store_true",
                        help="BF2_REND_VK_TIMING per run, summarised by frametimes.py; no captures, soak-ms kept")
    parser.add_argument("--baseline", action="store_true", help="save each run's captures as its script's baseline")
    parser.add_argument("--compare", type=Path, help="baseline directory to compare with (default: the script's)")
    parser.add_argument("--threshold", type=float, default=6.0, help="compare score that counts as different")
    parser.add_argument("--fail-fast", action="store_true", help="stop after the first failed run")
    parser.add_argument("--label", default="", help="a word for the session directory's name")
    args = parser.parse_args()
    if args.list:
        list_scripts(args)
        return 0
    scripts = [Script(s, args) for s in args.scripts]
    for suite in args.suite:
        members = [s for s in all_scripts(args) if suite in s.suites]
        if not members:
            parser.error(f"no script is in suite {suite} (--list shows them)")
        scripts += members
    if not scripts:
        parser.error("name at least one script or --suite (--list shows them)")

    AGENT.mkdir(parents=True, exist_ok=True)
    lock = (AGENT / "run.lock").open("w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        raise SystemExit("run.py: another run.py is running (lock held)")
    running = subprocess.run(["pgrep", "-x", "bf2_client"], capture_output=True, text=True).stdout.split()
    if running:
        raise SystemExit(f"run.py: a bf2_client is already running (pid {' '.join(running)}); not starting")
    ensure_content()
    if not (AGENT / "state").exists():
        shutil.copytree(SOURCE_STATE, AGENT / "state", symlinks=True)
    build_dir = args.build_dir.resolve()
    if not args.no_build:
        build(build_dir)
    binary = build_dir / "bin_linux/bf2_client"
    if not binary.is_file():
        raise SystemExit(f"run.py: no {binary}")
    runs_root = AGENT / "runs"
    runs_root.mkdir(exist_ok=True)
    prune(runs_root)
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    session = runs_root / "-".join(filter(None, [stamp, args.label or "+".join(args.suite + args.scripts)[:60]]))
    session.mkdir()
    if args.cold:
        cache = session / "cache"
        args.stall = max(args.stall, 240)  # a cold start compiles every pipeline in the driver
    else:
        cache = AGENT / "cache" / build_dir.name
    cache.mkdir(parents=True, exist_ok=True)

    interrupted = []
    def on_signal(signum, _frame):
        interrupted.append(signum)
    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)

    log(f"session {session}")
    results, names = [], {}
    for script in scripts:
        if interrupted:
            break
        names[script.name] = names.get(script.name, 0) + 1
        name = script.name if names[script.name] == 1 else f"{script.name}-{names[script.name]}"
        run = Run(script, args, session, name)
        log(f"{name}: start ({args.map or script.map or 'menu'})")
        run.execute(binary, cache, lambda: bool(interrupted))
        run.judge()
        results.append(run)
        log(f"{name}: {'PASS' if not run.failures else 'FAIL'} after {run.duration:.0f} s")
        if run.failures and args.fail_fast:
            break

    report = []
    report.append(f"run.py session {session}")
    report.append(f"binary {binary} ({'built' if not args.no_build else 'not rebuilt'}), cache "
                  f"{'cold' if args.cold else 'warm: ' + str(cache)}")
    summary = []
    for run in results:
        verdict = "PASS" if not run.failures else "FAIL"
        device = [DEVICE.search(l) for l in run.lines]
        device = [m for m in device if m]
        loads = run.loads()
        head = f"{verdict}  {run.name}  {args.map or run.script.map or 'menu'}  {run.duration:.0f} s"
        if loads:
            head += "  load " + ", ".join(f"{t:.1f}" for t in loads) + " s"
        if device:
            head += "  " + "; ".join(f"{m.group(1)} presents, validation {m.group(2)}/{m.group(3)}" for m in device)
        report.append("")
        report.append(head)
        for failure in run.failures:
            report.append(f"    ! {failure}")
        if run.phases:
            report.append("    phases: " + ", ".join(f"{n} {t:.0f}" for n, t in run.phases))
        show = run.script.show + args.show
        if show:
            shown = [l.strip() for l in run.lines if any(re.search(rx, l) for rx in show)]
            for line in shown[:12]:
                report.append(f"    > {line[:240]}")
            if len(shown) > 12:
                report.append(f"    > ... {len(shown) - 12} more")
        if run.stopped:
            report.append(f"    stopped: {run.stopped}")
        if run.failures:
            report.append("    last log lines:")
            for line in run.lines[-15:]:
                report.append(f"      {line[:240]}")
        images = run.captures()
        sheet = contact_sheet(images, session / f"{run.name}-sheet.jpg")
        if sheet:
            report.append(f"    sheet: {sheet} ({len(images)} captures)")
        baseline = args.compare or AGENT / "baselines" / run.script.name
        if images and baseline.is_dir() and not args.baseline:
            scores, missing, diff_sheet = compare(images, baseline, session / f"{run.name}-compare.jpg", args.threshold)
            if scores is not None:
                over = {k: v for k, v in scores.items() if v > args.threshold}
                line = f"    compare vs {baseline}: {len(scores)} captures, {len(over)} over {args.threshold:g}"
                if scores:
                    line += f" (max {max(scores.values()):.1f})"
                report.append(line)
                if over:
                    report.append("      " + ", ".join(f"{k} {v:.1f}" for k, v in sorted(over.items(), key=lambda kv: -kv[1])))
                    report.append(f"      sheet: {diff_sheet}")
                if missing:
                    report.append("      not in baseline: " + ", ".join(missing))
        if args.baseline and images and not run.failures:
            target = AGENT / "baselines" / run.script.name
            shutil.rmtree(target, ignore_errors=True)
            target.mkdir(parents=True)
            for label, path in images:
                shutil.copy2(path, target / f"{label}.png")
            (target / "source.txt").write_text(f"{run.dir}\n")
            report.append(f"    baseline saved: {target}")
        if args.timing and (session / f"{run.name}-timing.txt").is_file():
            proc = subprocess.run([sys.executable, str(SCRIPTS / "frametimes.py"), str(session / f"{run.name}-timing.txt"),
                                   "--skip", "loading,loaded"], capture_output=True, text=True)
            (session / f"{run.name}-frametimes.txt").write_text(proc.stdout + proc.stderr)
            report.append(f"    frame times: {session / (run.name + '-frametimes.txt')}")
        report.append(f"    log: {run.dir / 'client.log' if run.dir else session / (run.name + '.out')}")
        summary.append(dict(name=run.name, script=str(run.script.path), passed=not run.failures,
                            failures=run.failures, duration=run.duration, loads=loads, phases=run.phases,
                            stopped=run.stopped, exit_code=run.exit_code, run_dir=str(run.dir) if run.dir else None))
    skipped = [s.name for s in scripts[len(results):]]
    if skipped:
        report.append("")
        report.append("not run: " + ", ".join(skipped) + (" (interrupted)" if interrupted else " (--fail-fast)"))
    passed = sum(1 for r in results if not r.failures)
    report.append("")
    report.append(f"{passed}/{len(scripts)} passed")
    text = "\n".join(report)
    (session / "report.txt").write_text(text + "\n")
    (session / "report.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(text, flush=True)
    return 0 if passed == len(scripts) else 1


if __name__ == "__main__":
    raise SystemExit(main())
