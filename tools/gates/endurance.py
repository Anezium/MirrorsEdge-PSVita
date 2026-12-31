"""Replay a full, unrotated MEDGE0001 log. A clean return after a refused load is a failure."""
import hashlib
import json
import re
import zipfile

from gates.verdict import Verdict

ORDER = "SP00 SP01a SP01b SP02 SP03 SP04 SP05".split() * 2
TITLE_FREE = 80_740_352
MAIN = "title menu real menu page open: TdMainMenu"
ORDER_LINE = r"^Real title order go=1 chapter=(\S+)"


def check_log(log):
    v = Verdict()
    if (not log.startswith("MEDGE0001 boot ") or log.count("MEDGE0001 boot ") != 1
            or "boot continuation" in log or log.count("frame probe: ") != 1
            or "real menus: on" not in log or "save folder: ux0:data/MirrorsEdge/test-save" not in log):
        v.red("vita-session", "need one complete boot with real menus and test_save.flag")
    for line in re.findall(r"^.*(?:render: (?:unmap|free) \S+ uid=|ERROR clock |chapter (?:VM error|exception|load failed):"
                           r"|renderer failed|stream open failed|boot failed|pipeline thread unavailable"
                           r"|script errors at the end: [1-9]).*$", log, re.M):
        v.red("vita-runtime", line)

    orders = list(re.finditer(ORDER_LINE, log, re.M))
    actual = [m[1] for m in orders]
    if actual != ORDER or log.count(MAIN) != len(ORDER) + 1:
        v.red("vita-order", "expected " + " ".join(ORDER), "got " + " ".join(actual))
    titles = re.findall(r"^real title before renderer\nmemory rc=0 user_free=(-?\d+) ", log, re.M)
    if titles != [str(TITLE_FREE)] * (len(ORDER) + 1):
        v.red("vita-title-memory", f"need 15 samples of {TITLE_FREE}", " ".join(titles))

    # One title and one scene per selection, then a final live title, still at 222.
    # Check every transition in order, even a silent refusal with a successful return code.
    gpu = re.findall(r"^clock gpu (.*)$", log, re.M)
    # StartupMovie can leave 111 MHz before the first scene. A direct SP00
    # exercises inheritance before the menu, in addition to the 14 selections.
    initial = log.split(MAIN, 1)[0]
    direct = "SP00 live stick mode" in initial
    # One 2 MiB picture survives each return and becomes the title's front buffer.
    # A missing transfer and a second retained buffer are both failures.
    video = re.findall(r"^real title before renderer\nmemory rc=0 user_free=-?\d+ cdram_free=(-?\d+)\b", log, re.M)
    if video != ["115343360"] * (len(ORDER) + 1):
        v.red("vita-display-memory", "need one front buffer and 115343360 bytes free per title", " ".join(video))
    if direct and not re.search(r"SP00 live challenge frame=1 .*?page open: Td\w*Pause\b.*?"
                                r"display handed to title\n.*?script errors at the end: 0.*?SP00 renderer finished.*?real title before renderer",
                                initial, re.S):
        v.red("vita-return", "inherited-clock SP00", "need a live frame, pause, clean exit and title")
    scenes = 2 * len(ORDER) + 1 + int(direct)
    expected = ["inherited 222 rc 0 actual 222 MHz"]
    for scene in range(scenes):
        if scene:
            expected.append("restore rc 0 actual 111 MHz")
        before = 111 if scene else 222
        expected.extend(["step 111 rc 0 actual 111 MHz", f"before {before} target 222 rc 0 actual 222 MHz"])
    if gpu != expected:
        i = next((i for i, pair in enumerate(zip(gpu, expected)) if pair[0] != pair[1]), min(len(gpu), len(expected)))
        v.red("vita-gpu", f"transition {i + 1}", f"expected {expected[i:i+1]}, got {gpu[i:i+1]} ({len(gpu)} records)")

    for i, order in enumerate(orders):
        chapter = order[1]
        part = log[order.end():orders[i+1].start() if i+1 < len(orders) else len(log)]
        label = f"{i+1} {chapter}"
        live = "SP00 live challenge frame=1 " if chapter == "SP00" else "SP01 live checkpoint frame=1 "
        events = [re.escape(live), r"real menu page open: Td\w*Pause\b", "display handed to title\n",
                  "script errors at the end: 0",
                  "renderer finished", "real title before renderer", MAIN]
        pos = 0
        for event in events:
            match = re.compile(event).search(part, pos)
            if not match:
                v.red("vita-return", label, "missing " + event)
                break
            pos = match.end()
        if part.count(MAIN) != 1:
            v.red("vita-return", label, "need one return to the title")
        if chapter == "SP05":
            for phase, minimum in (("before_pools", 55_574_528), ("published", 2_097_152)):
                free = re.findall(rf"^stream_memory phase={phase} rc=0 .*?user_free=(-?\d+)", part, re.M)
                if not free or int(free[0]) < minimum:
                    v.red("vita-pools", label, f"{phase} needs {minimum}, got {free[:1]}")
    if not v.code:
        v.green("vita-returns", len(ORDER))
        v.green("vita-gpu-scenes", scenes)
    return v


def check(run, vpk, commit):
    v = Verdict()
    try:
        log = (run / "boot.log").read_text(encoding="utf-8", errors="replace")
        v.merge(check_log(log))
        receipt = json.loads((run / "build.receipt").read_text(encoding="utf-8"))
        identifier = receipt.pop("id")
        digest = hashlib.sha256(json.dumps(receipt, sort_keys=True).encode()).hexdigest()[:16]
        if identifier != digest or log.splitlines().count("build receipt: " + digest) != 1:
            v.red("vita-session", "boot and receipt differ")
        if receipt["commit"] != commit or receipt["vpk_sha256"] != hashlib.sha256(vpk.read_bytes()).hexdigest():
            v.red("vita-session", "stale commit or VPK")
        with zipfile.ZipFile(vpk) as archive:
            if (receipt["eboot_sha256"] != hashlib.sha256(archive.read("eboot.bin")).hexdigest()
                    or receipt["cook"] != archive.read("cooked.rev").decode("ascii")):
                v.red("vita-session", "console executable or data revision differs from VPK")
        after = json.loads((run / "after.json").read_text(encoding="utf-8"))
        if (after["dumps"] != receipt["dumps"] or after["eboot_sha256"] != receipt["eboot_sha256"]
                or after["receipt"] != identifier):
            v.red("vita-session", "dump list, executable or receipt changed")
    except (OSError, ValueError, KeyError, TypeError, AttributeError, zipfile.BadZipFile) as exc:
        v.red("vita-session", "missing or invalid proof", str(exc))
    return v
