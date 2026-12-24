"""Compares the layout of texts with the PC game, bit for bit, on the fonts and the texts of the player's files.

    python bench.py PACKAGES [--rows N] [--seed S] [--only MWCTD]

PACKAGES holds UI_Fonts_Final.upk, UI_Fonts_PS3.upk and EngineFonts.upk without compression (tools/me_unpack.py).
UI_TEXT_HOST is the command of our side, ui_text_host.
"""
import argparse, os, pathlib, random, re, struct, subprocess, sys
import fonts as reader
from pc import Pc, f32, real, STRING, WRAPPED_NODE, TEXT_NODE

LOCAL = pathlib.Path('E:/PSVita/Mirrors-Edge/MirrorsEdge-Data/game/TdGame/Localization')
WIDTHS = [960, 1280, 640, 1920, 1024, 480, 1366]
NAMES = {'M': 'measure 0xCAC1F0', 'W': 'wrap 0xCAC9F0', 'C': 'clip 0xCAC530', 'T': 'format 0xCAD8A0, render 0xCAFEA0', 'D': 'draw 0xC3D510'}


def text_height(width):
    return real(f32(width * real(0x3F0FFFFF)))  # the constant of the game, 0x01C1B728


def token(s):
    return 'x' + ''.join('%04x' % ord(c) for c in s)


def h(*v):
    return ' '.join('%08x' % f32(x) for x in v)


class Bench:
    def __init__(self, packages, language=None):
        pc = self.pc = Pc()
        self.fonts = reader.read(packages, language)
        self.at = [pc.font(v) for v in self.fonts]
        for v, at in zip(self.fonts, self.at):
            slots = pc.read(at + 0x48, '<I')
            for i, t in enumerate(v['Textures']):
                if t:
                    texture = pc.alloc(0x100)
                    pc.write(texture + 0xB4, '<I', 1)
                    pc.write(texture + 0xC4, '<ii', *(t if isinstance(t, tuple) else (256, 256)))
                    pc.write(slots + 4 * i, '<I', texture)
        # The viewport, as the measure of a text asks for it.
        self.width = 960
        view = pc.alloc(64)
        pc.write(view + 8, '<I', pc.thunk(0, lambda a: self.width, 0))
        pc.write(view + 12, '<I', pc.thunk(0, lambda a: self.width * 9 // 16, 0))
        client = pc.alloc(0x100)
        pc.write(client + 0x44, '<I', pc.new('<I', view))
        engine = pc.alloc(0x300)
        pc.write(engine + 0x2C8, '<I', client)
        pc.write(0x1FF8B20, '<I', engine)
        self.owner = pc.alloc(0x200)
        pc.write(self.owner + 8, '<I', 0x200)
        self.canvas = pc.alloc(0x100)
        pc.write(self.canvas, '<f', 1.)
        self.whole_draw = bytes(pc.uc.mem_read(0xC3D510, 5))
        pc.answer(0xC3D510, 11, self.on_draw, 0)
        self.logged_draw = bytes(pc.uc.mem_read(0xC3D510, 5))
        pc.answer(0xC3C580, 3, lambda a: 1, 12)
        pc.answer(0x1046A40, 4, self.on_vertex, 16)
        pc.answer(0x1046BF0, 5, lambda a: 0, 20)
        # The text of one character, made with the formatting of the C library.
        pc.answer(0x5D0AB0, 3, self.one, 0)
        self.log = []
        pc.mark()

    def one(self, a):
        self.pc.write(a[0], '<3I', *self.pc.string(chr(a[2] & 0xFFFF)))
        return a[0]

    def on_draw(self, a):
        self.log.append((a[1], a[2], self.pc.text(a[3])))
        return 0

    def on_vertex(self, a):
        self.log.append(self.pc.read(a[0], '<II'))
        return len(self.log)

    def params(self, x, y, w, tall, sx, sy, font, height, gx=0., gy=0., align=(0, 0), whole=0):
        at = self.pc.alloc(0x58)
        self.pc.write(at, '<6fI2B', x, y, w, tall, sx, sy, font, *align)
        self.pc.write(at + 0x38, '<3fI', gx, gy, height, whole)
        return at

    def run(self, c):
        """The answer of the PC for one case, in the words of ours."""
        pc, kind, a = self.pc, c[0], c[1:]
        pc.reset()
        if kind in 'MWCD':
            font, width, sx, sy, gx, gy = a[:6]
            self.width = width
            height = text_height(width)
        if kind == 'M':
            p = self.params(0., 0., 0., 0., sx, sy, self.at[font], height, gx, gy)
            pc.call(0xCAC1F0, 0, p, pc.wide(a[6]), 0, 1)
            return '%08x %08x' % pc.read(p + 8, '<II')
        if kind == 'W':
            left, right, x, text = a[6:]
            p = self.params(left, 0., right, 0., sx, sy, self.at[font], height, gx, gy)
            lines = pc.alloc(12)
            pc.call(0xCAC9F0, 0, p, x, pc.wide(text), lines, 0x1C4E8B4, 0x7FFFFFFF)
            data, n, _ = pc.read(lines, '<3I')
            out = [str(n)]
            for i in range(n):
                s, k, _, w, tall = pc.read(data + 20 * i, '<5I')
                out.append('%08x %08x %s' % (w, tall, token(pc.text(s) if k else '')))
            return ' '.join(out)
        if kind == 'C':
            left, right, end, text = a[6:]
            p = self.params(left, 0., right, 0., sx, sy, self.at[font], height, gx, gy)
            s = pc.alloc(12)
            pc.call(0xCAC530, 0, p, pc.wide(text), s, 2 if end else 0, 1, 0)
            return '%08x %08x %s' % (*pc.read(p + 8, '<II'), token(pc.text(pc.read(s, '<I')) if pc.read(s + 4, '<I') else ''))
        if kind == 'D':
            x, y, whole, text = a[6:]
            pc.uc.mem_write(0xC3D510, self.whole_draw)
            pc.uc.ctl_remove_cache(0xC3D510, 0xC3D520)
            self.log = []
            pc.call(0xC3D510, 0, self.canvas, x, y, pc.wide(text), self.at[font], pc.new('<4f', 1, 1, 1, 1), sx, sy, gx,
                    pc.new('<f', height), int(whole))
            pc.uc.mem_write(0xC3D510, self.logged_draw)
            pc.uc.ctl_remove_cache(0xC3D510, 0xC3D520)
            corners = [(self.log[i], self.log[i + 3]) for i in range(0, len(self.log), 4)]
            return ' '.join([str(len(corners))] + ['%08x %08x %08x %08x' % (*p, *q) for p, q in corners])
        width, main, clip, clip_align, align, scale, least, x, y, w, tall, sx, sy, nodes = a
        self.width = width
        height = text_height(width)
        s = pc.alloc(0xDC)
        pc.write(s, '<I', STRING)
        pc.write(s + 0x28, '<I', self.owner)
        made = []
        for font, gx, gy, ax, ay, end, text in nodes:
            n = pc.alloc(0xC4)
            pc.call(0xCAA1A0, n, pc.wide(text))
            pc.write(n + 0x2C, '<3I', *pc.string(text))
            pc.write(n + 0x68, '<I', self.at[font])
            pc.write(n + 0x84, '<2B', ax, ay)
            pc.write(n + 0x87, '<B', end)
            pc.write(n + 0xB8, '<2f', gx, gy)
            made.append(n)
        pc.write(s + 0x3C, '<3I', pc.new('<%dI' % len(made), *made), len(made), len(made))
        pc.write(s + 0x78, '<I', self.at[main])
        pc.write(s + 0x94, '<4B', align, 0, clip, clip_align)
        pc.write(s + 0xB8, '<fB', least, scale)
        pc.write(s + 0xD0, '<I', 1)
        p = self.params(x, y, w, tall, sx, sy, 0, height)
        pc.call(0xCAD8A0, s, p, 0)
        data, n = pc.read(s + 0x3C, '<II')
        out = ['%08x %08x' % pc.read(s + 0xD4, '<II'), str(n)]
        for i in range(n):
            at = pc.read(data + 4 * i, '<I')
            ew, eh, zx, zy, flags = pc.read(at + 0x18, '<5I')
            text = pc.text(pc.read(at + 0x2C, '<I')) if pc.read(at + 0x30, '<I') else ''
            shown = real(ew) != 0 or real(eh) != 0
            out.append('%08x %08x %d %s' % (ew, eh, flags & 1, '%08x %08x %s' % (zx, zy, token(text)) if shown else '-'))
        self.log = []
        pc.call(0xCAFEA0, s, self.canvas, self.params(x, y, w, tall, sx, sy, 0, height, align=(align, 0)))
        out.append(str(len(self.log)))
        out += ['%08x %08x %s' % (a, b, token(t)) for a, b, t in self.log]
        return ' '.join(out)

    def line(self, c):
        """The same case for ours."""
        kind, a = c[0], c[1:]
        if kind != 'T':
            out = [kind, str(a[0]), h(text_height(a[1]), *a[2:6])]
            for v in a[6:]:
                out.append(token(v) if isinstance(v, str) else h(v) if isinstance(v, float) else str(int(v)))
            return ' '.join(out)
        width, main, clip, clip_align, align, scale, least, x, y, w, tall, sx, sy, nodes = a
        out = [kind, f'{main} {clip} {clip_align} {align} {scale}', h(least, 1024., 768., x, y, w, tall, sx, sy, text_height(width)), str(len(nodes))]
        for font, gx, gy, ax, ay, end, text in nodes:
            out.append(f'{font} {h(gx, gy)} {ax} {ay} {end} {token(text)}')
        return ' '.join(out)


def texts(language=None):
    out = []
    for lang in [language] if language else ('INT', 'FRA', 'DEU', 'ESN', 'ITA', 'POR'):
        for f in sorted((LOCAL / lang).glob('TdGameUI.*')):
            raw = f.read_bytes()
            s = raw.decode('utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'cp1252', 'replace')
            out += [m.strip().strip('"').replace('\\n', '\n') for m in re.findall(r'^[^;\[=]+=(.*)$', s, re.M)]
    return sorted({x for x in out if 0 < len(x) < 700 and '\r' not in x})


def cases(count, seed, only, fonts, language=None):
    r = random.Random(seed)
    pool = texts(language)
    marks = " \t\n'-.,!?:é1Aa  \n\u20ac\u0178ß€ "

    def text(most=400):
        s = r.choice(pool)[:most]
        k = r.random()
        if k < .1: s = ''.join(r.choice(marks + 'abcdefW') for _ in range(r.randint(0, 40)))
        elif k < .3:
            for _ in range(r.randint(1, 4)):
                i = r.randint(0, len(s)); s = s[:i] + r.choice(marks) + s[i:]
        elif k < .35: s = r.choice(['', ' ', '\n', '\n\n', '\t', "'", 'W' * 60, ' a', 'a ', 'a\n', '\na'])
        return s.replace('\0', '')

    def scale(): return r.choice([1., 1., 1., .5, .75, 1.25, r.uniform(.2, 2)])
    def gap(): return r.choice([0., 0., 0., 1., -1., r.uniform(-3, 3)])
    def place(m): return r.choice([0., float(r.randint(0, m)), r.uniform(0, m)])
    def f(x): return real(f32(x))

    out = []
    for i in range(count):
        kind = only[i % len(only)]
        width, font = r.choice(WIDTHS), r.randrange(len(fonts))
        head = (kind, font, width, f(scale()), f(scale()), f(gap()), f(gap()))
        if kind == 'M': c = head + (text(),)
        elif kind == 'W':
            left = f(place(width // 2)); right = f(left + r.choice([0., place(600), 5.]))
            c = head + (left, right, r.choice([left, left, f(left + place(300))]), text())
        elif kind == 'C':
            left = f(place(width // 2))
            c = head + (left, f(left + place(700)), r.random() < .5, text(150))
        elif kind == 'D': c = head + (f(place(width)), f(place(500)), r.random() < .5, text(60))
        else:
            many = r.choice([1, 1, 1, 2, 3, 5])
            nodes = [(r.randrange(len(fonts)) if many > 1 else font, f(gap()), f(gap()), r.randint(0, 2), r.randint(0, 2), r.randint(0, 2), text(400 // many)) for _ in range(many)]
            c = (kind, width, font, r.choice([3, 3, 0, 1, 2]), r.randint(0, 2), r.randint(0, 3), r.choice([0, 0, 1, 2, 3]),
                 f(r.choice([0., .4, .6, 1.])), f(place(width // 2)), f(place(400)), f(place(900)), f(place(500)), head[3], head[4], nodes)
        out.append(c)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('packages')
    ap.add_argument('--rows', type=int, default=6000)
    ap.add_argument('--seed', type=int, default=20261224)
    ap.add_argument('--only', default='MWCTD')
    ap.add_argument('--language', help='CHS CHT CZE HUN JPN KOR POL RUS: these have fonts of their own')
    a = ap.parse_args()
    bench = Bench(pathlib.Path(a.packages), a.language)
    rows = cases(a.rows, a.seed, a.only, bench.fonts, a.language)
    data = '\n'.join([reader.dump(v) for v in bench.fonts] + [bench.line(c) for c in rows]) + '\n'
    got = subprocess.run(os.environ['UI_TEXT_HOST'].split(), input=data.encode(), capture_output=True)
    if got.returncode:
        sys.exit('our side: ' + got.stderr.decode(errors='replace')[-400:])
    ours = got.stdout.decode().splitlines()
    if len(ours) != len(rows):
        sys.exit(f'{len(ours)} answers for {len(rows)} cases')
    bad = 0
    for kind in a.only:
        n = wrong = failed = stopped = 0
        first = None
        for c, o in zip(rows, ours):
            if c[0] != kind:
                continue
            n += 1
            try:
                p = bench.run(c)
            except RuntimeError as e:
                if 'the text does not fit' in str(e):
                    stopped += 1  # the game itself ends here, in its C library
                    continue
                failed += 1
                first = first or (c, f'the PC function stopped: {e}', o)
                continue
            if p != o:
                wrong += 1
                if first is None or len(str(c)) < len(str(first[0])):
                    first = c, p, o
        bad += wrong + failed
        print(f'{NAMES[kind]}: {n} texts, {n - wrong - failed - stopped} the same bit for bit, {wrong} differ, {failed} could not run, {stopped} stop the PC game itself', flush=True)
        if first:
            print(f'  {first[0]}\n  PC   {first[1][:700]}\n  ours {first[2][:700]}')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
