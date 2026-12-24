"""Reads the fonts of the interface in the player's packages, apart from our engine. Uses the table reader of UE3-RE."""
import struct, sys
sys.path.insert(0, 'E:/PSVita/UE3-RE')
from ue3re.scripts import Package

FILES = ('UI_Fonts_Final', 'UI_Fonts_PS3', 'EngineFonts')


def tags(p, o):
    """The properties of an object as raw bytes, and where they end."""
    out, d = {}, p.d
    while (n := p.fname(*struct.unpack_from('<ii', d, o))) != 'None':
        kind = p.fname(*struct.unpack_from('<ii', d, o + 8))
        size = struct.unpack_from('<i', d, o + 16)[0]
        o += 24 + (8 if kind == 'StructProperty' else 0) + (4 if kind == 'BoolProperty' else 0)
        out[n] = d[o:o + size] if kind != 'BoolProperty' else d[o - 4:o]
        o += size
    return out, o + 8


def number(b, default=0):
    return struct.unpack('<i', b)[0] if b else default


def read(folder):
    fonts = []
    for file in FILES:
        p = Package(folder / f'{file}.upk')
        for i in range(len(p.exports)):
            if p.kind(i) not in ('Font', 'MultiFont'):
                continue
            t, end = tags(p, p.exports[i][5] + 4)
            v = {'Name': f'{file}.{p.path(i + 1)}', 'Kerning': number(t.get('Kerning')), 'IsRemapped': number(t.get('IsRemapped'))}
            rows = struct.iter_unpack('<4iBi', t['Characters'][4:])
            v['Characters'] = [dict(zip(('StartU', 'StartV', 'USize', 'VSize', 'TextureIndex', 'VerticalOffset'), x)) for x in rows]
            v['Textures'] = []
            for (r,) in struct.iter_unpack('<i', t['Textures'][4:]):
                x = tags(p, p.exports[r - 1][5] + 4)[0] if r > 0 else {}
                v['Textures'].append((number(x.get('SizeX')), number(x.get('SizeY'))) if x else r)
            if 'ResolutionTestTable' in t:
                v['ResolutionTestTable'] = [x for x, in struct.iter_unpack('<f', t['ResolutionTestTable'][4:])]
            n = struct.unpack_from('<i', p.d, end)[0]
            pairs = struct.unpack_from('<%dH' % (2 * n), p.d, end + 4)
            v['CharRemap'] = dict(zip(pairs[::2], pairs[1::2]))
            fonts.append(v)
    return fonts


def dump(v):
    """One font on one line, for our side."""
    table = v.get('ResolutionTestTable', [])
    out = ['F', len(table), *('%08x' % struct.unpack('<I', struct.pack('<f', x))[0] for x in table), v['Kerning'], v['IsRemapped'],
           len(v['Textures']), *(int(bool(t)) for t in v['Textures']), len(v['CharRemap'])]
    for a, b in v['CharRemap'].items():
        out += [a, b]
    out.append(len(v['Characters']))
    for c in v['Characters']:
        out += [c['StartU'], c['StartV'], c['USize'], c['VSize'], c['VerticalOffset'], c['TextureIndex']]
    return ' '.join(map(str, out))
