"""Compares the pictures, the styles and the markup of the interface with the PC game, bit for bit, on random cases.

    python image.py [--rows N] [--seed S]

UI_IMAGE_HOST is the command of our side, ui_image_host. The calls to the canvas (0xC3D0F0) are what is compared.
"""
import argparse, os, pathlib, random, re, subprocess, sys
from pc import Pc, f32

NAMES = {'I': 'picture 0xC250C0, 0xC1FA70, 0xC24A90, 0xC24510', 'F': 'fade 0xC8F4B0',
         'T': 'own settings of a text 0xC8D870', 'P': 'own settings of a picture 0xC8D5C0',
         'K': 'markup of a text 0xCAAF90, 0xC87350'}
LOCAL = pathlib.Path('E:/PSVita/Mirrors-Edge/MirrorsEdge-Data/game/TdGame/Localization')
# UICombinedStyleData and the two UIStyleOverride: offset, kind of value. f float, i 32 bits, b byte.
STYLE = [(0, 'ffffffffffff'), (0x30, 'i'), (0x38, 'ffff'), (0x48, 'ibbbb'), (0x5C, 'bb'), (0x6C, 'bb'), (0x70, 'fb'), (0x78, 'ffff')]
OWN = [(0, 'fffffffi')]
TEXT = OWN + [(0x20, 'iibbbbfb'), (0x34, 'ffff'), (0x44, 'i')]
PICTURE = OWN + [(0x20, 'ffff'), (0x3C, 'bb'), (0x4C, 'bb'), (0x50, 'i')]
STEP = {'f': 4, 'i': 4, 'b': 1}


def token(s):
    return 'x' + ''.join('%04x' % ord(c) for c in s)


def bits(v):
    return '%08x' % f32(v)


class Bench:
    def __init__(self):
        pc = self.pc = Pc()
        self.log = []
        table = pc.alloc(0x200)
        self.size = pc.alloc(16)
        for slot, k in ((0x114, 0), (0x118, 4)):  # width and height of a surface
            at = pc.alloc(16)
            pc.uc.mem_write(at, b'\xd9\x05' + (self.size + k).to_bytes(4, 'little') + b'\xc3')
            pc.write(table + slot, '<I', at)
        self.texture = pc.alloc(0x200)
        pc.write(self.texture, '<I', table)
        pc.write(self.texture + 0xB4, '<I', 1)
        pc.answer(0x4DF440, 1, lambda a: a[0], 0)  # the cast to a texture
        pc.answer(0x4DF150, 1, lambda a: 0, 0)     # the cast to a material
        pc.answer(0xC3D0F0, 12, self.on_tile, 0)
        # _copysign of the C library, called by its slot
        code = pc.alloc(64)
        pc.uc.mem_write(code, bytes.fromhex('dd442404d9e1f644241380 7402d9e0c3'))
        pc.write(0x1A8B60C, '<I', code)
        self.world = pc.alloc(0xD00)
        pc.answer(0xB822C0, 0, lambda a: self.world, 0)
        pc.answer(0xB371B0, 1, lambda a: 1, 4)
        pc.answer(0xC8CEE0, 1, self.on_done, 4)
        pc.mark()

    def on_tile(self, a):
        self.log += ['%08x' % v for v in a[1:9]]
        return 0

    def on_done(self, a):
        self.done = 1
        return 0

    def put(self, at, layout, values):
        values = iter(values)
        for offset, kinds in layout:
            for k in kinds:
                self.pc.write(at + offset, {'f': '<f', 'i': '<I', 'b': '<B'}[k], next(values))
                offset += STEP[k]

    def get(self, at, layout):
        for offset, kinds in layout:
            for k in kinds:
                v = self.pc.read(at + offset, '<B' if k == 'b' else '<I')
                yield '%08x' % v if k == 'f' else str(v)
                offset += STEP[k]

    def run(self, c):
        pc = self.pc
        pc.reset()
        if c[0] == 'K':
            _, plain, text = c
            string, list_ = pc.new('<3I', *pc.string(text)), pc.alloc(32)
            out = [str(pc.call(0xC87350, 0, string, plain))]
            pc.call(0xCAAF90, list_, string, plain)
            words = lambda at: token(pc.text(pc.read(at, '<I'))) if pc.read(at, '<I') else 'x'
            data, n = pc.read(list_ + 4, '<II')
            for i in range(n):
                chunk = pc.read(data + 4 * i, '<I')
                out.append(words(chunk + 4))
                if pc.read(chunk, '<I') == 0x1C4EBCC:
                    out += [words(chunk + 0x10), words(chunk + 0x1C), str(pc.call(0xCA9560, chunk, pc.alloc(12), pc.alloc(12)))]
            return ' '.join(out)
        if c[0] in 'TP':
            at, style = pc.alloc(0x200), pc.alloc(0x90)
            self.put(style, STYLE, c[1])
            self.put(at + (0xF4 if c[0] == 'T' else 0x80), TEXT if c[0] == 'T' else PICTURE, c[2])
            pc.call(0xC8D870 if c[0] == 'T' else 0xC8D5C0, at, style)
            return ' '.join(self.get(style, STYLE))
        self.log, self.done = [], 0
        if c[0] == 'F':
            _, kind, (alpha, target, left, last, rate), clock, dilation = c
            at, out = pc.alloc(0x100), pc.alloc(16)
            pc.write(at + 0x48, '<B3x5f', kind, alpha, target, left, last, rate)
            pc.write(self.world + 0xC34, '<f', clock)
            pc.write(self.world + 0xC2C, '<f', dilation)
            on = pc.call(0xC8F4B0, at, out)
            return ' '.join(['%d %d %d' % (on, pc.read(at + 0x48, '<B'), self.done),
                             '%08x' % pc.read(out, '<I'), '%08x' % pc.read(at + 0x4C, '<I'), '%08x' % pc.read(at + 0x54, '<I'), '%08x' % pc.read(at + 0x58, '<I')])
        _, adjust, align, whole, own, size, padding, style, box, extent, coordinates = c
        pc.write(self.size, '<ff', *size)
        at, params = pc.alloc(0x200), pc.alloc(0x58)
        pc.write(at + 0xC4, '<II', 1, self.texture if own else 0)
        pc.write(at + 0x70, '<I4f', self.texture, *style)
        pc.write(at + 0x64, '<ff', *padding)
        for i in range(2):
            pc.write(at + 0x98 + 16 * i, '<BB', adjust[i], align[i])
        pc.write(params, '<4f', *box)
        pc.write(params + 0x20, '<ff', *extent)
        pc.write(params + 0x28, '<4f', *coordinates)
        pc.write(params + 0x44, '<I', whole)
        pc.call(0xC250C0, at, 0, params)
        return ' '.join(self.log)


def cases(rows, seed):
    r = random.Random(seed)
    span = lambda a, b: r.choice([r.uniform(a, b), float(r.randint(int(a), int(b))), r.randint(int(a), int(b)) + .5])
    zero = [0., 0., 0., 0.]
    part = lambda s: r.choice([zero, zero, [span(-2, 64), span(-2, 64), span(1, s[0]), span(1, s[1])], [0., 0., -s[0], s[1]], [span(-1, 2), 0., 0., span(-64, 64)]])
    fill = lambda layout: [r.uniform(-2, 90) if k == 'f' else r.randint(0, 4) if k == 'b' else r.choice([0, r.randint(1, 1 << 20)]) for _, kinds in layout for k in kinds]
    lines = [t for f in ('INT', 'FRA', 'JPN') for p in sorted((LOCAL / f).glob('*')) for t in re.findall(r'="?([^"\r\n]*<[^"\r\n]*)', p.read_text('utf-16', 'replace') if p.read_bytes()[:2] == b'\xff\xfe' else p.read_text('latin-1'))]
    for i in range(rows):
        if i % 5 == 2:
            text = r.choice(lines)[:400] if lines and i % 2 else ''.join(r.choice('<<<>>>::\\ab/;\x02\x03\x02\x03') for _ in range(r.randint(1, 24)))
            yield 'K', r.choice([0, 0, 1]), text
            continue
        if i % 5 == 3:
            kind = r.choice('TP')
            own = fill(TEXT if kind == 'T' else PICTURE)
            own[7] = r.randint(0, 7)
            own[-1] = r.randint(0, 255 if kind == 'T' else 3)
            yield kind, fill(STYLE), own
            continue
        if i % 5 == 4:
            kind = r.choice([0, 1, 1, 1, 2, 2, 2])
            left = r.choice([0., r.uniform(0, 1), r.uniform(0, .05)]) if kind < 2 else r.uniform(0, 60)
            last = r.uniform(0, 3000)
            yield 'F', kind, (r.uniform(-.2, 1.3), r.uniform(-.2, 1.3), left, last, r.uniform(0, 6)), last + r.uniform(0, .07), r.choice([1., 1., .3])
            continue
        size = [float(r.choice([1, 8, 16, 32, 64, 128, 256, 512, 1024])) for _ in 'ab']
        yield ('I', [r.choice([0, 1, 2, 3, 4, 4]) for _ in 'ab'], [r.randint(0, 3) for _ in 'ab'], r.randint(0, 1), r.randint(0, 1), size,
               r.choice([[0., 0.], [span(-20, 9), span(-20, 9)]]), part(size), [span(-50, 900), span(-50, 500), span(1, 960), span(1, 544)],
               r.choice([[0., 0.], [span(1, 500), 0.], [span(1, 500), span(1, 500)]]), part(size))


def line(c):
    if c[0] == 'K':
        return f'K {c[1]} {token(c[2])}'
    if c[0] in 'TP':
        layouts = STYLE, TEXT if c[0] == 'T' else PICTURE
        return ' '.join([c[0]] + [bits(v) if k == 'f' else str(v) for layout, values in zip(layouts, c[1:]) for k, v in zip(''.join(x for _, x in layout), values)])
    if c[0] == 'F':
        return ' '.join(['F', str(c[1]), *map(bits, c[2]), bits(c[3]), bits(c[4])])
    _, adjust, align, whole, own, size, padding, style, box, extent, coordinates = c
    return ' '.join(['I', *map(str, [*adjust, *align, whole, own]), *map(bits, [*size, *padding, *style, *box, *extent, *coordinates])])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rows', type=int, default=3000)
    ap.add_argument('--seed', type=int, default=20261224)
    a = ap.parse_args()
    bench, rows = Bench(), list(cases(a.rows, a.seed))
    got = subprocess.run(os.environ['UI_IMAGE_HOST'].split(), input='\n'.join(map(line, rows)).encode() + b'\n', capture_output=True, check=True)
    ours = [v.strip() for v in got.stdout.decode().splitlines()]
    assert len(ours) == len(rows)
    bad = 0
    for kind, name in NAMES.items():
        n = same = 0
        first = None
        for c, o in zip(rows, ours):
            if c[0] != kind:
                continue
            n += 1
            try:
                p = bench.run(c)
            except RuntimeError as e:
                p = f'the PC function stopped: {e}'
            if p and p == o:
                same += 1
            else:
                first = first or (c, p, o)
        bad += n - same
        print(f'{name}: {n} cases, {same} the same bit for bit, {n - same} not')
        if first:
            print(f'  {first[0]}\n  PC   {first[1]}\n  ours {first[2]}')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
