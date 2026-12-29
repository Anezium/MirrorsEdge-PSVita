"""Player manifests describe data only. They are never release credentials."""
import json
import re

from release import digest
from install import shipped, PLAYER_FILES

MANIFEST = 'setup.manifest.json'
RECEIPT = 'setup.receipt'
PROTECTED = {'savedata', 'save', 'trial-save', 'route-save', 'test-save', 'profile.sav', 'settings.sav'}
RESERVED = {MANIFEST, RECEIPT, 'build.manifest', 'build.receipt', 'eboot.bin', *PLAYER_FILES}


def desktop_file(path):
    return path.name.casefold() in ('.ds_store', 'thumbs.db')


def protected(part):
    return part.casefold() in PROTECTED or part.casefold().endswith('.sav')


def safe(name):
    for part in name.split('/'):
        if (not part or part.endswith((' ', '.')) or protected(part) or part.casefold() in RESERVED
                or part.casefold().endswith(('.part', '.vpk', '.receipt', '.flag'))
                or re.search(r'[\\:*?"<>|\x00-\x1f]', part)
                or re.fullmatch(r'(?i)(con|prn|aux|nul|com\d|lpt\d|.{1,6}~\d+)(\..*)?', part)):
            raise ValueError(f'Unsafe / interdit — {name}')


def plain(path):
    if path.is_symlink() or path.is_junction():
        raise ValueError(f'Link / lien — {path}')
    if path.exists() and not (path.is_dir() or path.is_file()):
        raise ValueError(str(path))
    return path


def checked(root, name):
    path = plain(root)
    for part in name.split('/'):
        path = plain(path / part)
    return path


def inventory(root):
    files = {}
    seen = set()
    for path in plain(root).rglob('*'):
        name = path.relative_to(root).as_posix()
        plain(path)
        if name in (MANIFEST, RECEIPT) or desktop_file(path):
            continue
        safe(name)
        if name.casefold() in seen:
            raise ValueError(f'Duplicate / doublon — {name}')
        seen.add(name.casefold())
        if path.is_file():
            files[name] = digest(path)
    if not files or set(shipped(files, {})) != set(files):
        raise ValueError('Invalid data / données invalides')
    return files


def publish(root):
    files = inventory(root)
    path = plain(root / MANIFEST)
    if path.exists() and path.stat().st_nlink != 1:
        raise ValueError(str(path))
    path.write_text(json.dumps({'files': files}, sort_keys=True, indent=2) + '\n', encoding='utf-8')
    return verify(root)


def verify(root, exact=True, cancel_event=None):
    path = checked(root, MANIFEST)
    data = json.loads(path.read_text(encoding='utf-8'))
    files = data.get('files') if isinstance(data, dict) else None
    if not isinstance(files, dict) or not files:
        raise ValueError(str(path))
    for name, sha in files.items():
        if cancel_event and cancel_event.is_set():
            raise InterruptedError('Cancelled / annulé')
        safe(name)
        if not isinstance(sha, str) or not re.fullmatch('[a-f0-9]{64}', sha):
            raise ValueError(name)
        if digest(checked(root, name)) != sha:
            raise ValueError(f'SHA-256 — {name}')
    if exact:
        actual = {p.relative_to(root).as_posix() for p in root.rglob('*') if plain(p).is_file() and not desktop_file(p)}
        if (actual != {*files, MANIFEST} or len({n.casefold() for n in files}) != len(files)):
            raise ValueError(f'SHA-256 — {path}')
    return files
