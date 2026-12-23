#!/usr/bin/env python3
"""Turn console runs into the figures that a host replay needs to stream like the console.

    python tools/console_stream_model.py RUN_DIR [RUN_DIR ...] > tools/routes/flight.console-stream.txt

Each RUN_DIR holds the boot.log and frames.bin of one automatic run. The output is
read by tools/me_console_stream.h (ME_STREAM_CONSOLE):

    record STEP US            cost of one record of a private or public step
    reader LEVEL TICKS MESHES frames from the request to the result, the longest seen
    mark CHECKPOINT TICK      world tick at which the first run reached it
    free TICK US LATE         mean time per tick left for streaming, from this tick on,
                              and the share of ticks longer than 40 ms
"""
import bisect
import collections
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).parent))
import frame_probe  # noqa: E402

STEP = 25
FRAME_US, FLOOR_US, LIMIT_US = 30333, 1000, 18000  # ArrivalBudget, src/vita/present_timing.h
LATE_US = 40000
PUBLIC = {"transfer": "ready", "kismet": "visible"}  # the log and Slice::label name these differently
TOTALS = {"integration", "publication", "clear"}


def measure(directory):
    lines = (Path(directory) / "boot.log").read_text(encoding="utf-8", errors="replace").splitlines()
    rows = [row for chunk in frame_probe.read(Path(directory) / "frames.bin") for row in chunk["rows"]]
    frames = sorted(rows, key=lambda row: row["frame"])
    ticks = {}
    for line in lines:
        if line.startswith("stream_tick "):
            row = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
            ticks[row["frame"]] = row
    # The world stands still in a wait, the frames go on.
    known = sorted(ticks)
    offset = {f: ticks[f]["world"] - f for f in known}

    def world(frame):
        at = bisect.bisect_right(known, frame) - 1
        return frame + (offset[known[at]] if at >= 0 else 0)

    cost = collections.defaultdict(lambda: [0, 0])
    meshes = collections.Counter()
    reader, run = {}, 0
    last_of = {}
    for row in frames:
        last_of[world(row["frame"])] = row["frame"]
    intervals = {row["frame"]: row["interval"] for row in frames}

    def frames_for(ready, microseconds):
        frame, count = last_of.get(ready, ready), 0
        while microseconds > 0 and frame > 0:
            microseconds -= intervals.get(frame, 1000000 // 30) or 1000000 // 30
            frame -= 1
            count += 1
        return count

    for line in lines:
        if m := re.match(r"stream slice f\d+ (\S+) (\S+) units=(\d+) us=(\d+)", line):
            level, step, units, us = m[1], m[2], int(m[3]), int(m[4])
            if step == "meshes":
                run = run + 1
                meshes[level] = max(meshes[level], run)
            else:
                run = 0
                if step == "names":
                    step = "read_names"
                if step not in TOTALS:
                    cost[PUBLIC.get(step, step)][0] += us
                    cost[PUBLIC.get(step, step)][1] += units
        elif m := re.match(r"stream worker f(\d+) (\S+) bytes=\d+ read_us=(\d+) prepare_us=(\d+) collision_us=(\d+)", line):
            pending = int(m[1]), m[2], int(m[3]) + int(m[4]) + int(m[5])
        elif m := re.match(r"stream native f\d+ (\S+) .*us=(\d+)", line):
            ready, level, us = pending
            reader[level] = max(reader.get(level, 0), frames_for(ready, us + int(m[2])))
    free = {}
    for row in frames:
        rest = row["tick"] - min(row["tick"], ticks.get(row["frame"], {}).get("streaming_us", 0))
        at = world(row["frame"])
        if at not in free:
            free[at] = min(LIMIT_US, max(FLOOR_US, FRAME_US - min(FRAME_US, rest))), row["tick"] > LATE_US
    marks = []
    for line in lines:
        if m := re.match(r"SP01 live checkpoint frame=(\d+) name=(\S+)", line):
            marks.append((m[2], world(int(m[1]))))
    return cost, reader, meshes, marks, free


def main(directories):
    runs = [measure(directory) for directory in directories]
    print("# Measured on the console with %s. Made by tools/console_stream_model.py." %
          ", ".join(Path(d).name for d in directories))
    total = collections.defaultdict(lambda: [0, 0])
    reader, meshes = {}, {}
    for cost, bodies, extra, _, _ in runs:
        for step, (us, units) in cost.items():
            total[step][0] += us
            total[step][1] += units
        for level, ticks in bodies.items():
            reader[level] = max(ticks, reader.get(level, 0))
            meshes[level] = max(extra[level], meshes.get(level, 0))
    for step, (us, units) in total.items():
        if units:  # a step can be timed without any record
            print(f"record {step} {us / units:.2f}")
    for level, ticks in reader.items():
        print(f"reader {level} {ticks} {meshes[level]}")
    _, _, _, marks, free = runs[0]
    for name, tick in marks:
        print(f"mark {name} {tick}")
    groups = collections.defaultdict(list)
    for tick, us in free.items():
        groups[tick // STEP].append(us)
    for group, rows in sorted(groups.items()):
        time, late = (sum(column) / len(rows) for column in zip(*rows))
        print(f"free {group * STEP} {round(time)} {late:.2f}")


if __name__ == "__main__":
    main(sys.argv[1:])
