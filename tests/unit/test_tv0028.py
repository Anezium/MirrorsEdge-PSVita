"""TV-0028 W1 weapon announcement and VorpalBlade chalkboard, on amr_world.

Runs the W1 blade-approach start for 860 ticks with GFx key-ups and checks
the Kismet trace. Needs AMR_W1_FIGHT_PACKAGES, AMR_W1_COALESCED and
AMR_W1_COLLISION_CACHE; skips without them.
"""
import os
import re
import subprocess
import sys

# One tape for both cases: key 13 before the announcement's 0.5 s fade-in
# (it opens at f781), key 42, then key 27; key 13 on the one-page chalkboard.
INPUT = "forward:25-44,gfxkey:789-789:13,gfxkey:799-799:42,gfxkey:804-804:27,accept:823-823"


def main():
    world = sys.argv[1]
    env = {k: os.environ.get(k) for k in ("AMR_W1_FIGHT_PACKAGES", "AMR_W1_COALESCED", "AMR_W1_COLLISION_CACHE")}
    if not all(env.values()) or not all(os.path.exists(v) for v in env.values()):
        print("SKIP: TV-0028 needs AMR_W1_FIGHT_PACKAGES, AMR_W1_COALESCED and AMR_W1_COLLISION_CACHE")
        return 0
    run = subprocess.run([world, env["AMR_W1_FIGHT_PACKAGES"], "--coalesced", env["AMR_W1_COALESCED"],
                          "--level", "Chapter1_W1_P", "--start", "w1_blade_approach",
                          "--level-collision-cache", env["AMR_W1_COLLISION_CACHE"], "--level-collision", "2",
                          "--ticks", "860", "--kismet-trace", "--input", INPUT],
                         capture_output=True, text=True, errors="replace")
    lines = run.stdout.splitlines()
    failures = []

    def frame_of(pattern):
        for line in lines:
            m = re.search(r"f(\d+) " + pattern, line)
            if m:
                return int(m[1])
        return None

    def check(ok, what):
        if not ok:
            failures.append(what)

    # vorpal-announcement-waits-for-key
    check(frame_of(r'GFx invoke found\("1"\) on weaponFound\.weaponFound_1') is not None, 'found("1")')
    keys = [l for l in lines if re.match(r"input f\d+ UI key-up", l)]
    check(keys[:3] == ["input f790 UI key-up 13 no listener", "input f800 UI key-up 42 no listener",
                       "input f805 UI key-up 27 reached the movie"], f"announcement keys {keys[:3]}")
    closes = [l for l in lines if "GFx onClose weaponFound" in l]
    check(len(closes) == 1 and closes[0].strip().startswith("f805 "), f"announcement onClose {closes}")
    chalk_open = frame_of(r"GFx open AliceGameUI\.intros\.VorpalBlade_1")
    announcement_gone = frame_of(r"GFx close\(1\) weaponFound\.weaponFound_1")
    check(announcement_gone == 805 + 15, f"announcement close(1) at {announcement_gone}")
    check(chalk_open is not None and chalk_open < announcement_gone, "chalkboard waits for the exit tween")
    # vorpal-chalk-close-unlocks-in-order: 678 ToggleUI_1, then 647 -> 649 -> 650 -> 648.
    check(frame_of(r"GFx onClose AliceGameUI\.intros\.VorpalBlade_1") == 824, "chalkboard onClose at f824")
    outs = [re.sub(r"^ *f\d+ ", "", l) for l in lines if "GFxEvent_FsCommand_0 [Main_Sequence] [0] \"Out\" ->" in l]
    check([o.split("-> ")[1].split(" ")[1] for o in outs] == ["SeqAct_ToggleUI_1", "SeqAct_AliceAbilityControl_0"],
          f"chalkboard outputs {outs}")
    chain = [m[1] for l in lines for m in [re.search(r"activate AliceGame\.SeqAct_AliceAbilityControl (\S+)", l)] if m]
    check(chain[:4] == ["SeqAct_AliceAbilityControl_0", "SeqAct_AliceAbilityControl_2",
                        "SeqAct_AliceAbilityControl_9", "SeqAct_AliceAbilityControl_1"], f"ability chain {chain[:4]}")
    check(frame_of(r"GFx close\(1\) AliceGameUI\.intros\.VorpalBlade_1") == 824 + 15, "chalkboard close(1) 0.5 s later")
    for failure in failures:
        print("FAIL", failure)
    print(f"TV-0028 W1 GFx checks: {len(failures)} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
