"""Build the install tree out of place from the checked, full loose cook."""
from pathlib import Path
import shutil
import tempfile

import mepak
from recipes.signed import revision
from release import digest
from . import manifest, tutorial


def pack(run, root, names, archive, partition, mode):
    if mode not in ('fine', 'whole') or not names:
        raise ValueError(f'Invalid MPK2 inputs for {archive.name}')
    archive.parent.mkdir(parents=True, exist_ok=True)
    listing = run.work / (archive.name + '.list')
    listing.write_text(''.join(n + '\n' for n in sorted(names)), encoding='utf-8', newline='\n')
    flags = ['--no-vsc-split'] if mode == 'whole' else []
    run('me_pack_v2', '--pack', root, archive, '--partition', partition,
        '--list', listing, '--lz4', '--transpose', *flags)
    if archive.stat().st_size >= 2**32:
        raise ValueError(f'FAT32 — {archive.name}')
    sha = digest(archive)
    run('me_pack_v2', '--verify', archive, root, '--list', listing)
    if digest(archive) != sha:
        raise manifest.hash_mismatch(archive.name)
    return sha


def deliver(run, loose, chapters, mode):
    files = manifest.inventory(loose)
    manifest.retained(files)  # Check loader aliases before reducing packages.
    dest = run.work / 'delivery'
    dest.mkdir()
    output, common, languages, graphics = {}, [], [], []
    for name, sha in files.items():
        path = Path(name)
        if path.suffix.lower() == '.mp4':
            target = dest / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(loose / name, target)
            output[name] = sha
        elif path.parts[0] in chapters:
            continue
        elif tutorial.graphics(name):
            graphics.append(path.name)
        elif 'Localization' in path.parts or 'audio' in path.parts or name == 'languages.txt':
            languages.append(name)
        else:
            common.append(name)
    for name, source, paths, part in (
            ('common.mpk2', loose, common, 'common'),
            ('lang.mpk2', loose, languages, 'lang'),
            (tutorial.ARCHIVE, loose / 'sp00', graphics, 'chapter')):
        output[name] = pack(run, source, paths, dest / name, part, mode)
    for chapter in chapters:
        source = loose / chapter
        if not mepak.STORY.fullmatch(chapter) or not (source / 'levels.vlp').is_file():
            raise ValueError('Missing chapter ' + chapter)
        with tempfile.TemporaryDirectory(dir=run.work, prefix='strip-') as tmp:
            stage = Path(tmp) / 'stage'
            receipt = Path(tmp) / 'inventory'
            with receipt.open('wb') as stream:
                run('me_strip_upk', '--in', source, '--out', stage, '--rekey-alc', '--inventory', stdout=stream)
            rows = receipt.read_text(encoding='utf-8')
            mepak.verify_delivery(stage, chapter, files, rows, source)
            name = chapter + '.mpk2'
            members = [n for n in manifest.inventory(stage) if not n.lower().endswith('.mp4')]
            output[name] = pack(run, stage, members, dest / name, 'chapter', mode)
            mepak.verify_delivery(stage, chapter, files, rows, source)
    if manifest.inventory(loose) != files:
        raise ValueError('Source changed during packaging')
    (dest / 'cooked.rev').write_bytes(revision(run.tools).encode('ascii'))
    output['cooked.rev'] = digest(dest / 'cooked.rev')
    manifest.write_manifest(dest, output, {n: (dest / n).stat().st_size for n in output})
    manifest.verify(dest, tools=run.tools, cancel_event=run.cancel)
    return dest, len(output)
