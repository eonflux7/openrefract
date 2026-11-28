#!/usr/bin/env python3
"""Summarise a rend-vk frame timing file (BF2_REND_VK_TIMING, Code/RendVk/Gfx/Timing.h).

Each line of the file is one presented frame: its number, label (the input script's phase),
interval (present to present, ms), CPU time (the interval less the time blocked in the device),
time blocked, GPU time of the frame's commands, whether every pass was timed, the GPU time of
each pass by name, the CPU time of parts the renderer times ("cpu:<name>", such as the
ObjectDrawer's walk) and counts the renderer sets ("n:<name>", such as the GPU scene's live
instances). This prints, for the whole run and for each label, the frame count and the median, 95th and
99th percentiles and maximum of each time, the frames over the budget, and the worst frames with
their passes, then the passes' GPU times, the CPU parts and the counts per label.

    tools/rendvk/frametimes.py timing.txt [--budget 16.7] [--skip loading,loaded] [--worst 5]
"""
import argparse
import collections
import math
import sys


def parse(path):
    frames = []
    with open(path) as f:
        for line in f:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 7:
                continue
            passes, parts, counts = {}, {}, {}
            for item in cols[7:]:
                name, _, value = item.rpartition("=")
                ms, _, count = value.partition("/")
                if name.startswith("n:"):
                    counts[name[2:]] = int(value)
                elif name.startswith("cpu:"):
                    parts[name[4:]] = (float(ms), int(count or 1))
                else:
                    passes[name] = (float(ms), int(count or 1))
            frames.append(dict(frame=int(cols[0]), label=cols[1], interval=float(cols[2]), cpu=float(cols[3]),
                               wait=float(cols[4]), gpu=float(cols[5]), complete=cols[6] == "1", passes=passes,
                               parts=parts, counts=counts))
    return frames


def pct(values, p):
    """Nearest-rank percentile of a non-empty list."""
    v = sorted(values)
    return v[max(0, min(len(v) - 1, math.ceil(p / 100.0 * len(v)) - 1))]


def stats(values):
    if not values:
        return "-"
    return "%7.2f %7.2f %7.2f %7.2f" % (pct(values, 50), pct(values, 95), pct(values, 99), max(values))


def table(title, groups, budget):
    print(title)
    print("  %-16s %6s  %-31s  %-31s  %-31s  %s" % ("", "frames", "interval p50 p95 p99 max",
                                                    "cpu p50 p95 p99 max", "gpu p50 p95 p99 max",
                                                    "over %.1f ms" % budget))
    for name, fs in groups:
        # The first frame has no interval.
        iv = [f["interval"] for f in fs if f["interval"] > 0]
        print("  %-16s %6d  %-31s  %-31s  %-31s  %d" % (name, len(fs), stats(iv), stats([f["cpu"] for f in fs]),
                                                        stats([f["gpu"] for f in fs]),
                                                        sum(1 for f in fs if f["interval"] > budget)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("timing")
    ap.add_argument("--budget", type=float, default=1000.0 / 60.0, help="frame budget in ms (default 16.67)")
    ap.add_argument("--skip", default="", help="comma-separated labels left out of the run totals")
    ap.add_argument("--worst", type=int, default=5, help="worst frames listed (default 5)")
    args = ap.parse_args()

    frames = parse(args.timing)
    if not frames:
        sys.exit("%s: no frames" % args.timing)
    skip = set(s for s in args.skip.split(",") if s)
    run = [f for f in frames if f["label"] not in skip]

    order, by_label = [], collections.defaultdict(list)
    for f in frames:
        if f["label"] not in by_label:
            order.append(f["label"])
        by_label[f["label"]].append(f)

    incomplete = sum(1 for f in frames if not f["complete"])
    print("%s: %d frames (%d labels), %d without every pass timed" % (args.timing, len(frames), len(order),
                                                                       incomplete))
    if skip:
        print("run totals leave out: %s" % ", ".join(sorted(skip)))
    print("times in ms; interval = present to present, cpu = interval less the time blocked in the device")
    print()
    table("By label", [(n, by_label[n]) for n in order] + [("run", run)], args.budget)

    print()
    print("Worst frames (by interval) in the run totals")
    for f in sorted(run, key=lambda f: -f["interval"])[:args.worst]:
        passes = ", ".join("%s %.2f%s" % (n, ms, "" if c == 1 else " (%d)" % c)
                           for n, (ms, c) in sorted(f["passes"].items(), key=lambda kv: -kv[1][0]))
        print("  frame %d (%s): interval %.2f, cpu %.2f, wait %.2f, gpu %.2f%s" % (
            f["frame"], f["label"], f["interval"], f["cpu"], f["wait"], f["gpu"],
            "; " + passes if passes else ""))

    names = []
    for f in run:
        for n in f["passes"]:
            if n not in names:
                names.append(n)
    if names:
        print()
        print("Passes in the run totals (GPU ms per frame; frames without the pass not counted)")
        print("  %-24s %6s  %s" % ("", "frames", "p50 p95 p99 max"))
        for n in names:
            v = [f["passes"][n][0] for f in run if n in f["passes"]]
            print("  %-24s %6d  %s" % (n, len(v), stats(v)))

    parts = []
    for f in run:
        for n in f["parts"]:
            if n not in parts:
                parts.append(n)
    if parts:
        print()
        print("CPU parts in the run totals (ms per frame, calls; frames without the part not counted)")
        print("  %-24s %6s  %-31s  %s" % ("", "frames", "p50 p95 p99 max", "calls p50 max"))
        for n in parts:
            v = [f["parts"][n][0] for f in run if n in f["parts"]]
            c = [f["parts"][n][1] for f in run if n in f["parts"]]
            print("  %-24s %6d  %-31s  %d %d" % (n, len(v), stats(v), pct(c, 50), max(c)))
        for label in order:
            fs = [f for f in by_label[label] if f["parts"]]
            if not fs:
                continue
            print("  %-16s %s" % (label, ", ".join("%s p50 %.2f max %.2f" % (
                n, pct([f["parts"][n][0] for f in fs if n in f["parts"]], 50),
                max(f["parts"][n][0] for f in fs if n in f["parts"])) for n in parts
                if any(n in f["parts"] for f in fs))))

    counts = []
    for f in frames:
        for n in f["counts"]:
            if n not in counts:
                counts.append(n)
    if counts:
        print()
        print("Counts per label (p50 / max per frame; frames without the count not counted)")
        for label in order + ["run"]:
            fs = run if label == "run" else by_label[label]
            items = []
            for n in counts:
                v = [f["counts"][n] for f in fs if n in f["counts"]]
                if v:
                    items.append("%s %d/%d" % (n, pct(v, 50), max(v)))
            if items:
                print("  %-16s %s" % (label, ", ".join(items)))


if __name__ == "__main__":
    main()
