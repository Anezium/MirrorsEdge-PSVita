#!/usr/bin/env python3
"""Send a release to the console, or check the one that is there.

    python install.py CONFIG.json plan
    python install.py CONFIG.json install
    python install.py CONFIG.json verify [--full]
    python install.py CONFIG.json adopt

Only files with a green receipt are sent (release.py). The console keeps the manifest and the
receipt of what it holds, so an install sends the difference. The receipt goes away first and
comes back last: a console without one holds an unfinished install, and running install again
completes it. Saves are never written; the install stops if they change.

`verify` compares the receipt, the sizes and the executable; with --full it reads every file back.
`adopt` is for a console filled by other means: it reads every file back, and writes the manifest
and the receipt only when all of them are the ones of the release. It sends nothing else.

`--override REASON` accepts files without a receipt. The reason goes into the receipt.
"""
import argparse
import fnmatch
import ftplib
import hashlib
import io
import json
import subprocess
import sys
import time
from pathlib import Path

from release import (FLIGHT_PACK, MANIFEST, RECEIPT, Refused, check_level_pack, digests, identity,
                     manifest_text, parse_manifest)

EBOOT = "eboot.bin"


class Console:
    """The few FTP operations of an install. Paths are relative to the data or app folder."""

    def __init__(self, config):
        self.config = config
        self.connect()
        self.listed = {}

    def connect(self):
        self.ftp = ftplib.FTP()
        self.ftp.connect(self.config["host"], self.config.get("port", 1337), timeout=30)
        self.ftp.login()
        self.ftp.voidcmd("TYPE I")

    def path(self, name):
        assert ".." not in name and ":" not in name and not name.startswith("/"), name
        return (self.config["app"] if name == EBOOT else self.config["data"]) + "/" + name

    def folder(self, path):
        """Sizes by name, None for a folder. Empty when the path does not exist."""
        if path not in self.listed:
            rows = []
            try:
                self.ftp.retrlines("LIST " + path, rows.append)
            except ftplib.error_perm:
                pass
            split = [r.split(maxsplit=8) for r in rows]
            self.listed[path] = {r[8]: None if r[0][0] == "d" else int(r[4]) for r in split
                                 if len(r) == 9 and r[8] not in (".", "..")}
        return self.listed[path]

    def size(self, name):
        parent, _, last = self.path(name).rpartition("/")
        return self.folder(parent).get(last)

    def get(self, name):
        if self.size(name) is None:
            return None
        data = io.BytesIO()
        self.ftp.retrbinary("RETR " + self.path(name), data.write, blocksize=65536)
        return data.getvalue()

    def sha256(self, name, tries=3):
        """Hash of a file, read without keeping it in memory. A dropped connection is opened again."""
        while True:
            tries -= 1
            sha = hashlib.sha256()
            try:
                self.ftp.retrbinary("RETR " + self.path(name), sha.update, blocksize=262144)
                return sha.hexdigest()
            except (OSError, EOFError, ftplib.error_temp):
                if not tries:
                    raise
                time.sleep(2)
                self.connect()

    def ensure(self, folder):
        if folder in (self.config["app"], self.config["data"]):
            return
        parent, _, last = folder.rpartition("/")
        self.ensure(parent)
        if last not in self.folder(parent):
            self.ftp.mkd(folder)
            self.folder(parent)[last] = None

    def put(self, name, data):
        parent, _, last = self.path(name).rpartition("/")
        self.ensure(parent)
        self.ftp.storbinary("STOR " + self.path(name), io.BytesIO(data), blocksize=65536)
        self.folder(parent)[last] = len(data)
        if self.ftp.size(self.path(name)) != len(data):
            # The session that sent eboot.bin was seen to give another size for minutes, while the file was whole
            # and a new session gave the right one. The content is compared at the end of the install.
            self.connect()
            size = self.ftp.size(self.path(name))
            if size != len(data):
                raise Refused(f"{name}: {size} bytes on the console, {len(data)} sent")

    def delete(self, name):
        if self.size(name) is not None:
            self.ftp.delete(self.path(name))
            parent, _, last = self.path(name).rpartition("/")
            del self.folder(parent)[last]


def load(config, override=""):
    """The files to send and their receipt. Refuses anything that the receipt does not describe."""
    out, work = Path(config["out"]).expanduser(), Path(config["work"]).expanduser()
    files = digests(out, skip=(RECEIPT, MANIFEST))
    text = manifest_text(files)
    sha = hashlib.sha256(text.encode()).hexdigest()
    path = work / "receipt.json"
    if override:
        receipt = dict(version=1, override=override, files=len(files), manifest_sha256=sha)
        receipt["id"] = identity(receipt)
    elif not path.is_file():
        raise Refused("no receipt: run release.py")
    else:
        receipt = json.loads(path.read_text(encoding="utf-8"))
        if receipt["id"] != identity(receipt):
            raise Refused("the receipt was edited")
        if receipt["manifest_sha256"] != sha:
            raise Refused("the files are not the ones of the receipt")
    check_level_pack(config, files, receipt)
    if FLIGHT_PACK in files:
        sent = set(shipped(files, config))
        for name in files:
            if name == FLIGHT_PACK or (name.startswith("sp01b/E") and name.endswith((".vsc", ".vsc.vsl"))):
                if name not in sent:
                    raise Refused("install would omit " + name)
    return out, files, text, receipt


def shipped(files, config):
    """The files that go to the console: no reports, and one copy of the packages that zones share."""
    seen, names = {}, []
    for name in sorted(files):
        if name.endswith(tuple(config.get("host_only", []))):
            continue
        if any(fnmatch.fnmatch(name, p) for p in config.get("once", [])):
            first = seen.setdefault(name.rpartition("/")[2], name)
            if files[first] != files[name]:
                raise Refused(f"{first} and {name} should be the same file")
            if first != name:
                continue
        names.append(name)
    return names


def order(name):
    """The executable last, and indexes after the files they name."""
    return (2 if name == EBOOT else 1 if name.endswith((".gen", ".vsc", ".sources", ".id")) else 0, name)


def console_state(console):
    """Manifest of the console, and whether a receipt says that it is complete."""
    text = console.get(MANIFEST)
    if text is None:
        return {}, None
    receipt = console.get(RECEIPT)
    receipt = json.loads(receipt) if receipt else None
    if receipt and receipt["manifest_sha256"] != hashlib.sha256(text).hexdigest():
        raise Refused("the console manifest is not the one of its receipt")
    return parse_manifest(text.decode()), receipt


def check_existing_pack(console, files):
    # The game discovers a pack by its filename, even outside the manifest.
    if FLIGHT_PACK not in files and console.size(FLIGHT_PACK) is not None:
        raise Refused("a previous sp01b/levels.vlp would remain installed")


def difference(console, out, files, config):
    check_existing_pack(console, files)
    there, receipt = console_state(console)
    todo = [k for k in shipped(files, config) if
            there.get(k) != files[k] or console.size(k) != (out / k).stat().st_size]
    return sorted(todo, key=order), receipt


def protected(console, config):
    """Hash of every file that an install must leave alone."""
    state = {}
    for folder in config.get("protect", []):
        for name, size in sorted(console.folder(config["data"] + "/" + folder).items()):
            if size is not None:
                state[folder + "/" + name] = hashlib.sha256(console.get(folder + "/" + name)).hexdigest()
    return state


def install(console, config, override=""):
    out, files, text, receipt = load(config, override)
    todo, old = difference(console, out, files, config)
    before = protected(console, config)
    there, _ = console_state(console)
    console.delete(RECEIPT)
    # The manifest only names files that are whole on the console, so a stopped install resumes.
    whole = {k: h for k, h in there.items() if k in files and k not in todo}
    console.put(MANIFEST, manifest_text(whole).encode())
    for i, name in enumerate(todo, 1):
        data = (out / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != files[name]:
            raise Refused(f"{name} changed during the install")
        console.put(name, data)
        whole[name] = files[name]
        if i % 25 == 0:
            console.put(MANIFEST, manifest_text(whole).encode())
            print(f"{i}/{len(todo)} {name}", flush=True)
    wrong = [k for k in todo if hashlib.sha256(console.get(k)).hexdigest() != files[k]]
    if wrong:
        raise Refused("read-back differs: " + ", ".join(wrong[:5]))
    if protected(console, config) != before:
        raise Refused("a protected file changed")
    console.put(MANIFEST, text.encode())
    console.put(RECEIPT, json.dumps(receipt).encode())
    print(f"installed {receipt['id']}, {len(todo)} files sent and read back"
          + (f", was {old['id']}" if old else ""))


def read_back(console, out, files, config):
    """Read every file of the release on the console, and refuse at the first difference."""
    names = shipped(files, config)
    wrong = [k for k in names if console.size(k) != (out / k).stat().st_size]
    if wrong:
        raise Refused(f"{len(wrong)} files have another size: " + ", ".join(wrong[:5]))
    total, done, begin, shown = sum((out / k).stat().st_size for k in names), 0, time.monotonic(), 0
    for i, name in enumerate(names, 1):
        if console.sha256(name) != files[name]:
            raise Refused("read-back differs: " + name)
        done += (out / name).stat().st_size
        if time.monotonic() - shown > 30:
            shown = time.monotonic()
            print(f"{i}/{len(names)} {done / 1e6:.0f}/{total / 1e6:.0f} MB, "
                  f"{done / 1e6 / max(shown - begin, 1):.1f} MB/s", flush=True)
    print(f"{len(names)} files read back, {total / 1e6:.0f} MB, all equal")


def adopt(console, config):
    out, files, text, receipt = load(config)
    check_existing_pack(console, files)
    before = protected(console, config)
    read_back(console, out, files, config)
    if protected(console, config) != before:
        raise Refused("a protected file changed")
    console.delete(RECEIPT)
    console.put(MANIFEST, text.encode())
    console.put(RECEIPT, json.dumps(receipt).encode())
    print("the console holds", receipt["id"])


def verify(console, config, full=False):
    """The console holds exactly this release: the receipt, the executable and every size."""
    out, files, _, receipt = load(config)
    todo, there = difference(console, out, files, config)
    if not there or there["id"] != receipt["id"]:
        raise Refused(f"the console holds {there and there['id']}, not {receipt['id']}")
    if todo:
        raise Refused(f"{len(todo)} files differ: " + ", ".join(todo[:5]))
    if hashlib.sha256(console.get(EBOOT)).hexdigest() != files[EBOOT]:
        raise Refused("another executable is installed")
    if full:
        read_back(console, out, files, config)
    print("the console holds", receipt["id"])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("config")
    parser.add_argument("action", choices=("plan", "install", "verify", "adopt"))
    parser.add_argument("--full", action="store_true", help="verify: read every file back")
    parser.add_argument("--override", default="", metavar="REASON")
    a = parser.parse_args()
    config = json.loads(Path(a.config).read_text(encoding="utf-8"))
    try:
        if a.action in ("install", "adopt") and config.get("guard"):
            # For example: is the console reserved for this work?
            if subprocess.run(["bash", "-c", config["guard"]]).returncode:
                raise Refused("the guard command refused the console")
        console = Console(config)
        if a.action == "plan":
            out, files, _, receipt = load(config, a.override)
            todo, there = difference(console, out, files, config)
            print(f"console {there and there['id']}, release {receipt['id']}: {len(todo)} files, "
                  f"{sum((out / k).stat().st_size for k in todo) / 1e6:.0f} MB")
        elif a.action == "install":
            install(console, config, a.override)
        elif a.action == "adopt":
            adopt(console, config)
        else:
            verify(console, config, a.full)
    except Refused as e:
        print("refused:", e, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
