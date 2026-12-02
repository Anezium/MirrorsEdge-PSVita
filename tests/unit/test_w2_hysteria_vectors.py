"""Feed the owner's TV-0030 Hysteria vectors to the cooked VM and native fixture."""
import json
import os
from pathlib import Path
import subprocess
import sys

STATE = ("active", "playing", "pending", "ever", "retrigger", "matched", "deferred")


def wire(case):
    i, e, case_id = case["inputs"], case["expected"], case["id"]
    rule = case["rule"]
    if rule == "script_press":
        assert e["phase_change"] is None
        return ["press", case_id, i["health"], i["active"], i["anytime"], i["prior_pending"], e["pending"]]
    if rule == "script_tick":
        # Erratum for the imported TV. Xbox 360 retail AliceGame export 4656,
        # disk offsets 664–785, drains the counter through zero before Stop.
        if case_id in {"expires-before-left-zero", "horse-combo-defers-expiry"} and e["counter"] == 1:
            e = dict(e, counter=0, logical_events=[["CancelHysteriaCount", 0], *e["logical_events"]])
        events = [f"{v[0]}:{v[1]}" if isinstance(v, list) else v for v in e["logical_events"]]
        return ["tick", case_id,
                *(i.get(k, default) for k, default in {
                    "health": 8, "permission": True, "enable": True, "anytime": False,
                    "cinematic": False, "cheat_allowed": True, "dead": False, "horse_combo": False,
                    "left": 60.0, "duration": 60.0, "delta": 0.0, "counter": 360,
                }.items()),
                *(i.get(k, False) for k in STATE), *(e[k] for k in STATE),
                e["left"], e["counter"], *events]
    if rule == "native_radius":
        owned = i["owned_dummy_weapon"]
        data = ["native", case_id, owned, bool(i["initial_pawn_flags"] & 0x80000),
                bool(e["pawn_flags"] & 0x80000), bool(i["initial_weapon_flags"] & 0x400000),
                bool((e["weapon_flags"] or i["initial_weapon_flags"]) & 0x400000)]
        if owned:
            assert e["ordered_calls"] == ["TriggerRadiusDamageLight", "RadiusArmActorTrackerAndSurfaceEffect",
                                          "SubmitSlowMotion"]
            data += [e[k] for k in ("socket", "seconds", "radius", "damage_field", "knockback",
                                    "strength_byte", "interval", "max_triggers")]
            data += e["slomo"]
        else:
            assert not e["ordered_calls"]
        return data
    if rule == "authored_clip":
        return ["clip", case_id, i["alicegame_export"],
                *(e[k] for k in ("name", "radial_notify", "radial_at_clip_s", "weapon_class", "socket", "seconds",
                                 "radius", "damage_authored", "knockback", "strength", "hits", "slomo_notify",
                                 "slomo_at_clip_s")), *e["slomo"], e["effect_at_clip_s"], e["effect_attach"]]
    raise ValueError(f"Unknown vector rule {rule}")


if __name__ == "__main__":
    if not all(os.getenv(k) for k in ("AMR_W2_PACKAGES", "AMR_W2_COLLISION", "AMR_W2_COALESCED")):
        sys.exit(77)
    vectors = Path(sys.argv[2])
    if not vectors.is_file():
        raise FileNotFoundError(vectors)
    data = json.loads(vectors.read_text(encoding="utf-8"))
    assert data["id"] == "TV-0030-hysteria" and data["schema_version"] == 1
    text = "\n".join(" ".join(str(int(v)) if isinstance(v, bool) else str(v) for v in wire(case))
                     for case in data["cases"])
    run = subprocess.run([sys.argv[1], "hysteria-vectors", "retained"], input=text, text=True,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(run.stdout, end="")
    run.check_returncode()
    assert [s for s in run.stdout.splitlines() if s.startswith("TV-0030 ")] == [
        f"TV-0030 {case['id']} PASS" for case in data["cases"]]
