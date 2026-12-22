"""Compare the speed of two builds on the same console replays.

    python perf_check.py <logs of the reference build> <logs of the new build>

Each folder holds one console log per route, named <route>.log. Exit code 1
means the new build is slower, uses more memory, skipped an actor or missed a
route. Exit code 2 is an input error. A single slow run may be noise: run the
route again before calling it a regression, and keep the reason either way.
"""
import argparse
import re
import sys
from pathlib import Path

# measure: (pattern, True when more is better, allowed change, unit)
MEASURES = {
    "fps": (rb"^scene frames \d+ in .*?([\d.]+) fps", True, .02, "fps"),
    "p99": (rb"^scene frames .*? p99 ([\d.]+)", False, .10, "ms"),
    "boot": (rb"total_boot_ms=([\d.]+)", False, .05, "ms"),
    "heap": (rb"heap_used=(\d+)", False, .02, "bytes"),
}
BAD = (rb"SP01 cast not drawn: .*", rb".*VM error:.*", rb".*renderer failed.*", rb".*exception:.*")


def read(path):
    data = path.read_bytes()
    out = {}
    for name, (pattern, *_) in MEASURES.items():
        found = [float(x) for x in re.findall(pattern, data, re.M)]
        # The peak for memory, else the first scene: a zone swap adds a second one.
        out[name] = (max(found) if name == "heap" else found[0]) if found else None
    out["bad"] = [m.decode("utf-8", "replace").strip() for p in BAD for m in re.findall(p, data)]
    return out


def compare(route, old, new):
    red, lines = [f"{route}: {b}" for b in new["bad"]], []
    for name, (_, more, allowed, unit) in MEASURES.items():
        a, b = old[name], new[name]
        if a is None:
            continue
        if b is None:
            red.append(f"{route}: no {name} in the new log")
            continue
        change = (b - a) / a if a else 0.
        worse = -change if more else change
        lines.append(f"{route:10} {name:5} {a:14.2f} -> {b:14.2f} {unit:5} {change:+7.1%}")
        if worse > allowed:
            red.append(f"{route}: {name} {a:g} -> {b:g} {unit} ({change:+.1%}, limit {allowed:.0%})")
    return red, lines


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("reference", type=Path)
    p.add_argument("new", type=Path)
    a = p.parse_args(argv)
    routes = sorted(f for f in a.reference.glob("*.log") if read(f)["fps"] is not None) if a.reference.is_dir() else []
    if not routes or not a.new.is_dir():
        print("error: no route log to compare", file=sys.stderr)
        return 2
    red = []
    for old in routes:
        new = a.new / old.name
        if not new.is_file():
            red.append(f"{old.stem}: route not played")
            continue
        r, lines = compare(old.stem, read(old), read(new))
        red += r
        print("\n".join(lines))
    for line in red:
        print("RED", line)
    print(f"{len(routes)} routes, {len(red)} red")
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
