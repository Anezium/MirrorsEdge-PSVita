"""Temporary QA deployment. Only the console owner calls arm, collect or restore."""
import csv
import hashlib
import io
import json
import re
import sys
import time
from pathlib import Path

import install
from release import EBOOT, MANIFEST, RECEIPT, Refused, TRIAL_MARKER, app_inventory, identity

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import frame_probe  # noqa: E402

ROUTE, TABLE = "flight.route", "flight.tsv"


def require(ok, message):
    if not ok:
        raise Refused(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2), encoding="utf-8")
    tmp.replace(path)


def marker(plan):
    return TRIAL_MARKER + plan["installed"].encode() + b" current=" + plan["current"].encode()


def package(work, plan, base, candidate, route):
    """Produce a reversible app-only plan. No FTP connection and no release receipt."""
    require(all(plan["proof"].get(kind, 0) > 0 for kind in ("AMB1", "ALC", "indices")) and plan["tests"],
            "missing cook check or host tests")
    require(app_inventory(base) == plan["base"]["app_files"], "wrong base app")
    require(set(candidate) == set(base), "app file list changed, full release required")
    require(TRIAL_MARKER not in base[EBOOT], "base is already a trial")
    require(marker(plan) in candidate[EBOOT], "trial revision marker missing from SELF")
    for side, app in (("base", base), ("trial", candidate)):
        for name, data in app.items():
            if data == base[name] and side == "trial":
                continue
            path = work / side / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
    (work / ROUTE).write_bytes(route)
    plan["route_sha256"] = sha(route)
    plan["changed"] = app_inventory({n: b for n, b in candidate.items() if b != base[n]})
    plan["id"] = identity(plan)
    write(work / "plan.json", plan)


def checked(path, expected):
    data = path.read_bytes()
    require(sha(data) == expected, f"edited {path}")
    return data


def send(console, work, inventory, side):
    changes = install.app_changes(console, inventory)
    for name in sorted(changes, key=lambda n: (n == EBOOT, n)):
        console.put(install.APP + name, checked(work / side / name, inventory[name]["sha256"]))
    install.check_app(install.app_changes(console, inventory))


def state(console, work, plan, restoring=False):
    saved = read(work / "active.json")
    require(saved["id"] == plan["id"], "another trial is active")
    require(sha(console.get(MANIFEST) or b"") == plan["base"]["manifest_sha256"], "base manifest changed")
    receipt = console.get(RECEIPT)
    if receipt is not None:
        # A dropped connection immediately before removal or after the final
        # read-back may have left the original receipt in place.
        require(restoring and receipt.hex() == saved["backup"][RECEIPT],
                "another installation has a receipt")
        console.delete(RECEIPT)
    return saved


def arm(console, work, plan, side):
    route = checked(work / ROUTE, plan["route_sha256"])
    for name, info in plan["changed"].items():
        checked(work / "trial" / name, info["sha256"])
    require(not any(console.size(flag) is not None for flag in ("frames.off", "flight-pictures.flag")),
            "disable pictures and enable frame probes first")
    active = work / "active.json"
    if side == "base":
        require(not active.exists(), "restore the active trial first")
        files, receipt = install.console_state(console)
        require(receipt == plan["base"], "wrong or missing installed base receipt")
        out = Path(console.config["out"]).expanduser()
        todo, changed, stale, _ = install.difference(console, out, files, console.config, receipt["app_files"])
        install.check_zones(stale)
        require(not todo, "base data differs: " + ", ".join(todo[:5]))
        install.check_app(changed)
        for name, info in receipt["app_files"].items():
            checked(work / "base" / name, info["sha256"])
        saved = dict(id=plan["id"], saves=install.protected(console, console.config), backup={})
        for name in (ROUTE, TABLE, RECEIPT):
            original = console.get(name)
            saved["backup"][name] = None if original is None else original.hex()
    else:
        saved = state(console, work, plan)
        require(saved.get("completed") == "base", "collect the base run first")
        require(console.get(ROUTE) == route, "route changed")
        install.check_app(install.app_changes(console, plan["base"]["app_files"]))
    require(install.protected(console, console.config) == saved["saves"], "protected files changed")
    saved.update(side=side, offset=console.size("boot.log") or 0, armed=time.time())
    saved.pop("completed", None)
    write(active, saved)  # Keep a way back even if the transfer is interrupted.
    if side == "base":
        console.delete(RECEIPT)
        console.put(ROUTE, route)
        require(console.get(ROUTE) == route, "route read-back failed")
    else:
        send(console, work, plan["changed"], "trial")
    console.delete(TABLE)
    print(f"{side} armed, launch MEDG00001 once")


def restore(console, work, plan):
    saved = state(console, work, plan, restoring=True)
    base = plan["base"]["app_files"]
    send(console, work, base, "base")
    for name in (ROUTE, TABLE):
        old = saved["backup"][name]
        if old is None:
            console.delete(name)
        else:
            console.put(name, bytes.fromhex(old))
        require(console.get(name) == (None if old is None else bytes.fromhex(old)), "restore failed: " + name)
    require(install.protected(console, console.config) == saved["saves"], "protected files changed")
    receipt = bytes.fromhex(saved["backup"][RECEIPT])
    require(json.loads(receipt) == plan["base"], "invalid saved receipt")
    console.put(RECEIPT, receipt)
    require(console.get(RECEIPT) == receipt, "receipt read-back failed")
    (work / "active.json").unlink()
    print("restored", plan["base"]["id"])


def metrics(folder, plan):
    rows = list(csv.DictReader(io.StringIO((folder / TABLE).read_text(encoding="utf-8")), delimiter="\t"))
    require(rows and rows[0]["checkpoint"] == plan["checkpoint"], "wrong starting checkpoint")
    last = rows[-1]
    require(last["result"] in ("window", "pass", "fail"), "no terminal row")
    require(last["result"] != "window" or int(last["frame"]) == plan["frames"], "short window")
    chunks = frame_probe.read(folder / "frames.bin")
    require(chunks and all(not c["lost"] and c["scene"] == "Escape_p.vsc" for c in chunks),
            "lost frames or wrong scene")
    intervals = [r["interval"] for c in chunks for r in frame_probe.played(c["rows"])]
    require(intervals and sum(len(c["rows"]) for c in chunks) >= int(last["frame"]),
            "missing or incomplete frame probe")
    return dict(result=last["result"], ticks=int(last["frame"]), fps=1e6*len(intervals)/sum(intervals),
                freezes=sum(t > 200000 for t in intervals), deaths=int(last["deaths"]))


def collect(console, work, plan, side):
    saved = state(console, work, plan)
    require(saved["side"] == side and "completed" not in saved, "wrong or already collected run")
    folder = work / "runs" / plan["id"] / side
    folder.mkdir(parents=True, exist_ok=True)
    log = (console.get("boot.log") or b"")[saved["offset"]:]
    (folder / "boot.log").write_bytes(log)
    table = console.get(TABLE) or b""
    (folder / TABLE).write_bytes(table)
    require(log.count(b"MEDG00001 boot") == 1 and
            f"Flight window {plan['checkpoint']} frames={plan['frames']}\n".encode() in log and
            (b"Flight window complete" in log or b"Flight window failed" in log), "missing or wrong timed run")
    require((marker(plan) in log) if side == "trial" else (TRIAL_MARKER not in log), "wrong program")
    require(console.get(ROUTE) == checked(work / ROUTE, plan["route_sha256"]), "route changed")
    require(install.protected(console, console.config) == saved["saves"], "protected files changed")
    inventory = dict(plan["base"]["app_files"])
    if side == "trial":
        inventory.update(plan["changed"])
    install.check_app(install.app_changes(console, inventory))
    match = re.search(rb"frame probe: ux0:data/me/(frames/[0-9-]+\.bin)\n", log)
    require(match and b"frame probe: cannot write" not in log, "missing or failed frame probe")
    (folder / "frames.bin").write_bytes(console.get(match[1].decode()) or b"")
    result = metrics(folder, plan)
    result["seconds"] = round(time.time() - saved["armed"], 1)
    saved[side] = result
    saved["completed"] = side
    write(work / "active.json", saved)
    write(folder / "numbers.json", result)
    print("run    result   ticks    FPS  gaps>0.2s  deaths  wall(s)  log")
    for name in ("base", "trial"):
        if name in saved:
            r = saved[name]
            print(f"{name:6} {r['result']:7} {r['ticks']:6} {r['fps']:6.2f} {r['freezes']:10} "
                  f"{r['deaths']:7} {r['seconds']:8.1f}  {folder.parent / name / 'boot.log'}")
    if any(saved[key]["result"] != "window" for key in ("base", "trial") if key in saved):
        print("Route stopped early or failed. Do not count as a complete timed comparison.")
