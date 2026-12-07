r"""Compare a Profiler recording (--profile-record) with the perf report (--perf-report) of the same run.

ISSUE-073. Both files come from one engine run, for example:

  # from a PowerShell prompt (powershell -File would pass the -ExtraArguments array as one string)
  & .\Tools\Verify\Invoke-EngineCheck.ps1 -Project Templates/RenderTest -PerfReport C:/tmp/prof/perf.json `
      -ExtraArguments @('--profile-record', 'C:/tmp/prof/recording.json')
  python -I Tools/Verify/Compare-ProfilerRecording.py C:/tmp/prof/recording.json C:/tmp/prof/perf.json

The perf report collects, at frame F of its window (warmup+1 .. warmup+perfFrames), the CPU timing of the
previous frame (serial F-1) and every GPU result that arrived at frame F. The recording keeps each frame's
own CPU timing and the serial of the frame at which its GPU result arrived, so the same samples can be
selected from it:

  CPU: frames with serial in [warmup+1, warmup+perfFrames-1]
  GPU: frames whose GPU result arrived in [warmup+1, warmup+perfFrames]

Exit code 0 when the sample counts match and every compared value (avg / p50 / p95 / max) agrees within
--tolerance (default 0.001 ms; the report rounds to 4 decimals). 1 on a mismatch, 2 on bad input.
"""

import argparse
import json
import math
import sys


def summarize(values):
    if not values:
        return {"avg": 0.0, "p50": 0.0, "p95": 0.0, "max": 0.0, "samples": 0}
    ordered = sorted(values)

    def percentile(p):
        index = min(len(ordered) - 1, int(math.ceil(p * len(ordered)) - 1))
        return ordered[index]

    return {
        "avg": sum(values) / len(values),
        "p50": percentile(0.5),
        "p95": percentile(0.95),
        "max": ordered[-1],
        "samples": len(values),
    }


def cpu_values(frame):
    c = frame.get("cpu", {})
    update = c.get("update", 0.0)
    total = c.get("drawTotal", 0.0)
    wait = c.get("framePacingWait", 0.0)
    render = (c.get("frameSetup", 0.0) + c.get("imguiBegin", 0.0) + c.get("renderSchedule", 0.0) +
              c.get("debugDraw", 0.0) + c.get("editorUIBuild", 0.0) + c.get("imguiRender", 0.0))
    return {
        "frame": update + total - wait,
        "update": update,
        "render": render,
        "present": c.get("present", 0.0),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("recording")
    parser.add_argument("perf_report")
    parser.add_argument("--tolerance", type=float, default=0.001)
    args = parser.parse_args()

    try:
        with open(args.recording, encoding="utf-8") as stream:
            recording = json.load(stream)
        with open(args.perf_report, encoding="utf-8") as stream:
            perf = json.load(stream)
    except (OSError, ValueError) as error:
        print(f"[profile-compare] cannot read input: {error}", file=sys.stderr)
        return 2
    if recording.get("format") != "GameEngineProfilerRecording":
        print("[profile-compare] not a profiler recording", file=sys.stderr)
        return 2

    warmup = int(perf["warmupFrames"])
    measured = int(perf["measuredFrames"])
    window_first = warmup + 1
    window_last = warmup + measured
    frames = recording.get("frames", [])
    if not frames:
        print("[profile-compare] the recording has no frames", file=sys.stderr)
        return 2

    cpu = {"frame": [], "update": [], "render": [], "present": []}
    gpu = []
    for frame in frames:
        serial = int(frame["serial"])
        if window_first <= serial <= window_last - 1:
            for key, value in cpu_values(frame).items():
                cpu[key].append(value)
        g = frame.get("gpu", {})
        if g.get("resolved") and window_first <= int(g.get("arrival", 0)) <= window_last:
            gpu.append(g.get("frameMs", 0.0))

    first_serial = int(frames[0]["serial"])
    last_serial = int(frames[-1]["serial"])
    print(f"[profile-compare] recording serial {first_serial}..{last_serial} ({len(frames)} frames); "
          f"perf window {window_first}..{window_last} ({measured} frames)")
    if first_serial > window_first or last_serial < window_last - 1:
        print("[profile-compare] WARNING: the recording does not cover the whole perf window")

    rows = []
    for key in ("frame", "update", "render", "present"):
        rows.append((f"cpuMs.{key}", summarize(cpu[key]), perf["cpuMs"][key]))
    rows.append(("gpuMs.frame", summarize(gpu), perf["gpuMs"]["frame"]))

    failures = []
    for name, mine, theirs in rows:
        line = f"  {name:16s} samples {mine['samples']:4d}/{theirs['samples']:4d}"
        if mine["samples"] != theirs["samples"]:
            failures.append(f"{name}: sample count {mine['samples']} != {theirs['samples']}")
        for stat in ("avg", "p50", "p95", "max"):
            delta = abs(mine[stat] - theirs[stat])
            line += f"  {stat} {mine[stat]:.4f}/{theirs[stat]:.4f}"
            if delta > args.tolerance:
                failures.append(f"{name}.{stat}: {mine[stat]:.4f} != {theirs[stat]:.4f}")
        print(line)

    if failures:
        print("[profile-compare] MISMATCH")
        for failure in failures:
            print(f"  {failure}")
        return 1
    print("[profile-compare] OK: the recording agrees with the perf report")
    return 0


if __name__ == "__main__":
    sys.exit(main())
