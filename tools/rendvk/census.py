#!/usr/bin/env python3
"""rend-rewrite: prints the draw and resource census (M1.1, M2.1) as a table.

The D3D9-off stand-in writes the census when BF2_REND_VK_CENSUS=<file> is set
(Code/RendVk/D3D9Off/Census.h). This script resolves each path's stack with addr2line, finds the
first frame outside the stand-in and the forwarding layer (the code that made the call), and
prints one row per path: caller, method, technique, target, calls, frames, calls per frame and
the bytes created or locked (resource creation and locks, M2.1).

With --log, the input script's report lines of the form "log phase NAME" split the run into
phases, and each row lists the phases it appears in. The script counts main-loop frames, which
run ahead of presents while a map loads, so phases are placed by the census's own present lines
in the log. --group merges paths by their owner: the first frame outside the state manager's
wrappers and the native vtable thunks. --skip adds more such pass-through files, to name the
content owner of a load (for example --skip TextureManager.cpp --skip /Metal/D3DX). --methods
keeps only the methods matching a regular expression. --effects names each effect by its source
file, read from the effect cache's request files (<cache>/effects). With --group, queued draws
(RaShader::draw) are also split by the line in Renderer::renderFrame that flushed their queue.
"""
import argparse
import collections
import os
import re
import subprocess
import sys

SKIP = ("/RendVk/D3D9Off/", "/D3D9Forward/", "execinfo", "backtrace")
# Frames that only pass a call on: the state manager's draw and clear wrappers and the native
# vtable thunks. The owner of a path is its first frame outside these.
WRAPPERS = ("RendDX9/StateManager.cpp", "RendDX9Abi/NativeVtable.h")


def parse(path):
    presents, paths, cur = 0, [], None
    for line in open(path):
        line = line.rstrip("\n")
        if line.startswith("presents "):
            presents = int(line.split()[1])
        elif line.startswith("path "):
            f = line.split()
            cur = dict(id=int(f[1]), calls=int(f[3]), nframes=int(f[5]),
                       bytes=int(f[7]) if len(f) > 7 else 0)
            paths.append(cur)
        elif line.startswith("  method "):
            cur["method"] = line[9:]
        elif line.startswith("  technique "):
            cur["technique"] = line[12:]
        elif line.startswith("  target "):
            cur["target"] = line[9:]
        elif line.startswith("  stack"):
            cur["stack"] = [tuple(a.rsplit("+0x", 1)) for a in line.split()[1:]]
        elif line.startswith("  counts"):
            cur["counts"] = [tuple(map(int, c.split(":"))) for c in line.split()[1:]]
    return presents, paths


def resolve(paths):
    """Maps (module, offset) to a list of (function, file:line), innermost inlined frame first."""
    by_module = collections.defaultdict(set)
    for p in paths:
        for module, off in p["stack"]:
            by_module[module].add(int(off, 16))
    out = {}
    for module, offs in by_module.items():
        if module == "?" or not os.path.exists(module):
            continue
        offs = sorted(offs)
        # Return addresses point after the call; step back one byte into it.
        text = subprocess.run(["addr2line", "-a", "-f", "-C", "-i", "-e", module] + ["0x%x" % (o - 1) for o in offs],
                              capture_output=True, text=True, check=True).stdout.splitlines()
        i, cur = 0, None
        while i < len(text):
            if re.fullmatch(r"0x[0-9a-f]+", text[i]):
                cur = []
                out[(module, int(text[i], 16) + 1)] = cur
                i += 1
            else:
                cur.append((text[i], text[i + 1] if i + 1 < len(text) else "?"))
                i += 2
    return out


def short_file(f):
    f = f.split(" (discriminator")[0]
    for root in ("/Code/BF2/", "/Code/RendVk/", "/Code/"):
        if root in f:
            return f.split(root, 1)[1]
    return os.path.basename(f)


def short_func(fn):
    fn = re.sub(r"\(.*\)( const)?$", "", fn)
    return re.sub(r"^(dice::hfe::|dice::)", "", fn)


def caller(p, frames):
    chain = []
    for module, off in p["stack"]:
        for fn, loc in frames.get((module, int(off, 16)), [("??", "??:0")]):
            if any(s in loc for s in SKIP) or fn.startswith("backtrace"):
                continue
            chain.append((short_func(fn), short_file(loc)))
    return chain


def owner(chain, skip=()):
    for i, (fn, loc) in enumerate(chain):
        if any(w in loc for w in WRAPPERS + tuple(skip)):
            continue
        # A native slot's body is inlined into its thunk: name it by its source line.
        if fn.startswith("renddx9abi::"):
            return "native slot at " + loc, loc
        # Queue playback: name the renderFrame line that flushed the queue.
        if "RaShader::draw" in fn:
            for fn2, loc2 in chain[i + 1:]:
                if "Renderer::renderFrame" in fn2 or "roadQueuePass" in fn2:
                    return "%s from %s" % (fn, short_func(fn2).split("::")[-1]), "%s, %s" % (loc.split(":")[0], loc2)
        return fn, loc
    return chain[0] if chain else ("?", "?")


def effect_names(root):
    """Maps the 12-digit cache-key prefix to the effect's source name, from <root>/requests."""
    names = {}
    requests = os.path.join(root, "requests")
    if not os.path.isdir(requests):
        return names
    for f in os.listdir(requests):
        if not f.endswith(".request"):
            continue
        with open(os.path.join(requests, f), "rb") as h:
            head = h.read(4096).decode("latin-1")
        m = re.search(r'#line \d+ "([^"]+)"', head) or re.search(r"AutoGenerated shader file (\S+)", head)
        if m:
            names[f[:12]] = os.path.basename(m.group(1))
    return names


def phases_from_log(log):
    """Phase starts as present numbers: the last census present line before each phase line
    (exact to 25 frames), or the script's frame number when the log has no census lines."""
    marks, present = [], None
    for line in open(log, errors="replace"):
        c = re.search(r"\[rend-vk\] census: present (\d+)", line)
        if c:
            present = int(c.group(1))
            continue
        m = re.search(r"\[INPUT-SCRIPT\] t=\S+ frame=(\d+) line \d+: phase (.+)$", line)
        if m:
            marks.append((present if present is not None else int(m.group(1)), m.group(2).strip()))
    return marks


def phase_of(frame, marks):
    name = "start"
    for f, n in marks:
        if frame >= f:
            name = n
    return name


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("census")
    ap.add_argument("--log", help="client log with the input script's 'log phase NAME' lines")
    ap.add_argument("--depth", type=int, default=2, help="caller frames shown per row")
    ap.add_argument("--group", action="store_true",
                    help="merge rows with the same caller function, method, technique and target")
    ap.add_argument("--skip", action="append", default=[],
                    help="with --group, also pass over frames whose file contains this text")
    ap.add_argument("--methods", help="only the methods matching this regular expression")
    ap.add_argument("--effects", help="effect cache directory (BF2_FX_NATIVE_CACHE) to name effects")
    args = ap.parse_args()
    presents, paths = parse(args.census)
    frames = resolve(paths)
    marks = phases_from_log(args.log) if args.log else []
    names = effect_names(args.effects) if args.effects else {}

    def technique(t):
        m = re.fullmatch(r"(.*) \(([0-9a-f]{12})\)", t)
        return "%s (%s)" % (m.group(1), names[m.group(2)]) if m and m.group(2) in names else t
    order = ["start"] + [n for _, n in marks]

    rows = collections.OrderedDict()
    for p in paths:
        if args.methods and not re.search(args.methods, p["method"]):
            continue
        chain = caller(p, frames)
        where = " < ".join("%s (%s)" % c for c in chain[:args.depth]) if chain else "?"
        if args.group and chain:
            fn, loc = owner(chain, args.skip)
            where = "%s (%s)" % (fn, loc if " from " in fn else loc.split(":")[0])
        key = (where, p["method"], technique(p["technique"]), p["target"].replace("|", "+"))
        r = rows.setdefault(key, dict(calls=0, bytes=0, frames=collections.Counter(), phases=collections.Counter()))
        r["calls"] += p["calls"]
        r["bytes"] += p["bytes"]
        for f, c in p["counts"]:
            r["frames"][f] += c
            r["phases"][phase_of(f, marks)] += c

    print("census: %d paths, %d presents, %d rows" % (len(paths), presents, len(rows)))
    print()
    print("| Caller | Method | Technique | Target | Calls | Frames | Per frame | MB | Phases |")
    print("| --- | --- | --- | --- | ---: | ---: | ---: | ---: | --- |")
    for (where, method, tech, target), r in sorted(rows.items(), key=lambda kv: (kv[0][0], -kv[1]["calls"])):
        nf = len(r["frames"])
        per = r["calls"] / nf if nf else 0
        ph = ", ".join(n for n in order if r["phases"].get(n))
        print("| %s | %s | %s | %s | %d | %d | %.1f | %.1f | %s |" % (where, method, tech, target, r["calls"], nf, per,
                                                                 r["bytes"] / 1e6, ph))


if __name__ == "__main__":
    sys.exit(main())
