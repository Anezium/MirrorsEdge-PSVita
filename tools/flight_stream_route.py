"""Emit a controller route for the joined Flight trial, leaving the control unchanged."""
from pathlib import Path


def trial(route):
    changes = {
        "check Office 30\nwait 7\n": "check Office 30\nuntil door 60\nwait 1\n",
        "run 998 3708 12509 22 6": "run 988 3715 12509 22 6",
        "barge 1106 4093 12513 100 4": "barge 1072 4093 12513 100 4",
        "wait 3\nrun 8447 48512 3325 35 15": "until open_x 60\nrun 8447 48512 3325 35 60",
        "check Avenue 35\nwait 5": "check Avenue 60\nuntil Escape_St1-Plaza_Slc_Lgts 60",
        "run 8445 48090 4253 45 4": "run 8445 48090 4253 45 60",
    }
    for before, after in changes.items():
        if route.count(before) != 1:
            raise ValueError(before)
        route = route.replace(before, after)
    return route


if __name__ == "__main__":
    print(trial((Path(__file__).parent / "routes/flight.route").read_text(encoding="utf-8")), end="")
