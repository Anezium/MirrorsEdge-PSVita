#!/usr/bin/env python3
"""Accept a release from the logs of its routes on the console, or refuse it.

    python accept.py CONFIG LOGS              compare with the last accepted release
    python accept.py CONFIG LOGS --first WHY  accept without a reference, once, and keep the reason

A release passes its host gates before it is installed (release.py). Speed, memory and missing
actors can only be measured on the console, so this is the last gate. It refuses

* a log of another build: each one must hold the id of the receipt of this release;
* a route of the reference that was not played;
* any red line of tools/perf_check.py.

LOGS holds <route>.log and optionally <route>~<n>.log for more passes. An accepted release goes to
<accepted>/<receipt id> with its logs and becomes the reference of the next one. A pull request
into main names this id.
"""
import argparse
import json
import re
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import perf_check  # noqa: E402
from release import Refused, identity  # noqa: E402


def accept(config, logs, first=None):
    receipt = json.loads((Path(config["work"]).expanduser() / "receipt.json").read_text(encoding="utf-8"))
    if receipt["id"] != identity(receipt):
        raise Refused("the receipt was edited")
    store = Path(config["accepted"]).expanduser()
    pointer = store / "current"
    files = sorted(logs.glob("*.log"))
    if not files:
        raise Refused("no log")
    for path in files:
        if b"ME_TRIAL_ONLY_V1" in path.read_bytes():
            raise Refused(f"{path.name} contains a trial run")
        ids = set(re.findall(rb"build receipt: (\S+)", path.read_bytes()))
        if ids != {receipt["id"].encode()}:
            raise Refused(f"{path.name} is not a log of release {receipt['id']}: {sorted(ids) or 'no receipt'}")
    new = perf_check.routes(logs)
    result = dict(receipt=receipt["id"], commit=receipt["commit"], routes=new)
    if pointer.is_file():
        if first:
            raise Refused("there is a reference already: " + pointer.read_text())
        result["reference"] = pointer.read_text().strip()
        red, lines = perf_check.check(perf_check.routes(store / result["reference"] / "logs"), new)
        print("\n".join(lines))
    elif first:
        red, result["first"] = [], first
        red = [f"{route}: {bad}" for route, run in new.items() for bad in run["bad"]]
        print("\n".join(perf_check.known(new)))
    else:
        raise Refused("no accepted release to compare with; use --first REASON once")
    if red:
        raise Refused("; ".join(red))
    target = store / receipt["id"]
    shutil.rmtree(target, ignore_errors=True)
    (target / "logs").mkdir(parents=True)
    for path in files:
        shutil.copy2(path, target / "logs")
    (target / "accept.json").write_text(json.dumps(result, indent=1), encoding="utf-8")
    pointer.write_text(receipt["id"], encoding="utf-8")
    print(f"accepted {receipt['id']} commit {receipt['commit'][:12]}, {len(new)} routes")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("config", type=Path)
    parser.add_argument("logs", type=Path)
    parser.add_argument("--first", metavar="WHY")
    a = parser.parse_args()
    try:
        accept(json.loads(a.config.read_text(encoding="utf-8")), a.logs, a.first)
    except Refused as e:
        print("not accepted:", e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
