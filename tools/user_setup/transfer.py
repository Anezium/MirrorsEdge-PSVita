"""Install only the verified data set. Never remove unrelated card contents."""
from contextlib import closing, redirect_stdout, ExitStack
import ftplib
import hashlib
import io
import json
import os
from pathlib import Path
import struct
import tempfile
import zipfile

import card
from install import Console, order
from release import RECEIPT as BUILD_RECEIPT, digest, identity
from . import APP_DATA, ROOT, TITLE_ID
from .manifest import (MANIFEST, RECEIPT, checked, desktop_file, plain, protected, retained,
                       signature, verify, write_manifest)


def mounts():
    if os.name == 'nt':
        paths = (Path(f'{c}:/') for c in 'DEFGHIJKLMNOPQRSTUVWXYZ' if card.drive_type(c) == card.REMOVABLE)
    else:
        paths = [p for d in (Path('/Volumes'), Path('/media') / os.environ.get('USER', ''),
                             Path('/run/media') / os.environ.get('USER', ''), Path('/mnt'))
                 if d.is_dir() for p in d.iterdir()]
    return [p for p in paths if any((p / n).is_dir() for n in ('app', 'data'))]


def saves(root):
    result = {}
    if root.exists():
        for path in root.rglob('*'):
            plain(path)
            rel = path.relative_to(root)
            if path.is_file() and not desktop_file(path) and any(map(protected, rel.parts)):
                result[rel.as_posix()] = card.sha256(path)
    return result


def snapshot(mount, data):
    """Include standalone VitaShell save directories as well as game-local saves."""
    roots = [data, mount / 'savedata', mount / 'data/savedata', mount / 'user/00/savedata' / TITLE_ID]
    state = {}
    for folder in roots:
        if folder == data:
            state[folder] = saves(folder)
        elif folder.exists():
            state[folder] = {p: card.sha256(p) for p in plain(folder).rglob('*')
                             if plain(p).is_file() and not desktop_file(p)}
    return state


def receipt(source, files):
    row = dict(files=len(files), manifest_sha256=digest(source / MANIFEST))
    row['id'] = identity(row)
    return json.dumps(row, sort_keys=True).encode()


def verified_output(folder, **kwargs):
    stamp = checked(folder, RECEIPT)
    files = verify(folder, exact=not stamp.is_file(), allow_saves=True, **kwargs)
    if stamp.exists() and stamp.read_bytes() != receipt(folder, files):
        raise ValueError('SHA-256 — ' + RECEIPT)
    return files


def shrink(output, dry_run=False, callback=None, cancel_event=None):
    """Only prune verified, manifest-owned packages. Leave saves and other card files alone."""
    root = plain(Path(output).expanduser()).resolve()
    folder = checked(root, APP_DATA)
    if folder.is_relative_to(ROOT) or any(protected(p) or p == '.git' for p in root.parts):
        raise ValueError(str(root))
    metadata = [MANIFEST]
    if checked(folder, RECEIPT).exists():
        metadata.append(RECEIPT)
    snapshots = {name: signature(checked(folder, name)) for name in metadata}
    files = verified_output(folder, cancel_event=cancel_event, callback=callback, snapshots=snapshots)
    kept = retained(files)
    remove = files.keys() - kept.keys()
    size = sum(snapshots[name][2] for name in remove)
    result = dict(ok=True, output=str(folder), dry_run=dry_run, files=len(remove), bytes=size)
    check_cancel(cancel_event)
    if dry_run or not remove:
        return result
    # Prepare the new index and USB receipt on the same volume before any move.
    # Roll back all renames on an I/O failure, including a failed receipt update.
    with tempfile.TemporaryDirectory(dir=folder, prefix='.shrink-') as tmp:
        stage = Path(tmp)
        write_manifest(stage, kept)
        if RECEIPT in metadata:
            (stage / RECEIPT).write_bytes(receipt(stage, kept))
        for name, before in snapshots.items():
            if signature(checked(folder, name)) != before:
                raise ValueError(f'Changed / modifié — {name}')
        check_cancel(cancel_event)
        with ExitStack() as rollback:
            for i, name in enumerate(sorted(remove)):
                source = checked(folder, name)
                backup = stage / str(i)
                source.rename(backup)
                rollback.callback(backup.rename, source)
            for name in metadata:
                target = checked(folder, name)
                backup = stage / (name + '.old')
                target.rename(backup)
                rollback.callback(backup.replace, target)
                (stage / name).rename(target)
            rollback.pop_all()
    return result


def writable(root, name):
    path = checked(root, name)
    for p in (path, plain(path.with_name(path.name + '.part'))):
        if p.exists() and (not p.is_file() or p.stat().st_nlink != 1):
            raise ValueError(f'Unsafe / interdit — {p}')
    return path


def local(output, mount, usb=True, callback=None, cancel_event=None):
    if usb and str(mount) == 'auto':
        options = mounts()
        if len(options) != 1:
            raise ValueError(f'USB — {options}')
        mount = options[0]
    root = plain(Path(mount).expanduser()).resolve()
    src = checked(Path(output).expanduser().resolve(), APP_DATA)
    dst = checked(root, APP_DATA)
    if (root.is_relative_to(ROOT) or dst.is_relative_to(src) or src.is_relative_to(dst)
            or any(protected(p) for p in root.parts)):
        raise ValueError(str(root))
    if usb:
        if (root == Path(root.anchor) and (os.name != 'nt' or card.drive_type(root.drive[0]) != card.REMOVABLE)
                or not any(plain(root / n).is_dir() for n in ('app', 'data'))):
            raise ValueError(f'VitaShell USB — {root} (app/ | data/)')
    files = verify(src, cancel_event=cancel_event)
    before = snapshot(root, dst)
    stamp = writable(dst, RECEIPT)
    build = writable(dst, BUILD_RECEIPT)
    manifest = writable(dst, MANIFEST)
    data = receipt(src, files)
    todo = []
    for name in sorted(files, key=order):
        check_cancel(cancel_event)
        target = writable(dst, name)
        if not target.is_file() or card.sha256(target) != files[name]:
            todo.append(name)
    check_cancel(cancel_event)
    if not todo and manifest.is_file() and digest(manifest) == digest(src / MANIFEST) and stamp.is_file() and stamp.read_bytes() == data:
        if snapshot(root, dst) != before:
            raise ValueError('Save / sauvegarde — SHA-256')
        build.unlink(missing_ok=True)
        return dict(ok=True, files=0, bytes=0)
    root.mkdir(exist_ok=True, parents=True)
    card.check_room(root, sum((src / n).stat().st_size for n in todo))
    dst.mkdir(parents=True, exist_ok=True)
    build.unlink(missing_ok=True)
    stamp.unlink(missing_ok=True)
    sent = 0
    try:
        for i, name in enumerate(todo, 1):
            progress(callback, cancel_event, i, len(todo), name)
            source, target = src / name, writable(dst, name)
            target.parent.mkdir(parents=True, exist_ok=True)
            sent += copy(source, target, files[name])
            if card.sha256(target) != files[name]:
                raise ValueError(f'SHA-256 — {name}')
        check_cancel(cancel_event)
        copy(src / MANIFEST, writable(dst, MANIFEST), digest(src / MANIFEST))
        if receipt(dst, files) != data:
            raise ValueError(f'SHA-256 — {MANIFEST}')
    finally:
        if snapshot(root, dst) != before:
            raise ValueError('Save / sauvegarde — SHA-256')
    check_cancel(cancel_event)
    part = writable(dst, RECEIPT).with_name(stamp.name + '.part')
    card.write(part, data)
    part.replace(stamp)
    return dict(ok=True, files=len(todo), bytes=sent)


def copy(source, target, expected):
    # card.copy_pack reports its verified resume position on stdout. Keep CLI
    # JSON clean, and charge only the bytes following that position.
    with redirect_stdout(io.StringIO()) as log:
        card.copy_pack(source, target, expected)
    message = log.getvalue()
    offset = int(message.rpartition(' at byte ')[2]) if message else 0
    return source.stat().st_size - offset


def check_cancel(cancel):
    if cancel and cancel.is_set():
        raise InterruptedError('Cancelled / annulé')


def progress(callback, cancel, i, count, label):
    if callback:
        callback(i, count, label, 100 * i // count)
    check_cancel(cancel)


class Vita(Console):
    """Use the deployer's FTP login, paths and streaming reads."""
    def size(self, name):
        try:
            return self.ftp.size(self.path(name))
        except ftplib.error_perm as exc:
            if not str(exc).startswith('550'):
                raise
            return None

    def ensure_path(self, name):
        parent = self.config['data']
        for part in name.split('/')[:-1]:
            parent += '/' + part
            if parent not in self.listed:
                try:
                    self.ftp.mkd(parent)
                except ftplib.error_perm as exc:
                    if not str(exc).startswith('550'):
                        raise
                self.listed[parent] = True

    def previous(self, prefix):
        """Only trust a completed transfer's index. Never use its paths to write."""
        try:
            stamp = json.loads(self.get(prefix + RECEIPT) or b'null')
            raw = self.get(prefix + MANIFEST)
            if (isinstance(stamp, dict) and raw and identity(stamp) == stamp.get('id')
                    and hashlib.sha256(raw).hexdigest() == stamp.get('manifest_sha256')):
                files = json.loads(raw)['files']
                if isinstance(files, dict):
                    return files
        except (ValueError, KeyError, TypeError):
            pass
        return {}

    def send(self, name, stream, length, sha):
        self.ensure_path(name)
        part = name + '.part'
        offset = self.size(part) or 0
        if offset and offset <= length:
            prefix = hashlib.sha256()
            left = offset
            while left:
                chunk = stream.read(min(left, card.BLOCK))
                if not chunk:
                    raise EOFError(name)
                prefix.update(chunk)
                left -= len(chunk)
            if self.sha256(part, tries=1) != prefix.hexdigest():
                offset = 0
        else:
            offset = 0
        stream.seek(offset)
        if offset < length or not length:
            try:
                self.ftp.storbinary('STOR ' + self.path(part), stream, 262144, rest=offset or None)
            except ftplib.error_perm:
                if not offset:
                    raise
                stream.seek(0)
                offset = 0
                self.ftp.storbinary('STOR ' + self.path(part), stream, 262144)
        if self.size(part) != length or self.sha256(part, tries=1) != sha:
            raise ValueError(f'SHA-256 — {part}')
        try:
            self.ftp.rename(self.path(part), self.path(name))
        except ftplib.error_perm:
            if self.size(name) is None:
                raise
            self.ftp.delete(self.path(name))
            self.ftp.rename(self.path(part), self.path(name))
        if self.size(name) != length:
            raise ValueError(name)
        return length - offset


def check_title(sfo):
    """Match the updater's PSF bounds and require one exact TITLE_ID string."""
    if len(sfo) < 20 or sfo[:8] != b'\0PSF\1\1\0\0':
        raise ValueError('Invalid param.sfo')
    keys, data, count = struct.unpack_from('<III', sfo, 8)
    if not 20 + 16 * count <= keys <= data <= len(sfo):
        raise ValueError('Invalid param.sfo tables')
    found = False
    for i in range(count):
        key, fmt, size, capacity, offset = struct.unpack_from('<HHIII', sfo, 20 + 16 * i)
        end = sfo.find(b'\0', keys + key, data)
        if end < 0 or size > capacity or data + offset + capacity > len(sfo):
            raise ValueError('Invalid param.sfo entry')
        if sfo[keys + key:end] == b'TITLE_ID':
            value = sfo[data + offset:data + offset + size]
            if found or fmt != 0x204 or value != TITLE_ID.encode('ascii') + b'\0':
                raise ValueError(f'Expected TITLE_ID {TITLE_ID}')
            found = True
    if not found:
        raise ValueError('Missing TITLE_ID')


def validate_vpk(path):
    if path.suffix.lower() != '.vpk' or not path.is_file():
        raise ValueError(str(path))
    try:
        with zipfile.ZipFile(path) as archive:
            names = [name.casefold() for name in archive.namelist()]
            for name in ('eboot.bin', 'sce_sys/param.sfo'):
                if names.count(name) != 1 or not archive.getinfo(name).file_size:
                    raise ValueError(f'Invalid VPK entry — {name}')
            if archive.getinfo('sce_sys/param.sfo').file_size >= 16384:
                raise ValueError('Oversized param.sfo')
            check_title(archive.read('sce_sys/param.sfo'))
            if archive.testzip() is not None:
                raise ValueError(f'Invalid VPK — {path}')
    except (zipfile.BadZipFile, KeyError) as exc:
        raise ValueError(f'Invalid VPK — {path} — {exc}') from exc


def ftp(output, address, vpk=None, callback=None, cancel_event=None):
    host, _, port = address.partition(':')
    base = 'ux0:/'
    if vpk:
        vpk = Path(vpk).expanduser()
        validate_vpk(vpk)
    else:
        source = checked(Path(output).expanduser().resolve(), APP_DATA)
        files = verify(source, cancel_event=cancel_event)
    vita = Vita(dict(host=host, port=int(port or 1337), data=base.rstrip('/')))
    with closing(vita.ftp):
        if vpk:
            with vpk.open('rb') as stream:
                sent = vita.send('me_vita.vpk', stream, vpk.stat().st_size, digest(vpk))
            return dict(ok=True, files=1, bytes=sent, path=base + 'me_vita.vpk')
        prefix = APP_DATA + '/'
        stamp = prefix + RECEIPT
        data = receipt(source, files)
        previous = vita.previous(prefix)
        todo = []
        for name in sorted(files, key=order):
            check_cancel(cancel_event)
            remote = prefix + name
            if (vita.size(remote) != (source / name).stat().st_size
                    or (previous.get(name) != files[name] and vita.sha256(remote, tries=1) != files[name])):
                todo.append(name)
        check_cancel(cancel_event)
        if vita.size(prefix + BUILD_RECEIPT) is not None:
            vita.ftp.delete(vita.path(prefix + BUILD_RECEIPT))
        if not todo and previous == files and vita.get(stamp) == data:
            return dict(ok=True, files=0, bytes=0)
        if vita.size(stamp) is not None:
            vita.ftp.delete(vita.path(stamp))
        sent = 0
        for i, name in enumerate(todo, 1):
            progress(callback, cancel_event, i, len(todo), name)
            path = source / name
            with path.open('rb') as stream:
                sent += vita.send(prefix + name, stream, path.stat().st_size, files[name])
        for name, payload in ((prefix + MANIFEST, (source / MANIFEST).read_bytes()), (stamp, data)):
            check_cancel(cancel_event)
            vita.send(name, io.BytesIO(payload), len(payload), hashlib.sha256(payload).hexdigest())
        return dict(ok=True, files=len(todo), bytes=sent)
