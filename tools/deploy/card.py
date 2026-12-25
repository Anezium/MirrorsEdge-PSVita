"""The memory card of the console as a drive of this PC (the USB mode of VitaShell). install.py --drive uses it.

A read after a write must come from the card, not from the memory of Windows. So files are written through, flushed, and
read back without the cache. The same works on a plain folder, to rehearse an install: a folder is never ejected.
"""
import ctypes
import hashlib
import mmap
import os
import re
import shutil
from pathlib import Path

from release import EBOOT, Refused

BLOCK = 1 << 20
WINDOWS = os.name == "nt"
REMOVABLE = 2
MARGIN = 200 << 20  # bytes that stay free


def kernel():
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateFileW.restype = ctypes.c_void_p
    k.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
    k.ReadFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_void_p]
    k.DeviceIoControl.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32,
                                  ctypes.c_void_p, ctypes.c_void_p]
    k.CloseHandle.argtypes = k.FlushFileBuffers.argtypes = [ctypes.c_void_p]
    return k


def opened(k, path, access, share, flags):
    handle = k.CreateFileW(str(path), access, share, None, 3, flags, None)  # OPEN_EXISTING
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    return handle


def pieces(path):
    """The bytes of a file as the card holds them."""
    if not WINDOWS:
        with open(path, "rb") as f:
            os.fsync(f.fileno())
            os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
            while piece := f.read(BLOCK):
                yield piece
        return
    k = kernel()
    handle = opened(k, path, 0x80000000, 1, 0x20000000 | 0x08000000)  # GENERIC_READ, no buffering, in sequence
    room = mmap.mmap(-1, BLOCK)  # starts at a page, as an unbuffered read asks
    view = (ctypes.c_char * BLOCK).from_buffer(room)
    try:
        count = ctypes.c_uint32()
        while True:
            if not k.ReadFile(handle, view, BLOCK, ctypes.byref(count), None):
                raise ctypes.WinError(ctypes.get_last_error())
            if not count.value:
                return
            yield room[:count.value]
    finally:
        k.CloseHandle(handle)
        del view
        room.close()


def sha256(path):
    sha = hashlib.sha256()
    for piece in pieces(path):
        sha.update(piece)
    return sha.hexdigest()


def write(path, data):
    """Write a file whole and read it back from the card."""
    with open(path, "wb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    if sha256(path) != hashlib.sha256(data).hexdigest():
        raise Refused(f"read-back differs: {path}")


def drive_type(letter):
    return ctypes.windll.kernel32.GetDriveTypeW(letter + ":\\") if WINDOWS else None


def root_of(name, app, data):
    """The folder that stands for the partition of the console: a drive "X:", or a plain folder for a rehearsal.
    app, data: the folders of the game below it. Another drive than the card of this console is refused."""
    letter = re.fullmatch(r"([A-Za-z]):[\\/]?", name)
    if letter:
        if not WINDOWS:
            raise Refused("a drive letter works with the Python of Windows only")
        if letter[1].upper() == os.environ.get("SystemDrive", "C:")[0].upper() or drive_type(letter[1]) != REMOVABLE:
            raise Refused(f"{name} is not a removable drive")
        root = Path(letter[1].upper() + ":\\")
    else:
        root = Path(name).resolve()
        if root == Path(root.anchor):
            raise Refused(f"{name}: name a drive as X:")
    for folder, inside in ((app, EBOOT), (app, "sce_sys/param.sfo"), (data, "")):
        if not (root / folder / inside).exists():
            raise Refused(f"{name} does not hold {folder}/{inside}: this is not the card with the game")
    title = app.rpartition("/")[2].encode()
    if title not in (root / app / "sce_sys/param.sfo").read_bytes():
        raise Refused(f"{name}: {app} is not the app {title.decode()}")
    return root, letter[1].upper() if letter else None


def check_room(root, needed):
    free = shutil.disk_usage(root).free
    if free < needed + MARGIN:
        raise Refused(f"{free / 1e6:.0f} MB free on the card, {needed / 1e6:.0f} MB to write")


def eject(letter):
    """Flush the drive, close it for every program and take it off. Returns what the person must still do, or nothing."""
    k = kernel()
    count = ctypes.c_uint32()
    try:
        handle = opened(k, f"\\\\.\\{letter}:", 0xC0000000, 3, 0)  # read and write, shared
    except OSError as e:
        return f"cannot open the drive ({e}): eject {letter}: by hand before the cable leaves"
    try:
        k.FlushFileBuffers(handle)

        def ask(code):
            return k.DeviceIoControl(handle, code, None, 0, None, 0, ctypes.byref(count), None)
        if not ask(0x00090018):  # FSCTL_LOCK_VOLUME
            return f"a program still uses the drive: close its windows and eject {letter}: by hand"
        if not ask(0x00090020) or not ask(0x002D4808):  # FSCTL_DISMOUNT_VOLUME, IOCTL_STORAGE_EJECT_MEDIA
            return f"Windows did not eject the drive: eject {letter}: by hand"
    finally:
        k.CloseHandle(handle)
    return None
