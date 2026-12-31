"""Assemble the Windows setup ZIP from the matching frozen app and native tools."""
import argparse
from pathlib import Path
import re
import subprocess
import zipfile

from tools.user_setup.package_macos import PROGRAMS, REVISION, check_header


def dependencies(binary):
    pe = subprocess.check_output(['llvm-readobj', '--coff-imports', binary], text=True)
    if binary.suffix.lower() == '.exe' and 'waveout' in pe.lower():
        raise ValueError(f'WaveOut import in {binary}')
    return re.findall(r'(?im)^\s*Name: (\S+\.dll)\s*$', pe)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('out', type=Path)
    parser.add_argument('--app', type=Path, required=True, help='Matching PyInstaller one-file ME-Setup.exe')
    parser.add_argument('--runtime', type=Path, action='append', required=True,
                        help='Directory of redistributable DLLs and FFmpeg binaries')
    parser.add_argument('--notices', type=Path, required=True)
    args = parser.parse_args()
    header = args.build / 'generated/collision_revision.h'
    check_header(header)
    dependencies(args.app)
    files = {'ME-Setup.exe': args.app, 'cook-tools/generated/collision_revision.h': header,
             'LICENSE': Path('LICENSE'), 'PLAYER_SETUP.md': Path('docs/PLAYER_SETUP.md'),
             'THIRD-PARTY-LICENSES.txt': args.notices}
    pending = ['lzo2.dll', *(name + '.exe' for name in PROGRAMS)]
    seen = set()
    while pending:
        name = pending.pop()
        if Path(name).name != name or ':' in name:
            raise ValueError(name)
        if name.casefold() in seen:
            continue
        seen.add(name.casefold())
        roots = [args.build]
        if name.lower().endswith('.dll') or name in ('ffmpeg.exe', 'ffprobe.exe'):
            roots.extend(args.runtime)
        path = next((root / name for root in roots if (root / name).is_file()), None)
        if path is None:
            # System DLLs come from Windows, never from a developer's PATH.
            if name.lower().startswith(('api-ms-', 'ext-ms-')) or (Path('C:/Windows/System32') / name).is_file():
                continue
            raise FileNotFoundError(name)
        if path.stem in PROGRAMS[:-2] and REVISION.encode() not in path.read_bytes():
            raise ValueError(f'{path}: wrong or missing collision revision')
        files['cook-tools/' + name] = path
        pending.extend(dependencies(path))
    args.out.mkdir(parents=True, exist_ok=True)
    archive = args.out / 'ME-Setup-v0.0.6-win64.zip'
    with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED) as out:
        for name, path in sorted(files.items()):
            out.write(path, name)
    with zipfile.ZipFile(archive) as check:
        if check.testzip() is not None:
            raise ValueError(archive)


if __name__ == '__main__':
    main()
