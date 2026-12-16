"""Stage Roof Run in a dedicated Windows Vita3K portable tree. No device access."""
import argparse
import re
import shutil
import subprocess
import time
import zipfile
from pathlib import Path

from me_unpack import check


TITLE = "MERR00001"


def stage(root):
    root = root.resolve()
    check(not root.is_relative_to(Path(__file__).resolve().parents[1]), "use external data storage")
    emulator = root / "vita3k"
    portable = emulator / "portable"
    fs = portable / "fs"
    app = fs / "ux0/app" / TITLE
    data = fs / "ux0/data/roofrun"
    check((portable / "config.yml").is_file() and fs.is_dir(), "initialize a portable copy first")
    check(fs.resolve().is_relative_to(root) and app.resolve().is_relative_to(fs) and
          data.resolve().is_relative_to(fs), "refusing redirected storage")
    cfg = (portable / "config.yml").read_text(encoding="utf-8")
    values = {"initial-setup": "true", "pref-path": fs.as_posix() + "/",
              "discord-rich-presence": "false", "check-for-updates-mode": "0",
              "user-id": '"00"', "user-auto-connect": "true", "disable-surface-sync": "false"}
    for k, v in values.items():
        cfg, n = re.subn(f"^{k}:.*$", f"{k}: {v}", cfg, flags=re.MULTILINE)
        check(n == 1, f"missing {k} in portable config")
    config = portable / "roofrun.yml"
    config.write_text(cfg, encoding="utf-8")
    with zipfile.ZipFile(root / "run-vita/RoofRun.vpk") as z:
        check(set(z.namelist()) == {"eboot.bin", "sce_sys/param.sfo", "shaders/tex_vc_v.gxp",
                                     "shaders/tex_f_opaque.gxp"}, "unexpected VPK contents")
        check(TITLE.encode() in z.read("sce_sys/param.sfo"), "wrong title")
        z.extractall(app)
    data.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(root / "run.mep", data / "run.mep")
    return emulator, config, data


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("root", type=Path)
    ap.add_argument("--probe", action="store_true", help="test, capture and exit after 360 frames")
    flags = ap.parse_args()
    emulator, config, data = stage(flags.root)
    marker = data / "probe"
    check(not marker.exists(), "another probe is active")
    command = [str(emulator / "Vita3K.exe"), "--frontend", "sdl", "-r", TITLE,
               "-c", str(config), "-f", "-w", "-B", "Vulkan"]
    if not flags.probe:
        return subprocess.call(command, cwd=emulator)
    start = time.time_ns()
    marker.touch(exist_ok=False)
    try:
        with (emulator / "roof-probe.log").open("wb") as out:
            with subprocess.Popen(command, cwd=emulator, stdout=out, stderr=subprocess.STDOUT) as child:
                try:
                    child.wait(timeout=60)
                except subprocess.TimeoutExpired:
                    child.terminate()
                    raise
        log = data / "run.log"
        check(log.exists() and log.stat().st_mtime_ns >= start, "no new title log")
        lines = log.read_text(encoding="utf-8")
        print(lines[-1400:])
        check("course_test=pass" in lines and "proof complete" in lines and child.returncode == 0,
              "incomplete emulator run")
    finally:
        marker.unlink()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
