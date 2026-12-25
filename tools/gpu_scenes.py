#!/usr/bin/env python3
"""Read the times of the scenes that a play with gpu_measure.flag writes to ux0:data/me/frames/*.gpu.

    python tools/gpu_scenes.py RUN.gpu              work of each scene: median, 9 of 10, most
    python tools/gpu_scenes.py --csv OUT.csv RUN.gpu   one line for each scene of each frame

Work of a scene = fragment end - the later of (fragment end of the scene before, its own vertex end). The vertex
work under the fragments of the scene before is not in it. The layout is that of src/vita/gpu_scenes.h.
"""
import argparse
import csv
import statistics
import struct

HEADER = struct.Struct("<4s5I64s40s512s")
MOST = 15
FRAME = struct.Struct(f"<Q2I{3 * MOST}II{MOST}BB")
BEFORE = struct.Struct("<Q2I39II13BB2x")  # up to 25 December: 13 scenes, without the second views
OLDER = struct.Struct("<Q2I33II11BB4x")  # up to 25 December: 11 scenes, and the fog was counted in the scene after it
LAYOUTS = {FRAME.size: (FRAME, MOST), BEFORE.size: (BEFORE, 13), OLDER.size: (OLDER, 11)}
NEAR = 30  # microseconds: two ends seen together, so the first of them was seen too late


def text(raw):
    return raw.split(b"\0")[0].decode()


def read(path):
    """The chunks of one run. A frame holds begin, frame, made and its scenes in the order of their drawing."""
    with open(path, "rb") as source:
        data = source.read()
    chunks, at = [], 0
    while at < len(data):
        if len(data) - at < HEADER.size:
            raise ValueError(f"{path}: truncated header at {at}")
        magic, version, size, count, lost, kinds, scene, checkpoint, names = HEADER.unpack_from(data, at)
        if magic != b"MEGS" or version != 1 or size not in LAYOUTS or kinds > 32:
            raise ValueError(f"{path}: unsupported gpu record v{version} size {size} at {at}")
        layout, most = LAYOUTS[size]
        names = [text(names[i * 16:i * 16 + 16]) for i in range(kinds)]
        at += HEADER.size
        if len(data) - at < count * size:
            raise ValueError(f"{path}: truncated records at {at}")
        frames = []
        for r in layout.iter_unpack(data[at:at + count * size]):
            submit, vertex, fragment = (r[3 + k * most:3 + (k + 1) * most] for k in range(3))
            waited, ids, made = r[3 + 3 * most], r[4 + 3 * most:4 + 4 * most], r[-1]
            scenes = [dict(name=names[ids[k]], submit=submit[k], vertex=vertex[k], fragment=fragment[k],
                           vertex_waited=bool(waited >> k & 1), fragment_waited=bool(waited >> 16 + k & 1)) for k in range(made)]
            before = 0
            for s in scenes:
                s["work"] = max(0, s["fragment"] - max(before, s["vertex"]))
                before = s["fragment"]
            frames.append(dict(begin=r[0], frame=r[1], made=r[2], scenes=scenes))
        at += count * size
        chunks.append(dict(scene=text(scene), checkpoint=text(checkpoint), lost=lost, frames=frames))
    return chunks


def tenth(values):
    values = sorted(values)
    return values[min(len(values) - 1, len(values) * 9 // 10)]


def summary(frames):
    """(name, frames, median, 9 of 10, most, share not waited for), in ms, and the whole of the frame."""
    work, late = {}, {}
    for f in frames:
        for s in f["scenes"]:
            work.setdefault(s["name"], []).append(s["work"] / 1000)
            late[s["name"]] = late.get(s["name"], 0) + (not s["fragment_waited"])
        work.setdefault("all", []).append(sum(s["work"] for s in f["scenes"]) / 1000)
        late["all"] = late.get("all", 0) + any(b["fragment"] - a["fragment"] < NEAR for a, b in zip(f["scenes"], f["scenes"][1:]))
    return [(name, len(v), statistics.median(v), tenth(v), max(v), late[name] / len(v)) for name, v in work.items()]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("files", nargs="+")
    parser.add_argument("--csv")
    args = parser.parse_args()
    rows = []
    for path in args.files:
        for c in read(path):
            print(f"{path} {c['scene']} {c['checkpoint']}: {len(c['frames'])} frames, {c['lost']} lost")
            for name, n, middle, most_of, most, late in summary(c["frames"]):
                print(f"   {name:16} {n:6} frames  median {middle:6.2f}  9 of 10 {most_of:6.2f}  most {most:6.2f} ms  seen late {100 * late:.1f} %")
            rows += [dict(file=path, begin=f["begin"], frame=f["frame"], **s) for f in c["frames"] for s in f["scenes"]]
    if args.csv and rows:
        with open(args.csv, "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, list(rows[0]))
            w.writeheader()
            w.writerows(rows)


if __name__ == "__main__":
    main()
