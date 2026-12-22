"""Compare the speed of two builds on the same console replays.

    python perf_check.py <logs of the reference build> <logs of the new build>

Each folder holds the console logs, named <route>.log, or <route>~<n>.log for
more passes of the same route, whose median counts. Exit code 1 means the new
build is slower, uses more memory, skipped an actor or missed a route. Exit code 2 is an input error. A single slow run may be noise: run the
route again before calling it a regression, and keep the reason either way.
A line of KNOWN is printed with its reason and is not red.
"""
import argparse
import re
import statistics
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
# The gaps that are accepted for now, each with its reason. The whole line must be equal.
KNOWN = {
    "SP01 cast not drawn: WP_FNMinimi.SK_FNMinimi TdSharedContent.TdWeapon_Machinegun_FNMinimi: no cooked weapon":
        "the gun of the helicopter gunner would cost 1.87 MB in every zone; it waits for a memory figure of the console",
}


def read(path):
    data = path.read_bytes()
    out = {}
    for name, (pattern, *_) in MEASURES.items():
        found = [float(x) for x in re.findall(pattern, data, re.M)]
        # The peak for memory, else the first scene: a zone swap adds a second one.
        out[name] = (max(found) if name == "heap" else found[0]) if found else None
    found = [m.decode("utf-8", "replace").strip() for p in BAD for m in re.findall(p, data)]
    out["bad"] = [line for line in found if line not in KNOWN]
    out["known"] = [line for line in found if line in KNOWN]
    return out


def routes(folder):
    """The median of the passes of each route, and every bad line of any pass."""
    passes = {}
    for path in sorted(folder.glob("*.log")):
        run = read(path)
        if run["fps"] is not None or run["bad"]:
            passes.setdefault(path.stem.partition("~")[0], []).append(run)
    out = {}
    for route, runs in passes.items():
        out[route] = {"bad": [b for run in runs for b in run["bad"]],
                      "known": sorted({k for run in runs for k in run["known"]}), "passes": len(runs)}
        for name in MEASURES:
            values = [run[name] for run in runs if run[name] is not None]
            out[route][name] = statistics.median(values) if values else None
    return out


def known(new):
    """The report of the accepted gaps in a result of routes()."""
    return [f"KNOWN {route}: {line} ({KNOWN[line]})" for route, run in new.items() for line in run["known"]]


def check(reference, new):
    """Problems, and the lines of the report, for two results of routes()."""
    red, lines = [], []
    for route, old in reference.items():
        if old["fps"] is None:
            continue
        if route not in new:
            red.append(f"{route}: route not played")
            continue
        r, more = compare(route, old, new[route])
        red += r
        lines += more
    return red, lines + known(new)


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
    old = routes(a.reference) if a.reference.is_dir() else {}
    if not old or not a.new.is_dir():
        print("error: no route log to compare", file=sys.stderr)
        return 2
    red, lines = check(old, routes(a.new))
    print("\n".join(lines))
    for line in red:
        print("RED", line)
    print(f"{len(old)} routes, {len(red)} red")
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
