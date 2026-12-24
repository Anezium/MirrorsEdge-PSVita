"""How the pawns move: speed, step, walk. Addresses, field names and thresholds only."""
import math
import struct
import numpy as np
from bench import Case, F, bits, our_sines, real
from pcfn import Stub, our_estimate

CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def off(*keys, kind='b'):
    """Fields that both sides read and that stay 0 here."""
    return [F(k, kind, choices=[0]) for k in keys]


def direction(values, key):
    """The unit vector that a physics step makes of the acceleration before it asks for the speed."""
    v = np.array([values[f'{key}+{4 * k}'] for k in range(3)], np.uint32).view(np.float32)
    if (abs(v.astype(np.float64)) < np.float32(1e-4)).all():
        return [bits(float(c)) for c in v]
    q = v[0] * v[0] + v[1] * v[1] + v[2] * v[2]
    if q == 1:
        return [int(c) for c in v.view(np.uint32)]
    if q < np.float32(1e-8):
        return [0, 0, 0]
    root = np.uint32(our_estimate(int(q.view(np.uint32)), True)).view(np.float32)
    scale = (np.float32(3) - root * q * root) * (root * np.float32(.5))
    return [int((c * scale).view(np.uint32)) for c in v]


def runs(values, r):
    """What a person does: she runs, she brakes, or she pushes against her own run."""
    kind = r.random()
    if kind < .15:
        for k in range(3):
            values[f'self.Acceleration+{4 * k}'] = 0
    elif kind < .2:
        for k in range(3):
            values[f'self.Acceleration+{4 * k}'] = values[f'self.Velocity+{4 * k}'] = 0
    elif kind < .4:
        for k in range(3):
            values[f'self.Acceleration+{4 * k}'] = bits(-3. * real(values[f'self.Velocity+{4 * k}']))
    if r.random() < .8:
        values['self.Velocity+8'] = values['self.Acceleration+8'] = 0
    with np.errstate(all='ignore'):
        for k, v in enumerate(direction(values, 'self.Acceleration')):
            values[f'way+{4 * k}'] = v


SPEED = ['Velocity', 'Acceleration', 'RMVelocity']
case('calc_velocity', 0x12B3050, 0x12B3E4C, 'src/core/movement.cpp:1760', {'self': 'TdPlayerPawn', 'move': 'TdMove', 'mesh': 'TdSkeletalMeshComponent', 'controller': 'TdPlayerController'},
     [F('dt', 'f', .001, .1, far=False), F('limit', 'f', 0, 900), F('friction', 'f', 0, 12, far=False), F('brake', 'i', choices=[0, 1, 1]), *axes('self.Velocity', -700, 700), *axes('self.Acceleration', -3000, 3000),
      *[F(f'way+{4 * k}', 'f') for k in range(3)], *axes('self.RMVelocity', -700, 700), *axes('self.AngularVelocity', -9, 9), F('self.AccelRate', 'f', 0, 6144), F('self.TaserDamageLevel', 'f', 0, 120),
      F('move.SpeedModifier', 'f', 0, 2, edges=[1]), F('move.bUsePreciseLocation', 'b', choices=[0, 0, 0, 1]), *axes('move.RootMotionScale', -1, 1, choices=[bits(1.)]), F('self.BrakingFrictionStrength', 'f', 0, 3),
      F('self.Physics', 'y', choices=[1, 1, 2, 12, 13]), F('self.bForceMaxAccel', 'b', choices=[0, 0, 0, 1]), F('self.bForceMaxAccelOneFrame', 'b', choices=[0, 0, 0, 1]), *[F(f'self.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)],
      F('mesh.RootMotionMode', 'y', choices=[2, 2, 2, 0, 1, 3]), F('mesh.PreviousRMM', 'y', choices=[0, 1, 2, 3]), *[F(f'mesh.RootMotionDelta+{16 + 4 * k}', 'f', -30, 30) for k in range(3)], F('self.bForceRMVelocity', 'b', choices=[0, 0, 0, 0, 0, 0, 0, 1]),
      F('self.bForceRegularVelocity', 'b', choices=[0, 0, 0, 1]), F('self.Controller', 'r:controller', choices=[1]), F('self.bIsCrouched', 'b'), F('self.bIsWalking', 'b'), F('self.CrouchedPct', 'f', 0, 1),
      F('self.WalkingPct', 'f', 0, 1), *off('controller.bPreciseDestination'), F('self.MovementState', 'y', choices=[0])],
     [*[(f'self.{v}+{4 * k}', 'f') for v in SPEED for k in range(3)], *[(f'self.AngularVelocity+{4 * k}', 'f') for k in range(3)], ('self.bForceMaxAccelOneFrame', 'b'),
      *[(f'mesh.RootMotionDelta+{16 + 4 * k}', 'f') for k in range(3)]],
     title='ATdPawn::vf_410', args=['&way', 'dt', 'limit', 'friction', 0, 'brake', 0], host='calc_velocity', arrays={'self.Moves': 1}, refs={'self.Moves[0]': 'move', 'self.Mesh': 'mesh', 'move.PawnOwner': 'self'},
     blocks={'way': 12}, readable=['way'], ignored={f'way+{4 * k}': 'ours works the direction out again for each part of the step' for k in range(3)}, code=[(0xEFC460, 0xEFD79E), (0x545E00, 0x545E37), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10), (0x12B4870, 0x12B48B4), (0x11FAAD0, 0x11FAAD4), (0xEF9190, 0xEF9201)],
     stubs={0xF2DFE0: Stub('IsHumanControlled', 0, lambda m, this, args: 1)}, tables={0x2028088: our_sines}, shape=runs, same_estimate=True, note='nobody asks for a precise destination: only a game over the network sets it')


# The step. The world answers by the number of the question, so both programs must ask the same things in the same order.
def place_of(m, at):
    return struct.unpack('<3f', m.uc.mem_read(at, 12))


def drawn(values, n):
    """What stands in the way at question `n`. The same rule is `NumberedWorld` in host_movement.cpp."""
    h = (values['world'] + n * 0x9E3779B9) & 0xFFFFFFFF
    def draw():
        nonlocal h
        h = (h * 0x0019660D + 0x3C6EF35F) & 0xFFFFFFFF
        return h >> 16
    draw()
    if draw() % 8 >= values['world.often']:
        return None
    kind, t = draw() % 4, draw() % 65 / 64.
    return dict(time=bits([0., .03125, t, t][kind]), wall=draw() % 4, guard=draw() % 8 == 0)


def fresh(m, at, answer=None):
    """A new record of a contact, with the answer in it."""
    given = m.log['values']
    words = [0] * 19
    words[8], words[9], words[16] = bits(1.), 0xFFFFFFFF, 0xFFFFFFFF
    if answer:
        words[1] = m.objects['guard' if answer['guard'] else 'wall']
        words[5:8] = [given[f'world.wall{answer["wall"]}+{4 * k}'] for k in range(3)]
        words[8] = answer['time']
    m.uc.mem_write(at, struct.pack('<19I', *words))


def asks(m):
    m.log['event.asks'] = n = m.log.get('event.asks', 0) + 1
    return drawn(m.log['values'], n)


def go(m, this, args):
    """UWorld::MoveActor: the pawn goes as far as the answer lets it."""
    pawn, delta, rotation, flags, hit = args
    by, at = place_of(m, delta), pawn + 0xE8
    if by == (0., 0., 0.):
        m.uc.mem_write(hit + 4, bytes(4))
        m.uc.mem_write(hit + 0x20, struct.pack('<f', 1.))
        return 1
    answer = asks(m)
    n = m.log['event.moves'] = m.log.get('event.moves', 0) + 1
    if n <= 12:
        for k in range(3):
            m.log[f'event.move{n}+{4 * k}'] = bits(by[k])
    fresh(m, hit, answer)
    time = np.float32(real(answer['time']) if answer else 1.)
    m.uc.mem_write(at, struct.pack('<3f', *(float(np.float32(v) * time + np.float32(p)) for v, p in zip(by, place_of(m, at)))))
    return int(not answer)


def look(m, this, args):
    """UWorld::SingleLineCheck: gives 1 for a free way."""
    hit, source, end, start, flags, extent, light = args
    answer = asks(m)
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(place_of(m, at)):
            m.log[f'event.look.{name}+{4 * k}'] = bits(v)
    fresh(m, hit, answer)
    return int(not answer)


def wall_hit(m, this, args):
    if args[3] == m.objects['guard']:
        return 0  # APawn::HitWall: a pawn is no wall
    n = m.log['event.HitWall'] = m.log.get('event.HitWall', 0) + 1
    for k in range(3):
        m.log[f'event.wall+{4 * k}'] = args[k]
    if n == m.log['values']['falls_at']:  # what a script may do at a wall
        m.uc.mem_write(this + 0x68, b'\2')
    return 0


def shifted(m, this, args):
    """The offset of the meshes, for a pawn that looks along x."""
    for k in range(2):
        at = m.objects['mesh'] + 0x180 + 4 * k
        m.uc.mem_write(at, struct.pack('<f', max(-32., min(32., struct.unpack('<f', m.uc.mem_read(at, 4))[0] + real(args[k])))))
    return 0


def steps(values, r):
    """Walls that stand straight or almost, ramps and floors, before a step of a usual length."""
    away, long = r.uniform(0, 2 * math.pi), r.choice([1, 5, 11, 13, 25, 60])
    ahead = [math.cos(away) * long, math.sin(away) * long, 0.]
    for k in range(3):
        values[f'delta+{4 * k}'], values[f'want+{4 * k}'] = bits(ahead[k]), bits(ahead[k] / long)
    for n, key in enumerate(('hit', 'world.wall0', 'world.wall1', 'world.wall2', 'world.wall3')):
        turn = away + math.pi + r.choice([0, 0, .2, -.2, .7, -.7, .9, -.9, 1.2, -1.2, 1.5, -1.5, 2.5, 3.1])
        z = r.choice([0., 0., 0., .05, .079, .081, .3, .6, .72, .9, 1., -.3])
        side = math.sqrt(1 - z * z)
        for k, v in enumerate((math.cos(turn) * side, math.sin(turn) * side, z)):
            values[f'{key}+{4 * k + (20 if key == "hit" else 0)}'] = bits(v)


def triple(key, out='f'):
    return [(f'{key}+{4 * k}', out) for k in range(3)]


WORLD = [F('world', 'i', 1, 0x7FFFFFFF, far=False), F('world.often', 'i', choices=[2, 4, 6, 7, 8]), *[f for n in range(4) for f in axes(f'world.wall{n}', -1, 1, far=False)]]
CYLINDER = [*axes('body.Translation', -10, 10, far=False, choices=[0, 0, bits(-8.)]), F('body.CollisionHeight', 'f', choices=[bits(90.)]), F('body.CollisionRadius', 'f', choices=[bits(30.)])]
MOVED = [*triple('self.Location'), ('event.asks', 'i'), ('event.moves', 'i'), *[o for n in range(1, 13) for o in triple(f'event.move{n}')], *[o for n in ('start', 'end', 'extent') for o in triple(f'event.look.{n}')],
         ('event.HitWall', 'i'), *triple('event.wall'), ('self.Physics', 'y')]
SIDE = (0x12B0EC0, 0x12B160B)
MOVES = {0xC12050: Stub('MoveActor', 5, go), 0xC14910: Stub('SingleLineCheck', 7, look), 0xB93830: Stub('the box of the pawn', 1, lambda m, this, args: m.uc.mem_write(args[0], struct.pack('<3f', 30., 30., 90.)) or args[0]),
         'TdPlayerPawn+0x1f0': Stub('HitWall', 5, wall_hit), 'TdPlayerPawn+0x424': Stub('the offset of the meshes', 4, shifted)}
case('step_up', 0x12B7860, 0x12B8A24, 'src/core/movement.cpp:2126', {'self': 'TdPlayerPawn', 'body': 'CylinderComponent', 'move': 'TdMove', 'wall': 'StaticMeshActor', 'guard': 'TdBotPawn', 'mesh': 'TdSkeletalMeshComponent'},
     [*WORLD, *CYLINDER, *axes('self.Location', -5000, 5000, far=False), *[F(f'down+{4 * k}', 'f', choices=[bits(v)]) for k, v in enumerate((0., 0., -1.))], *axes('want', -1, 1), *axes('delta', -60, 60), *[F(f'hit+{20 + 4 * k}', 'f', -1, 1) for k in range(3)], F('hit+32', 'f', 0, 1, choices=[0, 0, bits(.25)]),
      F('hit+4', 'r:wall', choices=[1]), F('hit+48', 'i', choices=[0]), F('self.MaxStepHeight', 'f', choices=[bits(35.), bits(24.)]), F('self.WalkableFloorZ', 'f', choices=[bits(.7), bits(.71)]), *[F(f'self.Rotation+{4 * k}', 'i', choices=[0]) for k in range(3)],
      F('mesh.Translation+0', 'f', choices=[0]), F('mesh.Translation+4', 'f', choices=[0]), F('self.bCollideWorld', 'b', choices=[1]), F('self.Physics', 'y', choices=[1]), F('self.MovementState', 'y', choices=[0]), F('move.bUseCustomCollision', 'b'), F('self.bJustTeleported', 'b'), F('falls_at', 'i', choices=[0, 0, 0, 0, 1, 2])],
     [*MOVED, ('mesh.Translation+0', 'f'), ('mesh.Translation+4', 'f'), ('self.bJustTeleported', 'b'), ('self.EvadeTimer', 'f'), *[(f'hit+{20 + 4 * k}', 'f') for k in range(3)], ('hit+32', 'f')], title='ATdPawn::vf_210', host='step_up',
     args=['&down', '&want', '&delta', '&hit'], arrays={'self.Moves': 1}, refs={'self.Moves[0]': 'move', 'move.PawnOwner': 'self', 'self.CylinderComponent': 'body', 'self.CollisionComponent': 'body', 'self.Mesh1p': 'mesh'},
     blocks={'down': 12, 'want': 12, 'delta': 12, 'hit': 76}, readable=['down', 'want', 'delta', 'hit'], code=[SIDE, (0xEF9AA0, 0xEF9DC4), (0x12C3790, 0x12C37F4)], globals={0x1FFBCA4: 0x3000}, classes={'guard': 0x205678C, 'wall': 0}, stubs=MOVES, shape=steps,
     ignored={f'hit+{k}': 'the rest of the record is copied whole' for k in [*range(0, 20, 4), *range(36, 76, 4)]}, same_estimate=True, note='the world answers by the number of the question')
