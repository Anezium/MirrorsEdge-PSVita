"""Public player setup tests. All data is synthesized in temporary directories."""
import json
import os
from pathlib import Path
import runpy
import socket
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.user_setup import detect, pipeline, transfer
from tools.user_setup.manifest import MANIFEST, RECEIPT, inventory, publish, verify


def put(path, data=b'example'):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def package(tag=0x9E2A83C1, licensee=43):
    return struct.pack('<21I', tag, 536 | licensee << 16, 84, *([0] * 18))


def retail(root, codes=('INT',)):
    td = root / 'TdGame'
    for name in ('Core.u', 'Engine.u', 'TdGame.u', 'Maps/SP00/Tutorial_p.me1'):
        put(td / 'CookedPC' / name, package())
    for code in codes:
        put(td / 'Localization' / code / f'TdGame.{code}')
        if code not in ('POR', 'CZE', 'HUN'):
            put(td / f'CookedPC/Maps/SP00/Tutorial_p_LOC_{code}.upk', package())
            put(td / f'CookedPC/Maps/SP00/Tutorial_Aud_LOC_{code}.upk', package())
    put(td / 'Movies/startupmovie.bik')
    put(td / 'Config/DefaultEngine.ini')
    put(root / 'Engine/Config/BaseEngine.ini', b'Language=INT')
    return root


class Setup(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.game = retail(self.root / "GOG Games/Mirror's Edge")
        self.output = self.root / 'ux0_data_ready'
        self.src = self.output / 'data/me'
        self.usb = self.root / 'usb'
        self.dest = self.usb / 'data/me'

    def stage(self):
        put(self.src / 'plain/a.upk', b'abcdef')
        put(self.src / 'languages.txt', b'INT\n')
        publish(self.src)
        (self.usb / 'app').mkdir(parents=True)

    def test_vdf(self):
        library = self.root / 'Library Two'
        game = retail(library / 'steamapps/common/MiRRors EdGe')
        steam = self.root / 'Steam'
        path = put(steam / 'steamapps/libraryfolders.vdf', (
            r'"LibraryFolders" { "0" { "path" "C:\\Games\\Steam" "apps" { "123" "456" }}'
            f' "1" {{ "path" "{library}" }} // comment\n "2" "/missing" }}').encode())
        self.assertEqual(detect.libraries(path), [Path(r'C:\Games\Steam'), library, Path('/missing')])
        self.assertEqual(list(detect.steam_games(steam)), [game])
        self.assertFalse(detect.libraries(self.root / 'absent'))
        report = detect.validate(game, self.output)
        self.assertTrue(report['ok'], report)
        self.assertEqual(report['voice_langs'], ['INT'])
        self.assertEqual(report['text_langs'], ['INT'])

    def test_gog(self):
        codes = 'INT FRA DEU ESN ITA JPN POL POR CZE HUN RUS'.split()
        report = detect.validate(retail(self.game, codes), self.output)
        self.assertTrue(report['ok'], report)
        self.assertCountEqual(report['text_langs'], codes)
        self.assertCountEqual(report['voice_langs'], set(codes) - {'POR', 'CZE', 'HUN'})

    def test_version(self):
        put(self.game / 'TdGame/CookedPC/Core.u', package(licensee=44))
        r = detect.validate(self.game, self.output)
        self.assertFalse(r['ok'])
        self.assertIn('536, 44', str(r['errors']))

    def test_invalid(self):
        path = put(self.game / 'TdGame/CookedPC/Engine.u', package(tag=1))
        (self.game / 'TdGame/Movies/startupmovie.bik').unlink()
        (self.game / 'TdGame/Movies').rmdir()
        for lang in ('fr', 'en'):
            r = detect.validate(self.game, self.output, lang)
            self.assertFalse(r['ok'])
            self.assertIn('tag', str(r['errors']))
            self.assertIn('Movies', str(r['errors']))
        path.unlink()
        with patch('shutil.disk_usage') as space:
            space.return_value.free = 0
            errors = str(detect.validate(self.game, self.output)['errors'])
            self.assertIn('Engine.u', errors)
            self.assertIn('space', errors)

    def test_plan(self):
        p = pipeline.cook(self.game, self.output, self.root, dry_run=True)
        self.assertIn('sp09', p['chapters'])
        self.assertFalse(self.output.exists())
        with self.assertRaises(ValueError):
            pipeline.cook(self.game, self.output, self.root, dry_run=True, voice_langs='FRA')
        with self.assertRaises(ValueError):
            pipeline.cook(self.game, self.output, self.root, dry_run=True, chapters='../outside')

    def test_selection(self):
        retail(self.game, ['FRA', 'INT', 'POR', 'JPN'])
        plan = pipeline.cook(self.game, self.output, self.root, dry_run=True, text_langs='POR,FRA',
                             voice_langs='INT', chapters='SP03,sp03')
        self.assertEqual(plan['voice_langs'], ['INT'])
        self.assertEqual(plan['text_langs'], ['POR', 'FRA'])
        self.assertEqual(plan['chapters'], ['sp00', 'sp01a', 'sp01b', 'sp03'])
        with self.assertRaises(ValueError):
            pipeline.cook(self.game, self.output, self.root, dry_run=True, text_langs='JPN')
        with self.assertRaisesRegex(ValueError, 'Missing tools'):
            pipeline.cook(self.game, self.output, self.root)
        self.assertFalse(self.output.exists())

    def test_discovery(self):
        ea = retail(self.root / 'EA Games/Mirrors Edge')
        origin = retail(self.root / 'Origin Games/Mirrors Edge')
        with patch.object(Path, 'home', return_value=self.root):
            games = detect.find()
        self.assertEqual(games[ea], 'EA App')
        self.assertEqual(games[origin], 'Origin')
        self.assertEqual(games[self.game], 'GOG')

    def test_bundle(self):
        bundle = runpy.run_path(str(ROOT / 'tools/user_setup/hook-tools.user_setup.py'))
        resources = {Path(p).relative_to(ROOT).as_posix() for p, _ in bundle['datas']}
        self.assertTrue(all((ROOT / p).is_file() for p in resources))
        self.assertTrue({'tools/' + name + '.py' for name in pipeline.HELPERS} <= resources)
        self.assertFalse(any(Path(p).suffix in ('.upk', '.me1', '.bik', '.vpk') for p in resources))

    def test_usb(self):
        self.stage()
        for name in ('profile.sav', 'save/settings.sav', 'savedata/sub/slot'):
            put(self.dest / name, b'keep')
        before = transfer.saves(self.dest)
        self.assertEqual(len(before), 3)
        info = transfer.local(self.output, self.usb)
        self.assertEqual(info['bytes'], 10)
        self.assertEqual(before, transfer.saves(self.dest))
        self.assertEqual((self.dest / 'profile.sav').read_bytes(), b'keep')
        self.assertEqual((self.dest / 'save/settings.sav').read_bytes(), b'keep')
        self.assertTrue((self.dest / RECEIPT).is_file())
        self.assertEqual(verify(self.dest, exact=False), inventory(self.src))
        with self.assertRaises(ValueError):
            transfer.local(self.output, self.root / 'empty')
        self.assertEqual(transfer.local(self.output, self.root / 'export', usb=False)['bytes'], 10)

    def test_difference(self):
        self.stage()
        transfer.local(self.output, self.usb)
        with patch.object(transfer.card, 'copy_pack', side_effect=AssertionError('recopy')):
            self.assertEqual(transfer.local(self.output, self.usb)['bytes'], 0)
        put(self.dest / 'plain/a.upk', b'broken')
        self.assertEqual(transfer.local(self.output, self.usb)['bytes'], 6)
        self.assertEqual((self.dest / 'plain/a.upk').read_bytes(), b'abcdef')

    def test_readback(self):
        self.stage()
        copy = transfer.card.copy_pack

        def damaged(source, target, expected):
            copy(source, target, expected)
            if target.name == 'a.upk':
                target.write_bytes(b'broken')

        with patch.object(transfer.card, 'copy_pack', damaged):
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                transfer.local(self.output, self.usb)
        self.assertFalse((self.dest / RECEIPT).exists())

    def test_part(self):
        self.stage()
        part = put(self.dest / 'plain/a.upk.part', b'abc')
        self.assertEqual(transfer.local(self.output, self.usb)['bytes'], 7)
        self.assertFalse(part.exists())
        self.assertEqual((self.dest / 'plain/a.upk').read_bytes(), b'abcdef')

    def test_profile(self):
        self.stage()
        target = put(self.dest / 'profile.sav', b'keep')
        put(self.src / 'profile.sav', b'overwrite')
        with self.assertRaises(ValueError):
            publish(self.src)
            transfer.local(self.output, self.usb)
        self.assertEqual(target.read_bytes(), b'keep')

    def test_save_link_and_change(self):
        self.stage()
        target = put(self.dest / 'save/settings.sav', b'keep')
        part = self.dest / 'languages.txt.part'
        os.link(target, part)
        with self.assertRaises(ValueError):
            transfer.local(self.output, self.usb)
        self.assertEqual(target.read_bytes(), b'keep')
        part.unlink()
        with self.assertRaisesRegex(ValueError, 'sauvegarde'):
            transfer.local(self.output, self.usb, callback=lambda *_: target.write_bytes(b'changed elsewhere'))
        self.assertFalse((self.dest / RECEIPT).exists())

    def test_unsafe(self):
        self.stage()
        for name in ('../savedata', 'plain/SETTINGS.SAV', 'save/a', 'savedata/x',
                     'x\\..\\profile.sav', 'C:/save', '/x', 'profile.sav.', 'a.part'):
            with self.subTest(name=name), self.assertRaises(ValueError):
                put(self.src / MANIFEST, json.dumps({'files': {name: '0' * 64}}).encode())
                transfer.local(self.output, self.usb)
        publish(self.src)
        target = put(self.root / 'outside/a.upk', b'keep')
        self.dest.mkdir(parents=True)
        (self.dest / 'plain').symlink_to(target.parent, target_is_directory=True)
        with self.assertRaises(ValueError):
            transfer.local(self.output, self.usb)
        self.assertEqual(target.read_bytes(), b'keep')

    def test_cli(self):
        self.stage()
        for lang in ('fr', 'en'):
            for action in ('detect', 'plan', 'verify'):
                argv = ['--cli', action, '--output', self.output, '--lang', lang, '--json']
                if action != 'verify':
                    argv += ['--game', self.game]
                run = subprocess.run([sys.executable, '-S', '-m', 'tools.user_setup', *argv],
                                     cwd=ROOT, capture_output=True, text=True, env=dict(os.environ, DISPLAY=''))
                self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
                result = json.loads(run.stdout)
                self.assertTrue(result['ok'])
                self.assertEqual(result['message'], 'Succès' if lang == 'fr' else 'Success')
        put(self.src / 'languages.txt', b'bad')
        with self.assertRaises(ValueError):
            verify(self.src)

    def test_headless(self):
        command = [sys.executable, '-S', '-c',
                   "import sys; sys.modules['tkinter']=None; from tools.user_setup.app import main; sys.exit(main([]))"]
        run = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn('detect', run.stdout)
        run = subprocess.run([sys.executable, '-m', 'tools.user_setup', 'cook', '--dry-run',
                              '--game', self.game, '--output', self.output, '--json'],
                             cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertTrue(json.loads(run.stdout)['ok'])
        self.assertFalse(self.output.exists())

    def fake_tools(self):
        from tools.user_setup.recipe import PROGRAMS, SCRIPTS, TUTORIAL, MENU
        cooked = self.game / 'TdGame/CookedPC'
        for name in SCRIPTS + ['TdSharedContent', 'TdSpContent', 'IpDrv', 'Fp', 'TdMenuContent']:
            put(cooked / (name + '.u'), package())
        for name in TUTORIAL:
            put(cooked / 'Maps/SP00' / (name + '.me1'), package())
        for name in MENU:
            put(cooked / 'UI' / (name + '.upk'), package())
        for name in ('Audio/int/A_VO_SP_Static', 'EngineFonts', 'EngineResources', 'Audio/A_HUD'):
            put(cooked / (name + '.upk'), package())
        for i in range(21):
            put(cooked / f'Maps/Menu/TdMainMenu_Audio{i}.me1', package())
        tools = self.root / 'cook tools'
        put(tools / 'generated/collision_revision.h', b'#define AMR_COLLISION_REVISION "' + b'0' * 64 + b'"')
        for program in PROGRAMS:
            put(tools / program, (f'#!{sys.executable}\n' + FAKE).encode()).chmod(0o755)
        return tools

    def test_cook(self):
        tools = self.fake_tools()
        run = pipeline.Runner.__call__
        steps = []

        def synthetic(runner, name, *args, **kwargs):
            # Retail graph discovery and the retail completeness oracle require
            # authored maps. Simulate only those boundaries, run every converter.
            if name == 'me_sp01_graph':
                put(args[1] / 'plain/level.upk', package())
                return
            if name == 'me_chapter_table':
                put(args[-1], b'chapter\tSP02\tExample\tExample_p\t1\n')
                return
            if name == 'me_campaign_survey':
                self.assertEqual(args[-2:], ('--jobs', '1'))
                put(args[1] / 'chapters.tsv', b'chapter\tSP02\tExample\tExample_p\t1\nlive\t0\n')
                put(args[1] / 'Example_p/plain/Example_p.upk', package())
                put(args[1] / 'Example_p/texture-views/view')
                return
            if name == 'deploy/recipes/complete':
                self.assertIn('INT', args)
                return
            run(runner, name, *args, **kwargs)

        with patch.object(pipeline.Runner, '__call__', synthetic):
            result = pipeline.cook(self.game, self.output, tools, chapters='sp02',
                                   callback=lambda *args: steps.append(args))
        self.assertEqual(steps[-1][-1], 100)
        self.assertEqual(result['chapters'], ['sp00', 'sp01a', 'sp01b', 'sp02'])
        files = verify(self.src)
        self.assertEqual(len(files), result['files'])
        self.assertEqual((self.src / 'languages.txt').read_bytes(), b'INT\n')
        self.assertEqual((self.src / 'plain/Core.upk').read_bytes(), package())
        for name in ('audio/INT/audio.vap', 'sp01b/levels.vlp', 'sp01_z0/audio/INT/audio.vst',
                     'menus/me-boot.id', 'films/startupmovie.mp4', 'sp02/chapter.tsv', 'sp02/levels.vlp'):
            self.assertIn(name, files)
        with self.assertRaises(ValueError):
            pipeline.cook(self.game, self.output, tools)
        put(self.src / 'sp01b/levels.vlp', b'bad')
        with self.assertRaisesRegex(ValueError, 'SHA-256'):
            verify(self.src)

    def test_cancel(self):
        tools = self.fake_tools()
        event = threading.Event()
        path = tools / 'amr_body_cook'
        path.write_text(f'#!{sys.executable}\nimport time\ntime.sleep(15)\n', encoding='utf-8')
        timer = threading.Timer(.4, event.set)
        timer.start()
        self.addCleanup(timer.cancel)
        with self.assertRaises(InterruptedError):
            pipeline.cook(self.game, self.output, tools, cancel_event=event)
        timer.join()
        self.assertEqual(list(self.output.iterdir()), [])

    def test_ftp(self):
        self.stage()
        with socketserver.TCPServer(('127.0.0.1', 0), Handler) as server:
            server.files = {'ux0:/data/me/plain/a.upk.part': b'abc', 'ux0:/data/me/save/profile.sav': b'keep'}
            server.writes = []
            address = '%s:%d' % server.server_address
            thread = threading.Thread(target=server.serve_forever, args=(.03,))
            thread.start()
            try:
                self.assertEqual(transfer.ftp(self.output, address)['bytes'], 7)
                self.assertEqual(server.writes[-1], 'ux0:/data/me/' + RECEIPT)
                self.assertEqual(server.files['ux0:/data/me/plain/a.upk'], b'abcdef')
                server.writes.clear()
                self.assertEqual(transfer.ftp(self.output, address)['bytes'], 0)
                self.assertEqual(server.writes, [])
                server.files['ux0:/data/me/plain/a.upk'] = b'cut'
                self.assertEqual(transfer.ftp(self.output, address)['bytes'], 6)
                put(self.src / 'plain/a.upk', b'update')
                publish(self.src)
                self.assertEqual(transfer.ftp(self.output, address)['bytes'], 6)
                self.assertEqual(server.files['ux0:/data/me/plain/a.upk'], b'update')
                vpk = put(self.root / 'test.vpk', b'package')
                self.assertEqual(transfer.ftp(None, address, vpk)['bytes'], 7)
                self.assertEqual(server.files['ux0:/me_vita.vpk'], b'package')
                self.assertEqual(server.files['ux0:/data/me/save/profile.sav'], b'keep')
            finally:
                server.shutdown()
                thread.join(2)
                self.assertFalse(thread.is_alive())


class Handler(socketserver.StreamRequestHandler):
    """Minimal real FTP control and passive data sockets with an in-memory disk."""
    def handle(self):
        files = self.server.files
        reply = lambda line: self.wfile.write((line + '\r\n').encode())
        reply('220 ready')
        offset = 0
        for line in self.rfile:
            op, _, arg = line.decode().strip().partition(' ')
            if op == 'USER':
                reply('230 ok')
            elif op == 'SIZE':
                reply(f'213 {len(files[arg])}' if arg in files else '550 absent')
            elif op == 'PASV':
                listener = socket.create_server(('127.0.0.1', 0))
                listener.settimeout(4)
                hi, lo = divmod(listener.getsockname()[1], 256)
                reply(f'227 (127,0,0,1,{hi},{lo})')
            elif op == 'REST':
                offset = int(arg)
                reply('350 ok')
            elif op in ('STOR', 'RETR'):
                reply('150 data')
                with listener, listener.accept()[0] as stream:
                    if op == 'STOR':
                        with stream.makefile('rb') as data:
                            files[arg] = files.get(arg, b'')[:offset] + data.read()
                    else:
                        stream.sendall(files[arg])
                offset = 0
                reply('226 done')
            elif op == 'RNFR':
                old = arg
                reply('350 ok')
            elif op == 'RNTO':
                self.server.writes.append(arg)
                files[arg] = files.pop(old)
                reply('250 ok')
            elif op == 'DELE':
                del files[arg]
                reply('250 ok')
            elif op == 'MKD':
                reply('257 created')
            else:
                reply('200 ok')


FAKE = """
import os, sys
from pathlib import Path
prog = Path(sys.argv[0]).name
a = sys.argv[1:]
assert os.environ['JOBS'] == '1'
def put(path):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b'AMB1' + bytes(4) + b'0' * 64 if path.suffix == '.amb' else b'controlled')
if prog == 'amr_body_cook':
    for path in Path(a[1]).glob('*.upk'):
        put(path.with_suffix('.amb'))
elif prog == 'me_cook_collision' and a[0] != 'title':
    import hashlib
    put(Path(a[1]) / 'test.alc')
    row = '0' * 128
    key = hashlib.sha256(('ME-ALC-SAMPLES-1:' + '0' * 64 + row).encode()).hexdigest()
    Path(os.environ['ME_ALC_SEED_OUT']).write_bytes((row + key).encode())
elif prog == 'me_cook_scene':
    put(Path(a[2]) / 'SP00.vsc')
elif prog == 'me_cook_audio':
    code = 'INT' if '--menus' in a else a[a.index('--lang')+1]
    put(Path(a[1]) / code / 'audio.vap')
elif prog == 'me_cook_captions':
    put(Path(a[3]) / 'audio.vst')
elif prog == 'me_cook_characters' and a[0] == '--cast':
    put(Path(a[-1]) / 'cast.tsv')
elif prog == 'me_sp01_cook':
    if '--zone' in a:
        for i in (0,2):
            put(Path(a[1]) / f'sp01_z{i}' / f'zone{i}.levels')
    elif '--backdrop' in a:
        put(Path(a[1]) / 'tdmainmenu/E0/scene/TdMainMenu.vsc')
    else:
        chapter = a[a.index('--chapter')+1]
        if chapter == 'sp02':
            assert a[a.index('--set')+1] == 'E0,L0'
        put(Path(a[1]) / chapter / 'E0/zone.levels')
elif prog == 'me_stream_cook':
    if a[0] == '--chapters':
        a = a[2:]
    put(Path(a[2]) / 'levels.reach')
elif prog == 'me_stream_pack':
    if a[0] == '--chapters':
        a = a[2:]
    if not a[0].startswith('--'):
        put(a[2])
elif prog == 'ffprobe':
    print('{"streams":[{"codec_type":"video","duration":"2","r_frame_rate":"30/1"}]}')
elif prog == 'ffmpeg':
    put(a[-1])
"""

if __name__ == '__main__':
    unittest.main()
