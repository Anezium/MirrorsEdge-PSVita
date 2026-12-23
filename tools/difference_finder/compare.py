"""Compare the actors of the PC game with ours, start by start, while the player stands still.

    python compare.py PC_DIR OUR_DIR --out DIR

Both directories hold MAP.CHECKPOINT.census.tsv: tools/pc_oracle/census.inl writes the PC half,
tools/me_census.h ours. Two PC runs of one start (MAP.CHECKPOINT.census.tsv and
MAP.CHECKPOINT.run2.census.tsv, .run3 ...) give the spread: what already differs between them is dropped.

An actor of the PC is paired with ours by class, name and first place when it comes from a level, and by
class and place when the game made it. Then five questions are asked of each pair or single actor:
  missing  the PC has it, we do not          extra    we have it, the PC does not
  still    it moves on the PC, not here      moves    it moves here, not on the PC
  turns    it turns much more in one game    hidden   seen in one game, hidden in the other
  leaves   it goes away on the PC only       stays    it goes away here only
OUT/differences.tsv has one row per actor and question, OUT/differences.md the classes with the most
first. `drawn` is the share of the time that the PC drew the actor: above 0, a player who stands at the
start sees it.
"""
import argparse, collections, csv, math, re, sys
from pathlib import Path

STILL, FAR, TURN, WAIT = 5., 100., 8192, 2.   # units, units, rotation units (45 degrees), seconds
NEAR = 1500.                                   # a spawned actor is paired up to this distance
TRACES = ("DefaultPhysicsVolume", "PlayerStart", "Trigger", "Td_Sound", "AmbientSound")  # nothing to see


class Track:
    """One actor over the time of a run."""

    def __init__(self, cls, name):
        self.cls, self.name = cls, name
        self.at, self.path, self.turn, self.shown, self.drawn, self.rows = [], 0., 0, 0, 0, 0
        self.states, self.clips = collections.Counter(), collections.Counter()

    def add(self, time, f):
        p, yaw = tuple(float(v) for v in f[8:11]), int(f[12])
        if self.at:
            step = math.dist(p, self.at[-1][1])
            self.path += step if step > .05 else 0
            self.turn += abs((yaw - self.at[-1][2] + 32768) % 65536 - 32768)
        self.at.append((time, p, yaw))
        self.shown += f[5] != "1"
        self.drawn += f[6] == "1"
        self.rows += 1
        self.states[f[18]] += 1
        self.clips[f[17]] += 1

    first = property(lambda s: s.at[0][0])
    last = property(lambda s: s.at[-1][0])
    place = property(lambda s: s.at[0][1])


def read(path):
    """({id: Track}, last time, first player place); the time starts at the first row."""
    tracks, zero, now, eye = {}, None, 0., None
    with open(path, encoding="utf-8", errors="replace") as file:
        for line in file:
            f = line.rstrip("\n").split("\t")
            if f[0] == "T":
                now = float(f[3])
                zero = now if zero is None else zero
                eye = eye or tuple(float(v) for v in f[4:7])
            elif f[0] == "A" and len(f) == 20 and not f[3].startswith(TRACES):
                tracks.setdefault((f[2], f[3], f[4]), Track(f[3], f[4])).add(now - zero, f)
    return tracks, now - (zero or 0), eye


def pairs(pc, ours):
    """[(pc track or None, our track or None)]"""
    left, out = collections.defaultdict(list), []
    for t in ours.values():
        left[t.cls].append(t)
    todo = []
    for t in pc.values():
        same = [o for o in left[t.cls] if o.name == t.name and math.dist(o.place, t.place) < STILL * 4]
        if same:
            left[t.cls].remove(same[0])
            out.append((t, same[0]))
        else:
            todo.append(t)
    # The rest: the nearest in place and time of birth goes first.
    near = sorted(((math.dist(o.place, t.place) + 100 * abs(o.first - t.first), i, j) for i, t in enumerate(todo)
                   for j, o in enumerate(left[t.cls]) if math.dist(o.place, t.place) < NEAR), key=lambda n: n[0])
    done, used = {}, set()
    for _, i, j in near:
        key = todo[i].cls, j
        if i not in done and key not in used:
            done[i] = left[todo[i].cls][j]
            used.add(key)
    out += [(t, done.get(i)) for i, t in enumerate(todo)]
    out += [(None, o) for cls, l in left.items() for j, o in enumerate(l) if (cls, j) not in used]
    return out


def judge(a, b, end):
    """Questions with a different answer, as (kind, PC, ours). `end` is the shorter of the two runs."""
    if b is None:
        return [("missing", f"from {a.first:.1f} s", "-")]
    if a is None:
        return [("extra", "-", f"from {b.first:.1f} s")]
    out = []
    if a.path > FAR and b.path < STILL:
        out.append(("still", f"{a.path:.0f} units", f"{b.path:.0f}"))
    if b.path > FAR and a.path < STILL:
        out.append(("moves", f"{a.path:.0f} units", f"{b.path:.0f}"))
    if max(a.turn, b.turn) > TURN and max(a.turn, b.turn) > 4 * min(a.turn, b.turn):
        out.append(("turns", f"{a.turn * 360 // 65536} degrees", f"{b.turn * 360 // 65536}"))
    if (a.shown == 0) != (b.shown == 0):
        out.append(("hidden", "hidden" if a.shown == 0 else "shown", "hidden" if b.shown == 0 else "shown"))
    if a.last < end - WAIT and b.last > a.last + WAIT:
        out.append(("leaves", f"at {a.last:.1f} s", "stays"))
    if b.last < end - WAIT and a.last > b.last + WAIT:
        out.append(("stays", "stays", f"at {b.last:.1f} s"))
    return out


def key(track):
    return track.cls, re.sub(r"_\d+$", "", track.name), tuple(round(v / 200) for v in track.place)


def compare(pc_files, our_file):
    """Rows of one start; what differs between two PC runs is dropped."""
    ours, our_end, _ = read(our_file)
    runs = [read(p) for p in pc_files]
    pc, pc_end, eye = runs[0]
    unsure = set()
    for other, end, _ in runs[1:]:
        for a, b in pairs(pc, other):
            for kind, *_ in judge(a, b, min(pc_end, end)):
                unsure.add((key(a or b), {"missing": "extra", "extra": "missing"}.get(kind, kind)))
                unsure.add((key(a or b), kind))
    end = min(pc_end, our_end)
    for t in (pc, ours):  # the longer run is cut
        for k in [k for k, v in t.items() if v.first > end]:
            del t[k]
    for a, b in pairs(pc, ours):
        t = a or b
        for kind, here, there in judge(a, b, end):
            if (key(t), kind) not in unsure:
                yield dict(question=kind, cls=t.cls, name=t.name, pc=here, ours=there, drawn=f"{a.drawn / a.rows:.2f}" if a else "",
                           metres=f"{math.dist(eye, t.place) / 100:.0f}", x=f"{t.place[0]:.0f}", y=f"{t.place[1]:.0f}", z=f"{t.place[2]:.0f}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pc", type=Path)
    ap.add_argument("ours", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    rows, starts, alone = [], 0, []
    for path in sorted(a.ours.glob("*.census.tsv")):
        start = path.name.removesuffix(".census.tsv")
        runs = sorted(a.pc.glob(f"{start}.census.tsv")) + sorted(a.pc.glob(f"{start}.run*.census.tsv"))
        if not runs:
            alone.append(start)
            continue
        found = [dict(start=start, **r) for r in compare(runs, path)]
        print(f"{start}: {len(found)} differences, {sum(float(r['drawn'] or 0) > 0 for r in found)} of things that the PC drew, {len(runs)} PC runs")
        rows += found
        starts += 1
    with open(a.out / "differences.tsv", "w", encoding="utf-8", newline="\n") as f:
        w = csv.DictWriter(f, ["start", "question", "cls", "name", "pc", "ours", "drawn", "metres", "x", "y", "z"], delimiter="\t", lineterminator="\n")
        w.writeheader()
        w.writerows(rows)
    groups = collections.defaultdict(list)
    for r in rows:
        groups[r["question"], r["cls"]].append(r)
    order = sorted(groups.items(), key=lambda g: (-sum(float(r["drawn"] or 0) > 0 for r in g[1]), -len({r["start"] for r in g[1]}), -len(g[1])))
    with open(a.out / "differences.md", "w", encoding="utf-8", newline="\n") as f:
        f.write(f"# Actors that differ while the player stands still: {starts} starts\n\n")
        if alone:
            f.write(f"No PC table for: {', '.join(alone)}\n\n")
        f.write("| Question | Class | Drawn on the PC | All | Starts | Example |\n|---|---|---|---|---|---|\n")
        for (kind, cls), l in order:
            best = max(l, key=lambda r: float(r["drawn"] or 0))
            f.write(f"| {kind} | {cls} | {sum(float(r['drawn'] or 0) > 0 for r in l)} | {len(l)} | {len({r['start'] for r in l})} | "
                    f"{best['start']}: {best['name']}, PC {best['pc']}, ours {best['ours']}, {best['metres']} m |\n")


if __name__ == "__main__":
    sys.exit(main())
