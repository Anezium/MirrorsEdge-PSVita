"""Drive SP00 twice through the PC input script, using only Vita pad samples."""
import argparse
import math
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple


class Frame(NamedTuple):
    tick: int
    ly: int
    forward: float
    x: float
    y: float
    z: float
    vx: float
    vy: float
    vz: float
    ax: float
    ay: float
    az: float
    yaw: int
    physics: int
    movement: int
    activations: int

    @property
    def speed(self):
        return math.hypot(self.vx, self.vy)


def require(ok, why):
    if not ok:
        raise ValueError(why)


def run(cmd, stick):
    text = "".join(f"0.016666667 128 {ly} 128 128 0\n" for ly in stick)
    result = subprocess.run(cmd, input=text, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            encoding="utf-8", errors="replace", timeout=150)
    lines = result.stdout.splitlines()
    if result.returncode:
        raise ValueError(f"me_world exited {result.returncode}:\n" + "\n".join(lines[-12:]))
    rows = [line for line in lines if line.startswith("pad ")]
    require(len(rows) == len(stick), f"expected {len(stick)} samples, got {len(rows)}")
    frames = []
    for i, line in enumerate(rows):
        parts = line.split()[1:]
        require(len(parts) == len(Frame._fields), f"bad pad row: {line}")
        frame = Frame(*map(int, parts[:2]), *map(float, parts[2:12]), *map(int, parts[12:]))
        require(all(map(math.isfinite, frame)), f"nonfinite state: {line}")
        require(frame.tick == 61 + i and frame.ly == stick[i], f"lost input: {line}")
        frames.append(frame)
    return frames


def check(cmd):
    # Start inside the dead zone, push forward for half a second, release.
    start, release = 6, 36
    stick = [116] * start + [0] * (release - start) + [128] * 90
    frames = run(cmd, stick)
    for i in (start - 1, start, release - 1, release, -1):
        print(frames[i])
    idle, moving, stopped = frames[:start], frames[start:release], frames[release:]
    require(all(f.forward == 0 and f.speed < 1 for f in idle), "motion inside dead zone")
    require(all(f.forward > 0 for f in moving), "lost forward axis after PlayerInput")
    require(moving[0].speed < 1 and math.hypot(moving[0].ax, moving[0].ay) > 1,
            "expected PlayerTick to accelerate before the next physics step")
    yaw = idle[-1].yaw * math.tau / 65536
    dx, dy = moving[-1].x - idle[-1].x, moving[-1].y - idle[-1].y
    distance = dx * math.cos(yaw) + dy * math.sin(yaw)
    # DefaultGame.ini sets the supplied player's SpeedMaxBaseVelocity to 400.
    require(distance > 100 and moving[-1].speed > 400, "did not accelerate beyond walking speed")
    require(abs(dy * math.cos(yaw) - dx * math.sin(yaw)) < 1, "unexpected sideways drift")
    require(all(abs(f.z - idle[-1].z) < 3 and f.physics == 1 for f in frames), "lost spawn floor")
    require(stopped[0].forward == 0 and stopped[0].speed > 1, "lost stick release or braking phase")
    require(all(f.forward == 0 and f.speed < 1 for f in stopped[-6:]), "stick release did not stop pawn")
    replay = run(cmd, stick)
    for first, second in zip(frames, replay):
        require(first == second, f"replay diverged: {first} vs {second}")
    print(f"PASS: {len(frames)} identical ticks, forward={distance:.2f}, final speed={frames[-1].speed:.3f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("world", type=Path)
    parser.add_argument("data", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    try:
        check([args.world.resolve(), args.data, args.out / "collision", args.out / "scene/SP00.vsc", "--pad"])
    except (ValueError, OSError, subprocess.TimeoutExpired) as exc:
        sys.exit(f"me_check_input: {exc}")
