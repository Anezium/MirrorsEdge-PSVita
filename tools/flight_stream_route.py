"""Emit a controller route for the joined Flight trial, leaving the control unchanged."""
from pathlib import Path
import re


def trial(route):
    changes = {
        "check Office 30\nwait 7\n": "check Office 30\nuntil door 60\nwait 1.067\n",
        "run 8447 48500 3325 35 4": "until open_x 60\nenter 8447 48500 3325 35 60",
        "check Avenue 35 resumed\nwait 5": "check Avenue 60 resumed\nuntil open_x 60",
        "run 8445 48090 4253 45 4": "enter 8445 48090 4253 45 60",
    }
    for before, after in changes.items():
        if route.count(before) != 1:
            raise ValueError(before)
        route = route.replace(before, after)
    return route


def patient(route):
    """Double the time limit of every step. With the console's delays the doors open later."""
    return re.sub(r"^((?:run|climb|jump|slide|enter|check|until) .*?)(\d+)( resumed)?$",
                  lambda step: step[1] + str(2 * int(step[2])) + (step[3] or ""), route, flags=re.M)


if __name__ == "__main__":
    print(trial((Path(__file__).parent / "routes/flight.route").read_text(encoding="utf-8")), end="")
