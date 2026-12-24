"""Particles that meet the world: the module of the collision, its births and the sound of a shell."""
import math
import struct
from bench import Case, F, bits, real
from cases_moves import as_a
from pcfn import Stub

# Where the PC keeps a particle, and what the module adds behind it.
OLD, SPOT, RELATIVE, BASE, SPEED, SPIN, SIZE, FLAGS, MESH, PAYLOAD = 0, 0x10, 0xC, 0x20, 0x30, 0x3C, 0x50, 0x5C, 0xA0, 0x80
DAMPING, SPIN_DAMPING, LEFT, DELAY = PAYLOAD, PAYLOAD + 0xC, PAYLOAD + 0x18, PAYLOAD + 0x1C
SPRITE, PIECE = 0x1CBE0A8, 0x1CBE130  # what kind of emitter it is


def three(at, lo, hi, **k):
    return [F(f'data+{at + 4 * n}', 'f', lo, hi, **k) for n in range(3)]


def vector(m, at):
    return struct.unpack('<3I', m.uc.mem_read(at, 12))


def looked(m, this, args):
    hit, source, end, start, flags, extent = args
    given = m.log['values']
    for name, at in (('end', end), ('start', start)):
        m.log.update({f'ray.{name}+{4 * k}': v for k, v in enumerate(vector(m, at))})
    m.log['ray.asked'] = 1
    if flags != 0x20FF or source != m.objects['owner'] or any(vector(m, extent)):
        raise RuntimeError('another ray')
    if not given['hit']:
        return 1
    actor = m.objects['owner']
    m.uc.mem_write(hit + 4, struct.pack('<8I', actor, *[0] * 3, *[given[f'normal+{4 * k}'] for k in range(3)], given['time']))
    m.uc.mem_write(hit + 0x30, struct.pack('<I', m.objects['comp'] if given['thing'] else 0))
    return 0


def heard(m, this, args):
    m.log['event.sound'] = 1
    return 0


def pushed(m, this, args):
    m.log.update({f'push+{4 * k}': v for k, v in enumerate(args[:3])})
    return 0


def turned_back(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<16I', *[m.log['values'][f'back+{4 * k}'] for k in range(16)]))
    return args[0]


def frame(v, r):
    """The place of the component, its matrix and the way back; a wall that stands against the particle."""
    angle, tilt = r.uniform(-math.pi, math.pi), r.uniform(-1.5, 1.5)
    c, s, d, t = math.cos(angle), math.sin(angle), math.cos(tilt), math.sin(tilt)
    axes = [(c * d, s * d, t), (-s, c, 0.), (-c * t, -s * t, d)]
    size = [r.uniform(.3, 3) for _ in range(3)]
    origin = [r.uniform(-20000, 20000) for _ in range(3)]
    for i in range(3):
        for k in range(3):
            v[f'comp.LocalToWorld+{16 * i + 4 * k}'] = bits(axes[i][k] * size[i])
            v[f'back+{16 * k + 4 * i}'] = bits(axes[i][k] / size[i])
        v[f'comp.LocalToWorld+{16 * i + 12}'] = v[f'back+{16 * i + 12}'] = 0
        v[f'comp.LocalToWorld+{48 + 4 * i}'] = bits(origin[i])
        v[f'back+{48 + 4 * i}'] = bits(-sum(o * a for o, a in zip(origin, axes[i])) / size[i])
    v['comp.LocalToWorld+60'] = v['back+60'] = bits(1.)
    if r.random() < .9:
        for k in range(3):  # the last step of the particle
            v[f'data+{OLD + 4 * k}'] = bits(real(v[f'data+{SPOT + 4 * k}']) + r.choice([0., r.uniform(-12, 12)]))
    way = [r.gauss(0, 1) for _ in range(3)] if r.random() < .7 else r.choice([(0., 0., 1.), (0., 0., -1.), (1., 0., 0.), (0., 0., 0.)])
    long = math.sqrt(sum(x * x for x in way)) or 1.
    v.update({f'normal+{4 * k}': bits(x / long) for k, x in enumerate(way)})


HOW = ['CollisionCompletionOption', 'bApplyPhysics', 'bPawnsDoNotDecrementCount', 'bOnlyVerticalNormalsDecrementCount']
INPUTS = [F('dt', 'f', .004, .1, far=False), F('self.CollisionCompletionOption', 'y', choices=range(6)), *[F('self.' + n, 'b') for n in HOW[1:]], F('self.bDropDetail', 'b', choices=[0]),
          F('self.DirScalar', 'f', .5, 8, far=False), F('self.VerticalFudgeFactor', 'f', 0, .5, far=False), F('required+92', 'i', choices=[0, 1]),
          F('comp.Scale', 'f', .3, 3, far=False), *[F(f'comp.Scale3D+{4 * k}', 'f', .3, 3, far=False) for k in range(3)], F('comp.AbsoluteScale', 'b'),
          F('owner.DrawScale', 'f', .3, 3, far=False), *[F(f'owner.DrawScale3D+{4 * k}', 'f', .3, 3, far=False) for k in range(3)],
          *[F(f'comp.LocalToWorld+{4 * k}', 'f', -1, 1, far=False) for k in range(16)], *[F(f'back+{4 * k}', 'f', -1, 1, far=False) for k in range(16)],
          *three(OLD, -20000, 20000, far=False), F(f'data+{RELATIVE}', 'f', 0, 1), *three(SPOT, -20000, 20000, far=False), *three(BASE, -600, 600), *three(SPEED, -600, 600), F(f'data+{SPIN}', 'f', -20, 20),
          *three(SIZE, .1, 40, far=False), F(f'data+{FLAGS}', 'i', choices=[0, 0, 0, 0, 1, 2, 4, 8, 0x10, 0x10, 0x14]),
          *three(DAMPING, 0, 1), *three(SPIN_DAMPING, 0, 1), F(f'data+{LEFT}', 'i', choices=[0, 1, 2, 3, 3, 5]), F(f'data+{DELAY}', 'f', 0, 1), *three(MESH, -20, 20),
          F('hit', 'b'), *[F(f'normal+{4 * k}', 'f', -1, 1, far=False) for k in range(3)], F('time', 'f', 0, 1, far=False), F('pawn', 'b'), F('thing', 'b'), F('mass', 'f', .1, 10, far=False), F('emit+196', 'i', choices=[1])]
CHANGED = [*[(f'data+{at + 4 * k}', 'f') for at in (OLD, SPOT, BASE, SPEED, MESH) for k in range(3)], (f'data+{SPIN}', 'f'), (f'data+{FLAGS}', 'i'), (f'data+{LEFT}', 'i'), ('emit+196', 'i')]
RAY = [('ray.asked', 'i'), *[(f'ray.{n}+{4 * k}', 'f') for n in ('start', 'end') for k in range(3)], ('event.sound', 'i'), *[(f'push+{4 * k}', 'f') for k in range(3)]]


def meeting(name, kind, title):
    mesh = kind == PIECE
    return Case(name, 0xF6AFC0, 0xF6C2F0, 'src/core/particle_collision.cpp:51', {'self': 'ParticleModuleCollision', 'comp': 'ParticleSystemComponent', 'owner': 'Actor'}, [*INPUTS, F('emit+320', 'i', choices=[int(mesh)])], [*CHANGED, *RAY],
                title=title, args=['&emit', PAYLOAD, 'dt'], host='particle_meets', host_args=['dt'], shape=frame, same_estimate=True,
                blocks={'emit': 0x200, 'templ': 0x80, 'required': 0x80, 'data': 0x100, 'index': 4}, readable=['emit', 'templ', 'data', 'index'],
                refs={'emit+8': 'comp', 'emit+16': 'templ', 'emit+48': 'data', 'emit+52': 'index', 'templ+72': 'required', 'comp.Owner': 'owner'},
                words={'emit': kind, 'emit+192': 0x100, 'emit+324': MESH - 0x18, 'index': 0}, scratch={'index': 4},
                globals={0x2027FD8: 1, 0x1FFE9B0: 0x3000, 0x1F7036C: 0}, code=[(0x84CD70, 0x84CD9A), (0x545E00, 0x545E37), (0x1098290, 0x1098296), (0x1098570, 0x1098576)],
                stubs={'ParticleSystemComponent+0x258': Stub('the ray', 6, looked), 'ParticleModuleCollision+0x168': Stub('the sound', 1, heard), 0x408930: Stub('is it a pawn', 1, lambda m, this, args: m.log['values']['pawn']),
                       0x44A940: Stub('the way back', 1, turned_back), 0x1169EB0: Stub('the mass', 2, lambda m, this, args: real(m.log['values']['mass']), 'f'), 0xD459E0: Stub('AddImpulse', 9, pushed)},
                note='the ray, the inverse of the matrix, the mass and the class of what it hit come from the case. bDropDetail is off')


CASES = [meeting('particle_meets', SPRITE, 'UParticleModuleCollision::Update'), meeting('particle_piece_meets', PIECE, 'UParticleModuleCollision::Update, a piece of a mesh')]

# The sound of a shell or of a piece of glass: what it met and two parents, then the material that the module names.
CUES = ['LightShell', 'HeavyShell', 'ShotgunShell', 'SmallGlasShatter', 'MediumGlasShatter', 'LargeGlasShatter']
MATERIALS = ['met', 'above', 'top', 'named']


def played(m, this, args):
    cue, place = args[0], struct.unpack('<3I', m.uc.mem_read(args[4], 12))
    if this != m.objects['world'] or tuple(args[1:4]) != (1, 1, 0) or tuple(args[5:7]) != (0, 1):
        raise RuntimeError('another way to play it')
    m.log['cue'] = 1 + next(i for i in range(12) if m.objects[f'cue{i}'] == cue)
    m.log.update({f'place+{4 * k}': v for k, v in enumerate(place)})
    return 0


CASES.append(Case('particle_sound', 0x12CA640, 0x12CA74B, 'src/core/particle_collision.cpp:129',
    {'self': 'TdParticleModuleCollision', 'world': 'WorldInfo', 'actor': 'Actor', **{k: 'PhysicalMaterial' for k in MATERIALS}, **{f'kind{i}': 'TdPhysicalMaterialProperty' for i in range(3)}, 'other': 'PhysicalMaterialPropertyBase',
     'sounds': 'TdPhysicalMaterialImpactSounds', 'sounds2': 'TdPhysicalMaterialImpactSounds', **{f'cue{i}': 'SoundCue' for i in range(12)}},
    [F('self.bPlaySoundOnCollision', 'b', choices=[0, 1, 1, 1]), F('self.ParticleType', 'y', choices=[0, 1, 2, 3, 4, 5, 5, 6]), F('self.DefaultImpactMaterial', 'r:named', choices=[0, 1, 1]), F('acts', 'i', choices=[0, 1, 1, 1]), F('meets', 'i', choices=[0, 1, 1, 1]),
     F('met.Parent', 'r:above'), F('above.Parent', 'r:top'), F('top.Parent', 'r:named', choices=[0]), *[F(f'{k}.PhysicalMaterialProperty', f'r:{p}') for k, p in zip(MATERIALS, ('kind0', 'kind1', 'other', 'kind2'))],
     F('kind0.TdPhysicalMaterialImpactSounds', 'r:sounds'), F('kind1.TdPhysicalMaterialImpactSounds', 'r:sounds2'), F('kind2.TdPhysicalMaterialImpactSounds', 'r:sounds'),
     *[F(f'{s}.{c}', f'r:cue{6 * j + i}') for j, s in enumerate(('sounds', 'sounds2')) for i, c in enumerate(CUES)], *[F(f'hit+{8 + 4 * k}', 'f', -9000, 9000) for k in range(3)]],
    [('cue', 'i'), *[(f'place+{4 * k}', 'f') for k in range(3)]], title='UTdParticleModuleCollision, the sound', args=['&hit'], host='particle_sound', blocks={'hit': 0x40}, readable=['hit'],
    setup=lambda m: m.uc.mem_write(m.spans_by_label['hit'] + 4, struct.pack('<I', m.objects['actor'] if m.log['values']['acts'] else 0)) or m.uc.mem_write(m.spans_by_label['hit'] + 0x28, struct.pack('<2I', 0, m.objects['met'] if m.log['values']['meets'] else 0)),
    code=[(0x12CB6D0, 0x12CB710), (0x12CA750, 0x12CA791)], globals={0x1FFBCA4: 0x3000}, tables={0x12CA794: struct.pack('<6I', 0x12CA768, 0x12CA76E, 0x12CA774, 0x12CA77A, 0x12CA780, 0x12CA786)},
    stubs={0x11F9620: Stub('is it a material of the game', 0, as_a('kind0', 'kind1', 'kind2')), 0xB822C0: Stub('the WorldInfo', 0, lambda m, this, args: m.objects['world']), 0xEF81A0: Stub('PlaySound', 7, played)},
    note='a hit that gives a mesh and no physical material (0x140 of its material) is left to its own cases'))


# Where a particle is born in a cylinder, and its speed.
def as_given(name):
    """A distribution that gives the three numbers of the case."""
    def give(m, this, args):
        m.uc.mem_write(args[0], struct.pack('<3I', *[m.log['values'][f'{name}+{4 * k}'] for k in range(3)]))
        return args[0]
    return give


def number(m, this, args):
    fields = m.layout.fields('ParticleModuleLocationPrimitiveCylinder')
    return real(m.log['values'][next(k for k in ('VelocityScale', 'StartRadius', 'StartHeight') if m.objects['self'] + fields[k][0] == this)])


def directed(m, this, args):
    m.uc.mem_write(args[1], struct.pack('<3I', *[m.log['values'][f'unit+{4 * k}'] for k in range(3)]))
    return 0


def in_place(v, r):
    unit = [r.choice([0., 1., -1., r.uniform(-1, 1)]) for _ in range(3)]
    v.update({f'unit+{4 * k}': bits(x) for k, x in enumerate(unit)})
    space = dict(v)
    frame(space, r)
    v.update({k: space[k] for k in space if k.startswith('comp.LocalToWorld')})


CASES.append(Case('particle_cylinder', 0xD72370, 0xD72C41, 'src/core/particle_cylinder.h:18', {'self': 'ParticleModuleLocationPrimitiveCylinder', 'comp': 'ParticleSystemComponent'},
    [F('self.HeightAxis', 'y', 0, 2), *[F(f'self.{k}', 'b') for k in ('SurfaceOnly', 'Velocity', 'RadialVelocity')], F('VelocityScale', 'f', -5, 5), F('StartRadius', 'f', 0, 200), F('StartHeight', 'f', 0, 200),
     *[F(f'centre+{4 * k}', 'f', -100, 100) for k in range(3)], *[F(f'unit+{4 * k}', 'f', -1, 1, far=False) for k in range(3)], F('required+92', 'i', choices=[0, 1]),
     *[F(f'comp.LocalToWorld+{4 * k}', 'f', -1, 1, far=False) for k in range(16)], *three(SPOT, -20000, 20000), *three(BASE, -600, 600), *three(SPEED, -600, 600)],
    [(f'data+{at + 4 * k}', 'f') for at in (SPOT, BASE, SPEED) for k in range(3)], title='UParticleModuleLocationPrimitiveCylinder::Spawn', args=['&emit', PAYLOAD, 0], host='particle_cylinder', shape=in_place, same_estimate=True,
    blocks={'emit': 0x200, 'templ': 0x80, 'required': 0x80, 'data': 0x100, 'index': 4}, readable=['emit', 'templ', 'data', 'index'],
    refs={'emit+8': 'comp', 'emit+16': 'templ', 'emit+48': 'data', 'emit+52': 'index', 'templ+72': 'required'}, words={'emit+192': 0x100, 'emit+196': 0, 'emit+212': 0, 'index': 0},
    globals={0x2027FD8: 1}, code=[(0x4250E0, 0x42519E), (0x52D720, 0x52D7D2)],
    stubs={0x116A380: Stub('StartLocation', 4, as_given('centre')), 0x1169EB0: Stub('a number', 2, number, 'f'), 'ParticleModuleLocationPrimitiveCylinder+0x168': Stub('DetermineUnitDirection', 2, directed)},
    note='the direction and the numbers of the distributions come from the case'))
