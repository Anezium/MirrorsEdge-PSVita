#!/usr/bin/env python3
"""Release and install scripts, with a small recipe and a console in memory."""
import contextlib
import ftplib
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "deploy"))
import accept  # noqa: E402
import install  # noqa: E402
import release  # noqa: E402


class FakeFtp:
    def __init__(self):
        self.files, self.folders, self.writes, self.fail_after = {}, {"ux0:/data/me", "ux0:/app/X"}, [], None

    def retrlines(self, command, add):
        root = command[5:]
        if root not in self.folders:
            raise ftplib.error_perm("550")
        for f in self.folders:
            if f.rpartition("/")[0] == root:
                add(f"drwxr-xr-x 1 vita vita 0 Jan 1 2020 {f.rpartition('/')[2]}")
        for f, data in self.files.items():
            if f.rpartition("/")[0] == root:
                add(f"-rw-r--r-- 1 vita vita {len(data)} Jan 1 2020 {f.rpartition('/')[2]}")

    def retrbinary(self, command, add, blocksize):
        add(self.files[command[5:]])

    def storbinary(self, command, stream, blocksize):
        path = command[5:]
        assert path.rpartition("/")[0] in self.folders, path
        if self.fail_after is not None and len(self.writes) >= self.fail_after:
            self.files[path] = b"half"
            raise OSError("cable")
        self.writes.append(path)
        self.files[path] = stream.read()

    def size(self, path):
        return len(self.files[path])

    def delete(self, path):
        del self.files[path]

    def mkd(self, path):
        assert path.rpartition("/")[0] in self.folders, path
        self.folders.add(path)


class Deploy(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        repo = self.root / "repo"
        repo.mkdir()
        self.git("init", "-q")
        (repo / "source.txt").write_text("one")
        self.commit()
        # Forward slashes: the recipe runs in bash on every system.
        self.config = dict(
            repo=str(repo), work=(self.root / "work").as_posix(), out=(self.root / "out").as_posix(),
            build=[dict(name="build", run='cp "$SRC/source.txt" "$WORK/tool"')],
            cook=dict(tools=[(self.root / "work/tool").as_posix()],
                      run='rm -rf "$OUT"; mkdir -p "$OUT/sp/deep"; cp "$WORK/tool" "$OUT/sp/deep/a.amb"; '
                          'echo cooked >> "$WORK/cooks"'),
            pack='cp "$SRC/source.txt" "$OUT/eboot.bin"; echo x > "$OUT/list.csv"',
            gates=[dict(name="gate", run='! grep -q bad "$OUT/eboot.bin"')],
            data="ux0:/data/me", app="ux0:/app/X", protect=["save"], host_only=[".csv"])
        self.ftp = FakeFtp()
        self.ftp.folders.add("ux0:/data/me/save")
        self.ftp.files["ux0:/data/me/save/profile.sav"] = b"mine"

    def git(self, *args):
        subprocess.run(["git", "-C", str(self.root / "repo"), "-c", "user.name=t", "-c", "user.email=t@t", *args],
                       check=True, capture_output=True)

    def commit(self, text=None):
        if text:
            (self.root / "repo/source.txt").write_text(text)
        self.git("add", "-A")
        self.git("commit", "-qm", "c")

    def release(self):
        with contextlib.redirect_stdout(io.StringIO()):
            return release.release(self.config, "HEAD")

    def console(self):
        console = install.Console.__new__(install.Console)
        console.config, console.ftp, console.listed = self.config, self.ftp, {}
        return console

    def install(self, **kw):
        with contextlib.redirect_stdout(io.StringIO()):
            install.install(self.console(), self.config, **kw)
            if not kw:
                install.verify(self.console(), self.config)

    def flight(self):
        checker = self.root / "repo/checker"
        checker.write_text("""#!/bin/bash
set -eu
test "$1" = --check && test "$3" = --stage && test "$4" = SP01b || exit 2
echo checked >> "$(dirname "$0")/checks"
cmp "$2" "$5/E0/scene/Escape_p.vsc"
""", encoding="utf-8")
        self.commit()
        self.config["build"][0]["run"] += (
            '; cp "$SRC/checker" "$WORK/me_stream_pack"; chmod +x "$WORK/me_stream_pack"')
        self.config["cook"]["tools"].append((self.root / "work/me_stream_pack").as_posix())
        self.config["pack"] += ('; mkdir -p "$OUT/sp01b/E0/scene"; echo a > "$OUT/sp01b/E0/scene/Escape_p.vsc"; '
                                'echo a > "$OUT/sp01b/levels.vlp"')

    def test_flight_pack_is_checked_before_receipt_and_again_before_install(self):
        self.flight()
        self.release()
        self.release()  # cached cook
        self.install()
        checks = self.root / "work/checks"
        self.assertEqual(len(checks.read_text(encoding="utf-8").splitlines()), 4)
        self.ftp.writes.clear()
        (self.root / "out/sp01b/E0/scene/Escape_p.vsc").write_bytes(b"stale")
        with self.assertRaisesRegex(release.Refused, "level pack check failed"):
            self.install(override="without a receipt")
        self.assertEqual(self.ftp.writes, [])
        self.config["pack"] += '; echo stale > "$OUT/sp01b/levels.vlp"'
        with self.assertRaisesRegex(release.Refused, "level pack check failed"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())

    def test_flight_checker_and_files_are_required(self):
        self.flight()
        self.release()
        self.config["host_only"].append(".vsc")
        with self.assertRaisesRegex(release.Refused, "would omit"):
            self.install()
        tool = self.root / "work/me_stream_pack"
        tool.write_bytes(b"other")
        with self.assertRaisesRegex(release.Refused, "differs from"):
            self.install()
        tool.unlink()
        with self.assertRaisesRegex(release.Refused, "cook.tools"):
            self.install(override="try without tool")
        self.assertEqual(self.ftp.writes, [])

    def test_zone_install_does_not_leave_an_unlisted_pack_active(self):
        self.release()
        self.ftp.folders.add("ux0:/data/me/sp01b")
        self.ftp.files["ux0:/data/me/sp01b/levels.vlp"] = b"old"
        with self.assertRaisesRegex(release.Refused, "would remain"):
            self.install()
        self.assertEqual(self.ftp.writes, [])

    def test_install_sends_the_difference_and_leaves_the_saves(self):
        self.release()
        self.install()
        self.assertEqual(self.ftp.files["ux0:/data/me/sp/deep/a.amb"], b"one")
        self.assertEqual(self.ftp.writes[-3], "ux0:/app/X/eboot.bin")
        self.assertNotIn("ux0:/data/me/list.csv", self.ftp.files)
        self.assertEqual(self.ftp.files["ux0:/data/me/save/profile.sav"], b"mine")
        self.ftp.writes.clear()
        self.install()
        self.assertFalse([w for w in self.ftp.writes if not w.rpartition("/")[2].startswith("build.")])

    def test_a_wrong_size_is_asked_again_in_a_new_session(self):
        self.release()
        real = self.ftp.size
        self.ftp.size = lambda path: real(path) + 1

        def connect(console):
            self.ftp.size = real
        with unittest.mock.patch.object(install.Console, "connect", connect):
            self.install()
        self.ftp.size = lambda path: real(path) - 1
        with unittest.mock.patch.object(install.Console, "connect"), self.assertRaises(release.Refused):
            self.console().put("short.txt", b"data")

    def test_adopt_reads_every_file_and_sends_none(self):
        self.release()
        self.install()
        files = dict(self.ftp.files)
        for name in (install.MANIFEST, install.RECEIPT):
            del self.ftp.files["ux0:/data/me/" + name]
        self.ftp.writes.clear()
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            install.adopt(self.console(), self.config)
            install.verify(self.console(), self.config, full=True)
        self.assertEqual(self.ftp.files, files)
        self.assertEqual({w.rpartition("/")[2] for w in self.ftp.writes}, {install.MANIFEST, install.RECEIPT})
        self.assertIn("2 files read back", out.getvalue())
        # The same size with other bytes: only the full read-back sees it, and adopt writes nothing.
        self.ftp.files["ux0:/data/me/sp/deep/a.amb"] = b"One"
        self.ftp.writes.clear()
        with contextlib.redirect_stdout(io.StringIO()):
            install.verify(self.console(), self.config)
            for check in (lambda: install.adopt(self.console(), self.config),
                          lambda: install.verify(self.console(), self.config, full=True)):
                with self.assertRaises(release.Refused):
                    check()
        self.assertFalse(self.ftp.writes)

    def test_a_package_shared_by_zones_goes_once(self):
        files = {"sp/E2/a.upk": "1", "sp/E3/a.upk": "1", "sp/E3/b.upk": "2", "c.csv": "3"}
        self.config["once"] = ["sp/E*.upk"]
        self.assertEqual(install.shipped(files, self.config), ["sp/E2/a.upk", "sp/E3/b.upk"])
        files["sp/E3/a.upk"] = "other"
        with self.assertRaises(release.Refused):
            install.shipped(files, self.config)

    def test_uncommitted_edits_are_not_built(self):
        (self.root / "repo/source.txt").write_text("edited")
        self.release()
        self.assertEqual((self.root / "out/eboot.bin").read_text(), "one")

    def test_cook_runs_again_only_when_its_tools_or_files_changed(self):
        cooks = self.root / "work/cooks"
        self.release()
        self.release()
        self.assertEqual(cooks.read_text().count("cooked"), 1)
        (self.root / "out/sp/deep/a.amb").write_text("touched")
        self.release()
        self.assertEqual(cooks.read_text().count("cooked"), 2)
        self.commit("two")
        self.release()
        self.assertEqual(cooks.read_text().count("cooked"), 3)

    def test_a_cook_tool_of_another_build_is_never_used(self):
        # Like ninja: an output that exists is up to date.
        self.config["build"][0]["run"] = '[ -f "$WORK/tool" ] || cp "$SRC/source.txt" "$WORK/tool"'
        good = self.release()["tools"]
        (self.root / "work/tool").write_text("old")
        self.assertEqual(self.release()["tools"], good)
        self.assertEqual((self.root / "out/sp/deep/a.amb").read_text(), "one")
        (self.root / "work/tool").write_text("old")
        self.config["build"][0]["run"] = "true"
        with self.assertRaisesRegex(release.Refused, "the build does not make"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())

    def test_an_executable_of_another_build_is_never_packed(self):
        self.config["makes"] = [(self.root / "work/eboot").as_posix()]
        # The recipe hides the failed compiler, and packs what it finds.
        self.config["build"][0]["run"] += '; grep -q broken "$SRC/source.txt" || cp "$SRC/source.txt" "$WORK/eboot"'
        self.config["pack"] = 'cp "$WORK/eboot" "$OUT/eboot.bin"'
        self.release()
        self.commit("broken")
        with self.assertRaisesRegex(release.Refused, "the build does not make .*eboot"):
            self.release()
        self.assertFalse((self.root / "work/receipt.json").exists())

    def test_a_failed_step_leaves_no_receipt(self):
        self.release()
        self.commit("bad")
        with self.assertRaises(release.Refused):
            self.release()
        with self.assertRaisesRegex(release.Refused, "no receipt"):
            install.load(self.config)
        self.config["build"][0]["run"] = "false"
        self.commit("good")
        with self.assertRaises(release.Refused):
            self.release()
        with self.assertRaisesRegex(release.Refused, "no receipt"):
            install.load(self.config)

    def test_files_changed_after_the_receipt_are_refused(self):
        self.release()
        (self.root / "out/sp/deep/a.amb").write_text("other")
        with self.assertRaisesRegex(release.Refused, "not the ones"):
            self.install()
        self.assertFalse(self.ftp.writes)
        self.install(override="test of the owner")
        self.assertIn("test of the owner", self.ftp.files["ux0:/data/me/build.receipt"].decode())

    def test_a_stopped_install_is_visible_and_resumes(self):
        self.release()
        self.install()
        self.commit("two")
        self.release()
        self.ftp.writes.clear()
        self.ftp.fail_after = 2
        with self.assertRaises(OSError):
            self.install()
        self.assertNotIn("ux0:/data/me/build.receipt", self.ftp.files)
        with self.assertRaises(release.Refused):
            install.verify(self.console(), self.config)
        self.ftp.fail_after = None
        self.install()
        self.assertEqual(self.ftp.files["ux0:/app/X/eboot.bin"], b"two")

    def test_a_foreign_file_on_the_console_is_found(self):
        self.release()
        self.install()
        self.ftp.files["ux0:/app/X/eboot.bin"] = b"xyz"
        with self.assertRaisesRegex(release.Refused, "executable"):
            install.verify(self.console(), self.config)

    def play(self, folder, build, **fps):
        logs = self.root / folder
        logs.mkdir(exist_ok=True)
        for route, speed in fps.items():
            (logs / (route.replace("_", "~") + ".log")).write_text(
                f"build receipt: {build}\nscene frames 900 in 30 s, frame ms p99 40.0 max 50, {speed} fps\n")
        return logs

    def accept(self, logs, first=None):
        with contextlib.redirect_stdout(io.StringIO()):
            return accept.accept(self.config, logs, first)

    def test_a_slower_build_is_not_accepted(self):
        self.config["accepted"] = (self.root / "accepted").as_posix()
        one = self.release()["id"]
        logs = self.play("one", one, roof=30, plaza=29)
        with self.assertRaisesRegex(release.Refused, "--first"):
            self.accept(logs)
        self.accept(logs, "first build with a receipt")
        self.commit("two")
        two = self.release()["id"]
        with self.assertRaisesRegex(release.Refused, "not a log of release"):
            self.accept(logs)
        with self.assertRaisesRegex(release.Refused, "plaza: route not played"):
            self.accept(self.play("short", two, roof=30))
        with self.assertRaisesRegex(release.Refused, "roof: fps 30 -> 28"):
            self.accept(self.play("slow", two, roof=28, plaza=29))
        # One bad pass of three is noise. The refused builds did not replace the reference.
        done = self.accept(self.play("good", two, roof=30, roof_2=25, roof_3=30, plaza=29))
        self.assertEqual(done["reference"], one)
        self.assertEqual((self.root / "accepted/current").read_text(), two)

    def test_an_actor_that_is_not_drawn_is_never_accepted(self):
        self.config["accepted"] = (self.root / "accepted").as_posix()
        logs = self.play("one", self.release()["id"], roof=30)
        with open(logs / "roof.log", "a") as f:
            f.write("SP01 cast not drawn: Office_Paper\n")
        with self.assertRaisesRegex(release.Refused, "not drawn"):
            self.accept(logs, "first")


if __name__ == "__main__":
    unittest.main()
