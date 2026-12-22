"""Summarize optional stream_order.inl records from a guarded Flight run."""
import argparse
from dataclasses import dataclass, field
from pathlib import Path
import re


# Escape_p exports 1438..1452 in export order. The suffix is not the ID.
IDS = {suffix: 1438 + i for i, suffix in enumerate((0, 1, 10, 11, 13, 14, 15, 16, 2, 3, 4, 5, 6, 7, 8))}
ROW = re.compile(r"stream n=(\d+) engine=(\d+) world=(\d+) t=(\S+) counter=(\d+) (\S+) (.*)")


@dataclass
class Action:
    export: int
    pin: int
    start: int
    visits: list = field(default_factory=list)
    end: int = 0


def parse(lines):
    active = {}
    actions = []
    previous = 0
    for line in lines:
        match = ROW.match(line)
        if not match:
            continue
        seq, _, world, _, counter, kind, detail = match.groups()
        if int(seq) != previous + 1:
            raise ValueError(f"gap in trace near {line}")
        previous = int(seq)
        if kind not in ("activate", "request", "update", "deactivate"):
            continue
        suffix = int(re.search(r"SeqAct_MultiLevelStreaming_(\d+)", detail)[1])
        export = IDS[suffix]
        tick = int(world)
        if kind == "activate":
            pins = tuple(map(int, re.findall(r"input[01]=(-?\d+)", detail)))
            if pins not in ((0, 1), (1, 0)) or export in active:
                raise ValueError(f"ambiguous activation at {line}")
            op = active[export] = Action(export, pins[1], tick)
            actions.append(op)
        elif kind == "request":
            if not detail.endswith(f"unload={active[export].pin}"):
                raise ValueError(f"request disagrees with impulse at {line}")
        elif kind == "update":
            before, done = map(int, re.search(r"before=(\d+) done=(\d+)", detail).groups())
            active[export].visits.append((tick, before, int(counter), done))
        else:
            op = active.pop(export)
            if (not detail.endswith("finished=1") or not op.visits or not op.visits[-1][-1]
                    or op.visits[-1][0] != tick):
                raise ValueError(f"no matching completion at {line}")
            op.end = tick
    return actions


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    args = parser.parse_args()
    print("run,export,pin,activate,first_visit,visits,zero_to_five,finished")
    for path in args.logs:
        actions = parse(path.read_text(encoding="utf-8", errors="replace").splitlines())
        if not actions:
            raise ValueError(f"No activations in {path}")
        for op in actions:
            armed = [str(t) for t, before, after, _ in op.visits if before == 0 and after == 5]
            print(path.stem, op.export, op.pin, op.start, op.visits[0][0] if op.visits else "-",
                  len(op.visits), " ".join(armed) or "-", op.end or "pending", sep=",")


if __name__ == "__main__":
    main()
