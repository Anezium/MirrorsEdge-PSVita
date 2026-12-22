"""Prepare Flight variants or drive independent 60 Hz reference legs via launch.py."""
import argparse
import csv
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROUTE = HERE / "routes" / "flight.route"


def split_route(path):
    legs = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        fields = line.partition("#")[0].split()
        if not fields:
            continue
        if fields[0] == "check":
            name = fields[1]
            if name in legs:
                raise ValueError(f"duplicate checkpoint {name}")
            legs[name] = []
        legs[name].append(line)
    return legs


def write(path, lines):
    path.write_text("\n".join(lines)+"\n", encoding="utf-8", newline="\n")


def variants(out, legs):
    roofs = "after_intro_flight"
    lines = [line for name, leg in legs.items()
             for line in ([leg[0], "wait 600", *leg[1:]] if name == roofs else leg)]
    write(out / "roofs.route", lines)
    # Attempts only. A timeout is a failure, even in a zone with no reachable hazard.
    # After the game respawns, the one-shot leg is consumed. Never request Suicide.
    hazards = {
        roofs: "die 16500 -7600 12000 50 20",
        "Office": "die 5800 5700 12381 50 40",
        "Office_AfterCS": "die 5200 7000 12381 50 40",
        "After_Office": "die 3500 1000 12813 50 40",
        "Chase": "die 1050 3400 12509 50 40",
        "Chase_SoftLanding": "die 12500 28000 3100 50 40",
        "Avenue": "die 8450 51200 3300 50 40",
        "01bPlaza_Tunnels": "die 8900 65500 528 50 40",
    }
    write(out / "deaths.route", [line for name, leg in legs.items()
          for line in ([leg[0], hazards[name], *leg[1:]] if name in hazards else leg)])


def retail(out, legs, data, only):
    names = list(legs)
    if only and only not in names[:-1]:
        raise ValueError("unknown or final checkpoint")
    missing = 0
    with (out / f"{only or 'reference'}.tsv").open("x", encoding="utf-8", newline="") as file:
        summary = csv.writer(file, delimiter="\t")
        summary.writerow(["from", "to", "attempts", "exit", "reference"])
        for begin, end in zip(names, names[1:]):
            if only and only != begin:
                continue
            path = out / (begin+".route")
            write(path, legs[begin]+[legs[end][0]])
            for attempt in (1, 2):
                trace = out / f"{begin}-{attempt}.csv"
                if trace.exists() or trace.with_suffix(".log").exists():
                    raise FileExistsError(f"choose a new output directory to keep {trace}")
                code = subprocess.call([sys.executable, str(HERE / "pc_oracle" / "launch.py"),
                                        "--data", str(data), "--route", str(path), "--out", str(trace),
                                        "--map", "Escape_p", "--checkpoint", begin, "--hz", "60",
                                        "--timeout", "115"])
                table = Path(str(trace)+".tsv")
                if code == 0 and table.exists():
                    with table.open(encoding="utf-8") as rows:
                        entries = list(csv.DictReader(rows, delimiter="\t"))
                    if entries and entries[-1].get("result") == "pass" and entries[-1].get("checkpoint") == end:
                        break
            else:
                missing += 1
                table = "not checked"
            summary.writerow([begin,end,attempt,code,table])
            file.flush()
    return int(bool(missing))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--route", type=Path, default=ROUTE)
    parser.add_argument("--retail", type=Path, help="private recorder data directory")
    parser.add_argument("--only", help="record just the leg starting here")
    args = parser.parse_args()
    args.out.mkdir(exist_ok=True, parents=True)
    legs = split_route(args.route)
    if args.retail:
        return retail(args.out, legs, args.retail, args.only)
    variants(args.out, legs)


if __name__ == "__main__":
    sys.exit(main())
