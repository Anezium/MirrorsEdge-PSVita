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
