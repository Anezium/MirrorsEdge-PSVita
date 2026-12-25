"""Two bodies that touch: how hard, and who hears of it. Addresses and field names only."""
import math
import struct
from bench import Case, F, bits, real
from cases_anim import inverse
from pcfn import Stub

CASES = []
GET_BODY = 'StaticMeshComponent+0x1bc'
KEPT, NORMAL, POINT = 0x50, 0x0C, (0x1C, 0x28)  # of a body, and of a contact
IMPACT, SLIDE = 0x193, 0x194  # the names ImpactVel and SlideVel
PARTS = ['sparks', 'sound', 'sound2', 'trail', 'hiss']


def vec(key, lo, hi, first=0, **k):
    return [F(f'{key}+{first + 4 * n}', 'f', lo, hi, **k) for n in range(3)]


def body_of(m, this, args):
    n = int(this == m.objects['mesh1'])
    return m.spans_by_label[f'body{n}'] if m.log['values'][f'has{n}'] else 0


def contact(v, r):
    """A normal of length one. One body often kept no speed: the world, or a prop that has just been woken."""
    way = [r.gauss(0, 1) for _ in range(3)] if r.random() < .7 else r.choice(([0., 0., 1.], [1., 0., 0.], [0., -1., 0.]))
    size = math.sqrt(sum(x * x for x in way))
    for k in range(3):
        v[f'touch+{NORMAL + 4 * k}'] = bits(way[k] / size)
    for n in range(2):
        if r.random() < .4:
            for k in range(3):
                v[f'body{n}+{KEPT + 4 * k}'] = bits(r.choice((0., 0., -0.)) if r.random() < .9 else r.uniform(-50, 50))
        if r.random() < .3:
            for k in range(3):
                v[f'touch+{POINT[n] + 4 * k}'] = 0


SPEEDS = [*vec('touch', -1, 1, NORMAL, far=False), *[f for n in range(2) for f in vec('touch', -900, 900, POINT[n], far=False)], *[f for n in range(2) for f in vec(f'body{n}', -900, 900, KEPT, far=False)],
          F('has0', 'i', choices=[0, 1, 1, 1]), F('has1', 'i', choices=[0, 1, 1, 1])]
# `me` is the actor of the case, the first or the second of the two.
SIDES = (('first', {'info0+0': 'self', 'info1+0': 'other'}, 'mesh0'), ('second', {'info0+0': 'other', 'info1+0': 'self'}, 'mesh1'))
INFO = dict(args=['&info0', '&info1', '&list'], host_args=[], words={'list+4': 1, 'list+8': 1}, readable=['info0', 'info1', 'list', 'touch', 'body0', 'body1'])


def told_script(m, this, args):
    mine, theirs = args[0], args[1]
    m.log['event.script'] = 1 if (mine, theirs) in ((m.objects['mesh0'], m.objects['mesh1']), (m.objects['mesh1'], m.objects['mesh0'])) else 9
    return 0


def told_level(m, this, args):
    m.log['event.level'] = 1
    m.log['event.speed'] = args[3]
    return 0


for side, refs, mine in SIDES:
    CASES.append(Case(f'contact_{side}', 0xEA6840, 0xEA6A9E, 'src/core/me_rigid_body.cpp:me_closing_speed', {'self': 'KActor', 'other': 'KActor', 'mesh0': 'StaticMeshComponent', 'mesh1': 'StaticMeshComponent', 'sign': 'SeqEvent_RigidBodyCollision'},
        [*SPEEDS, F(f'{mine}.ScriptRigidBodyCollisionThreshold', 'f', choices=[0, bits(-1.), bits(50.), bits(100.), bits(250.)])],
        [('event.script', 'i'), ('event.level', 'i'), ('event.speed', 'f')], title=f'AActor::OnRigidBodyCollision, he is the {side}', host=f'contact_{side}', shape=contact,
        blocks={'info0': 16, 'info1': 16, 'list': 12, 'touch': 0x34, 'body0': 0x80, 'body1': 0x80, 'events': 4}, refs={**refs, 'info0+4': 'mesh0', 'info1+4': 'mesh1', 'list+0': 'touch', 'events+0': 'sign'},
        **{**INFO, 'readable': INFO['readable'] + ['events']}, lists={'self.GeneratedEvents': ('events', 1)}, classes={'sign': 0x1FFD544},
        stubs={GET_BODY: Stub('the body', 0, body_of), 0xEA65D0: Stub('the script hears it', 4, told_script), 0xEA4670: Stub('the event of the level', 4, told_level)}))


# The hit and the slide of a loose prop. A trail of what each part is asked, in order.
def note(m, what, this):
    part = next(n for n, name in enumerate(PARTS) if m.objects[name] == this)
    m.log['event.trail'] = (m.log.get('event.trail', 0) * 32 + what * 8 + (1 if part == 2 else part)) & 0xFFFFFFFF


def number(m, this, args):
    note(m, 0, this)
    m.log['event.hit' if args[0] == IMPACT else 'event.slide' if args[0] == SLIDE else 'event.other'] = args[2]
    return 0


def asked(what):
    def did(m, this, args):
        note(m, what, this)
        return 0
    return did


def place(m, this, args):
    """The matrix of the prop, from its place and its rotation."""
    v = m.log['values']
    a = [struct.unpack('<i', struct.pack('<I', v[f'self.Rotation+{4 * k}']))[0] * math.pi / 32768 for k in range(3)]
    (sp, sy, sr), (cp, cy, cr) = [math.sin(x) for x in a], [math.cos(x) for x in a]
    rows = [cp * cy, cp * sy, sp, 0, sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp, 0, -(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp, 0,
            *[real(v[f'self.Location+{4 * k}']) for k in range(3)], 1]
    m.uc.mem_write(args[0], struct.pack('<16f', *rows))
    return args[0]


def spin(m, this, args):
    n = int(this == m.spans_by_label['body1'])
    m.uc.mem_write(args[0], struct.pack('<3I', *[m.log['values'][f'spin{n}+{4 * k}'] for k in range(3)]))
    return args[0]


def hit(v, r):
    contact(v, r)
    for k in range(3):
        v[f'touch+{4 * k}'] = bits(real(v[f'self.Location+{4 * k}']) + r.uniform(-90, 90))
    now = r.uniform(5, 500)
    v['now'] = bits(now)
    for name in ('LastImpactTime', 'LastSlideTime'):
        v[f'self.{name}'] = bits(now - r.choice((0., .1, .19, .21, .5, 3.)))
    if r.random() < .5:  # a gentle one, near its limits
        for n in range(2):
            for k in range(3):
                for key in (f'body{n}+{KEPT + 4 * k}', f'touch+{POINT[n] + 4 * k}'):
                    v[key] = bits(real(v[key]) * .02)
                v[f'spin{n}+{4 * k}'] = bits(real(v[f'spin{n}+{4 * k}']) * .02)


for side, refs, mine in SIDES:
    CASES.append(Case(f'prop_contact_{side}', 0xEA8A10, 0xEA932B, 'src/core/me_rigid_body.cpp:me_prop_heard',
        {'self': 'KActor', 'other': 'KActor', 'mesh0': 'StaticMeshComponent', 'mesh1': 'StaticMeshComponent', 'stuff': 'PhysicalMaterial', 'sparks': 'ParticleSystemComponent', 'trail': 'ParticleSystemComponent',
         **{k: 'AudioComponent' for k in ('sound', 'sound2', 'hiss')}},
        [*SPEEDS, *vec('touch', -1, 1), *vec('spin0', -12, 12, far=False), *vec('spin1', -12, 12, far=False), F('now', 'f'), *vec('self.Location', -5000, 5000), *[F(f'self.Rotation+{4 * k}', 'i', -30000, 30000) for k in range(3)],
         F(f'{mine}.PhysMaterialOverride', 'r:stuff', choices=[1]), F('self.ImpactEffectComponent', 'r:sparks', choices=[0, 1, 1]), F('self.ImpactSoundComponent', 'r:sound', choices=[0, 1, 1]), F('self.ImpactSoundComponent2', 'r:sound2', choices=[0, 1, 1]),
         F('self.SlideEffectComponent', 'r:trail', choices=[0, 1, 1]), F('self.SlideSoundComponent', 'r:hiss', choices=[0, 1, 1]), F('self.bCurrentSlide', 'b'), F('self.bSlideActive', 'b', choices=[0, 0, 1]), F('self.LastImpactTime', 'f'), F('self.LastSlideTime', 'f'),
         F('stuff.ImpactThreshold', 'f', choices=[bits(x) for x in (.4, 20., 200.)]), F('stuff.ImpactReFireDelay', 'f', choices=[bits(x) for x in (0., .2, .4)]), F('stuff.SlideThreshold', 'f', choices=[bits(x) for x in (0., 10., 100.)]), F('stuff.SlideReFireDelay', 'f', choices=[bits(x) for x in (0., .2)])],
        [('event.trail', 'i'), ('event.hit', 'f'), ('event.slide', 'f'), ('self.bCurrentSlide', 'b'), ('self.bSlideActive', 'b'), ('self.LastImpactTime', 'f'),
         *[(f'{p}.Translation+{4 * k}', 'f') for p in ('sparks', 'trail') for k in range(3)], *[(f'{p}.Rotation+{4 * k}', 'i') for p in ('sparks', 'trail') for k in range(3)]],
        title=f'AKActor::OnRigidBodyCollision, he is the {side}', host=f'prop_contact_{side}', shape=hit, edges=False,
        blocks={'info0': 16, 'info1': 16, 'list': 12, 'touch': 0x34, 'body0': 0x80, 'body1': 0x80, 'engine': 0x1DC}, refs={**refs, 'info0+4': 'mesh0', 'info1+4': 'mesh1', 'list+0': 'touch', 'self.StaticMeshComponent': mine, 'engine+472': 'stuff'},
        **{**INFO, 'readable': INFO['readable'] + ['engine']}, globals={0x1FF8B20: 'engine', 0x1FFBCA4: 0x3000, 0x1F67254: 1}, scratch={0x1F67254: 1}, code=[(0x116E670, 0x116E6CE)],
        near={**{f'{p}.Translation+{4 * k}': .1 for p in ('sparks', 'trail') for k in range(3)}, **{f'{p}.Rotation+{4 * k}': 64 for p in ('sparks', 'trail') for k in range(3)}},
        stubs={0xEA6840: Stub('what every actor hears', 3, lambda *a: 0), GET_BODY: Stub('the body', 0, body_of), 0xBD6E90: Stub('its spin', 1, spin), 0xB83190: Stub('time', 0, lambda m, this, args: real(m.log['values']['now']), 'f'),
               'KActor+0x190': Stub('its matrix', 1, place), 0x44A940: Stub('the inverse', 1, inverse), 0xC16A00: Stub('place the part', 0, lambda *a: 0), 0xD58B00: Stub('a number for the sparks', 3, number), 0xB688D0: Stub('a number for the sound', 3, number),
               0xD5D110: Stub('sparks', 1, asked(1)), 0xB6A240: Stub('sound', 0, asked(1)), 0xB6A300: Stub('fade in', 2, asked(2))},
        note='the material is the one of the component. Which of the two sounds plays is not compared: they take turns. Ours turns with a quaternion, the PC with a matrix'))
