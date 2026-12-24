"""The Td* natives of the pawns, the controllers, the volumes and the path nodes. Addresses, field names and thresholds only."""
import math
import struct
import unicorn.x86_const as ux
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub

CASES = []
VECTOR = 'Core.Object.Vector'
XYZ = (0, 4, 8)


def case(*a, **k):
    CASES.append(Case(*a, **k))


def axes(key, lo, hi, **k):
    return [F(f'{key}+{n}', 'f', lo, hi, **k) for n in XYZ]


def out3(key):
    return [(f'{key}+{n}', 'f') for n in XYZ]


def label(m, at):
    return next((k for k, v in m.objects.items() if v == at), None)


def is_a(name, *labels):
    """The engine asks if an object is of a class: yes for the objects of these labels."""
    def answer(m, this, args):
        at, = struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))
        return at if at in [m.objects[x] for x in labels] else 0
    return Stub(f'is a {name}', 0, answer)


# The steps of a ladder and of a pipe.
STEP = (0x12AB3B0, 0x12AB49C)  # ATdLadderVolume::GetLadderLocation
LAST = (0x12AA0E0, 0x12AA10F)
LADDER = [F('self.LadderType', 'y', 0, 2), *axes('self.WallNormal', -1, 1, far=False), *axes('self.MoveDirection', -1, 1, far=False),
          *[F(f'self.{k}', 'f', -60, 60, far=False) for k in ('XYOffsetPipe', 'ZOffsetPipe', 'XYOffsetLadder', 'ZOffsetLadder')]]


def ladder(name, pc, end, line, count, inputs, outputs, title, ret, **k):
    def climbs(v, r):
        """Steps of one length, as the editor lays them."""
        z, step = r.uniform(-3000, 3000), r.choice([16., 25., 40.])
        for i in range(count):
            v[f'self.PawnLadderLocations[{i}]+8'] = bits(z + i * step)
        if 'z' in v and r.random() < .9:
            v['z'] = bits(z + r.uniform(-1.5, count + .5) * step)

    case(name, pc, end, f'src/core/me_ladder.cpp:{line}', {'self': 'TdLadderVolume'},
         [*LADDER, *[f for i in range(count) for f in axes(f'self.PawnLadderLocations[{i}]', -3000, 3000, far=False)], *inputs], outputs,
         title='ATdLadderVolume::' + title, ret=ret, arrays={'self.PawnLadderLocations': count}, elements={'self.PawnLadderLocations': VECTOR},
         host='native:' + title.split(' ')[0], shape=climbs, **k)


ladder('ladder_location', *STEP, 42, 6, [F('index', 'i', -2, 8)], out3('ret'), 'GetLadderLocation', None, args=['&ret', 'index'], host_args=['index'],
       blocks={'ret': 12})
for n in (2, 6):
    ladder(f'ladder_last_{n}', *LAST, 32, n, [], [('ret', 'i')], f'GetLastStep ({n} steps)', 'i')
Z = [F('z', 'f', -3000, 3000)]
ladder('ladder_closest', 0x12A9FE0, 0x12AA073, 48, 6, Z, [('ret', 'i')], 'GetClosestStep', 'i', args=['z'], code=[STEP])
ladder('ladder_up', 0x12AA080, 0x12AA0D5, 78, 6, Z, [('ret', 'i')], 'GetClosestStepUp', 'i', args=['z'], code=[STEP])
for n in (2, 6):
    ladder(f'ladder_down_{n}', 0x12A88D0, 0x12A891E, 82, n, Z, [('ret', 'i')], f'GetClosestStepDown ({n} steps)', 'i', args=['z'], code=[STEP, LAST])

# The curve of a beam, a ledge or a zip line.
POINTS = [f for k in ('Start', 'Middle', 'End') for f in axes(f'self.{k}', -3000, 3000, far=False)]
case('spline_slope', 0x12A9580, 0x12A973D, 'src/core/me_parkour.cpp:903', {'self': 'TdZiplineVolume'}, [*POINTS, F('t', 'f', 0, 1)], out3('ret'),
     title='ATdMovementVolume::GetSlopeOnSpline', args=['&ret', 't'], host_args=['t'], blocks={'ret': 12}, host='native:GetSlopeOnSpline',
     near={f'ret+{n}': 2.4e-7 for n in XYZ})


def curve(v, r):
    """The samples of a real curve, and a place near it."""
    n = 9
    p = [[r.uniform(-1500, 1500) for _ in range(3)] for _ in range(3)]
    if r.random() < .5:
        p[1] = [(a + b) / 2 for a, b in zip(p[0], p[2])]
    for i in range(n):
        t = i / (n - 1)
        for k in range(3):
            v[f'self.SplineLocations[{i}]+{4 * k}'] = bits((1 - t) ** 2 * p[0][k] + 2 * t * (1 - t) * p[1][k] + t * t * p[2][k])
    if r.random() < .9:
        i = r.randrange(n)
        for k in range(3):
            v[f'at+{4 * k}'] = bits(real(v[f'self.SplineLocations[{i}]+{4 * k}']) + r.uniform(-150, 150))


case('spline_closest', 0x12A9740, 0x12A9F0B, 'src/core/me_parkour.cpp:921', {'self': 'TdBalanceWalkVolume'},
     [*axes('at', -3000, 3000, far=False), F('hint', 'i', -1, 7, far=False), F('self.NumSplineSegments', 'i', choices=[8]),
      *[f for i in range(9) for f in axes(f'self.SplineLocations[{i}]', -3000, 3000, far=False)]],
     [*out3('point'), ('param', 'f')], title='ATdMovementVolume::FindClosestPointOnDSpline', args=['at+0', 'at+4', 'at+8', '&point', '&param', 'hint'],
     blocks={'point': 12, 'param': 4}, arrays={'self.SplineLocations': 9}, elements={'self.SplineLocations': VECTOR}, shape=curve, host='spline_closest', host_args=[])

# Small ones of the pawns.
ARMOR = [f'Armor{a}{b}' for a in ('Bullets', 'Melee') for b in ('Head', 'Body', 'Legs')]
for name, pc, end, cls in (('armor_player', 0x12B25C0, 0x12B26BC, 'TdPlayerPawn'),):
    case(name, pc, end, 'src/core/me_player.cpp:208', {'self': cls},
         [F('level', 'i', -1, 3), *[F(f'self.{k}Settings+{n}', 'f', 0, 5) for k in ARMOR for n in XYZ], *[F(f'self.{k}', 'f', 0, 5) for k in ARMOR]],
         [(f'self.{k}', 'f') for k in ARMOR], title='ATdPawn::SetArmorDifficultyLevel', args=['level'], host='native:SetArmorDifficultyLevel')
MOVES = {f'move{i}': 'TdMove:TdMove_Walking' for i in range(3)}
case('one_shot_penalty_sniper', 0x12BA900, 0x12BA914, 'src/core/me_ai.cpp:364', {'self': 'TdPlayerPawn', **MOVES},
     [F('self.MovementState', 'y', 0, 2), *[F(f'{k}.AiAimOneShotPenalty', 'f', 0, 5) for k in MOVES]], [('ret', 'f')],
     title='ATdPawn::GetAIAimingOneShotPenaltySniper', ret='f', host='native:GetAIAimingOneShotPenaltySniper', arrays={'self.Moves': 3},
     refs={f'self.Moves[{i}]': k for i, k in enumerate(MOVES)})
RANGE = [F(f'self.{k}', 'b') for k in ('bUseTemporaryCombatRange', 'bForceCombatRange_Preferred', 'bChaseAI')]
case('min_combat_distance', 0x1236DC0, 0x1236E4D, 'src/core/me_player.cpp:1228', {'self': 'TdBotPawn', 'weapon': 'TdWeapon'},
     [*RANGE, *[F(f'self.{k}', 'f', 0, 4000) for k in ('TemporaryCombatRange', 'ForcedCombatRange_Preferred')], F('self.Weapon', 'r:weapon', choices=[0, 1, 1, 1]),
      F('self.MyWeapon', 'r:weapon', choices=[0, 1, 1, 1]), *[F(f'weapon.{k}', 'f', 0, 4000) for k in ('CombatRange_Min', 'CombatRange_Preferred', 'CombatRange_Preferred_CHASE')]],
     [('ret', 'f')], title='ATdBotPawn::GetMinCombatDistance', ret='f', host='native:GetMinCombatDistance',
     code=[(0x1236890, 0x12368E9), (0x120C3B0, 0x120C3B7), (0x120C8C0, 0x120C8EC)], refs={'weapon.Owner': 'self'}, stubs={0x11F3660: is_a('TdBotPawn', 'self')},
     shape=lambda v, r: v.update({'self.MyWeapon': v['self.Weapon']}),
     note='Weapon and MyWeapon hold the same weapon, as the scripts keep them')
AREAS = ('self', 'one', 'two')
case('grenade_area', 0x124A0A0, 0x124A1F6, 'src/core/me_ai.cpp:675', {'self': 'TdGrenadeTargetArea', 'one': 'TdGrenadeTargetArea', 'two': 'TdGrenadeTargetArea', 'pawn': 'TdPlayerPawn'},
     [F('self.bForceAIThrow', 'b', choices=[0, 0, 1]), *axes('pawn.Location', -900, 900),
      *[f for a in AREAS for f in (F(f'{a}.bUsedAsTrigger', 'b', choices=[0, 1, 1]), F(f'{a}.Radius', 'f', 0, 900), F(f'{a}.Height', 'f', 0, 900), *axes(f'{a}.Location', -900, 900))],
      F('self.TriggerAreas[1]', 'r:two')], [('ret', 'b')], title='ATdGrenadeTargetArea::IsPawnInArea', args=['&pawn'], ret='b', host='native:IsPawnInArea',
     arrays={'self.TriggerAreas': 2}, refs={'self.TriggerAreas[0]': 'one'})
case('path_limits', 0x122EC40, 0x122ECF0, 'src/core/me_navigation.cpp:453', {'self': 'TdPathLimits'},
     [*axes('at', -900, 900), *axes('self.Location', -900, 900), F('self.LimitRadius', 'f', -10, 900), F('self.LimitHeight', 'f', -10, 900), F('self.VolumeLimit', 'r:self', choices=[0])], [('ret', 'b')],
     title='ATdPathLimits::Contains', args=['at+0', 'at+4', 'at+8'], ret='b', refs={}, readable=(), host='native:Contains',
     globals={}, stubs={}, note='the limit has no volume')


def stack(m, n=0):
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4 + 4 * n, 4))[0]


SINES = {0x2028088: struct.pack('<16384f', *(math.sin(i * 2. * math.pi / 16384) for i in range(16384)))}  # as in cases.py
CHILD = 'Engine.AnimNodeBlendBase.AnimBlendChild'
CURVE = 'Core.Object.InterpCurvePointFloat'
TURN = [F(f'self.Rotation+{n}', 'i', -32768, 32767) for n in XYZ]
MATRIX = (0x4A0D70, 0x4A0F10)  # FRotationMatrix

# The nine kinds of custom animation, each with its node for either view.
SLOTS = [('CustomCannedNode1p', 'CustomCannedNode3p'), ('CustomCannedUpperBodyNode1p', 'CustomCannedUpperBodyNode3p'), ('CustomFullBodyNode1p', 'CustomFullBodyNode3p'),
         ('CustomFullBodyDirNode1p', 'CustomFullBodyDirNode3p'), ('CustomUpperBodyNode1p', 'CustomUpperBodyNode3p'), ('CustomLowerBodyNode1p', 'CustomLowerBodyNode3p'),
         ('CustomCameraNode',), ('CustomWeaponNode1p', 'CustomWeaponNode3p'), ('CustomFaceNode',)]
NODES = {f'n{i}': name for i, name in enumerate(n for pair in SLOTS for n in pair)}
CLIPS = {n: 's' + n[1:] for n in NODES}


def notified(m, this, args):
    m.log['event.OnAnimationStopped'] = m.log.get('event.OnAnimationStopped', 0) + 1


case('stop_all_animations', 0x12B2370, 0x12B2425, 'src/core/me_player.cpp:732',
     {'self': 'TdPlayerPawn', 'move': 'TdMove', **{n: 'TdAnimNodeSlot' for n in NODES}, **{s: 'AnimNodeSequence' for s in CLIPS.values()}},
     [F('blend', 'f', 0, 1), *[F(f'self.{name}', f'r:{n}', choices=[0, 1, 1, 1]) for n, name in NODES.items()], F('self.MovementState', 'y', choices=[0]),
      F('move.CurrentCustomAnimName', 'i', 1, 3, far=False), F('move.CurrentCustomAnimName+4', 'i', choices=[0]),
      *[F(f'{s}.AnimSeqName', 'i', 1, 3, far=False) for s in CLIPS.values()], *[F(f'{s}.AnimSeqName+4', 'i', choices=[0]) for s in CLIPS.values()],
      *[F(f'{n}.bIsPlayingCustomAnim', 'b') for n in NODES], *[F(f'{n}.Children[{k}].Weight', 'f', 0, 1) for n in NODES for k in (0, 1)],
      *[F(f'{n}.BlendTimeToGo', 'f', 0, 1) for n in NODES], *[F(f'{n}.TargetChildIndex', 'i', choices=[0, 1]) for n in NODES],
      *[F(f'{n}.CustomChildIndex', 'i', choices=[0, 1, 1, 1]) for n in NODES]],
     [(f'{n}.bIsPlayingCustomAnim', 'b') for n in NODES] + [(f'{n}.Children[{k}].Weight', 'f') for n in NODES for k in (0, 1)]
     + [(f'{n}.TargetWeight[{k}]', 'f') for n in NODES for k in (0, 1)] + [(f'{n}.BlendTimeToGo', 'f') for n in NODES]
     + [(f'{n}.TargetChildIndex', 'i') for n in NODES] + [('event.OnAnimationStopped', 'i')],
     title='ATdPawn::StopAllCustomAnimations', args=['blend'], host='native:StopAllCustomAnimations',
     arrays={'self.Moves': 1, **{f'{n}.Children': 2 for n in NODES}, **{f'{n}.TargetWeight': 2 for n in NODES}}, elements={f'{n}.Children': CHILD for n in NODES},
     refs={'self.Moves[0]': 'move', **{f'{n}.Children[1].Anim': s for n, s in CLIPS.items()}},
     code=[(0x12BAB30, 0x12BAD9E), (0xCF3180, 0xCF31A5), (0xCF3270, 0xCF3293), (0xCEFF80, 0xCF0036)],
     stubs={0x12B0600: Stub('OnAnimationStopped', 1, notified), 0xCF0580: Stub('cast', 0, lambda m, this, args: stack(m))})


def slot_choice(v, r):
    v['kind'] = r.randrange(9) if r.random() < .95 else 9


case('blend_out_time', 0x12B2200, 0x12B234B, 'src/core/me_parkour.cpp:329', {'self': 'TdPlayerPawn', **{n: 'TdAnimNodeSlot' for n in NODES}},
     [F('kind', 'y', 0, 9), F('time', 'f', 0, 2), *[F(f'{n}.PendingBlendOutTime', 'f', 0, 2) for n in NODES]], [(f'{n}.PendingBlendOutTime', 'f') for n in NODES],
     title='ATdPawn::SetCustomAnimsBlendOutTime', args=['kind', 'time'], host='native:SetCustomAnimsBlendOutTime', refs={f'self.{name}': n for n, name in NODES.items()},
     code=[(0x120DEB0, 0x120DEC1)], shape=slot_choice)

def turned_back(m, this, args):
    """The inverse of a pure turn is its transpose."""
    a = struct.unpack('<16I', m.uc.mem_read(this, 64))
    m.uc.mem_write(args[0], struct.pack('<16I', *(a[4 * k + i] for i in range(4) for k in range(4))))
    return args[0]


PLACES = [F(f'{n}.Translation+{k}', 'f', -40, 40) for n in ('first', 'third') for k in (0, 4)]
case('offset_mesh', 0x12BA050, 0x12BA23A, 'src/core/me_parkour.cpp:236', {'self': 'TdPlayerPawn', 'first': 'TdSkeletalMeshComponent', 'third': 'TdSkeletalMeshComponent'},
     [*axes('by', -40, 40, far=False), F('world', 'b'), *TURN, F('self.Mesh1p', 'r:first'), F('self.Mesh3p', 'r:third'), *PLACES], [(f.key, 'f') for f in PLACES],
     title='ATdPawn::OffsetMeshXY', args=['by+0', 'by+4', 'by+8', 'world'], host='native:OffsetMeshXY', code=[MATRIX], tables=SINES, stubs={0x44A940: Stub('FMatrix::Inverse', 1, turned_back)},
     near={f.key: 3e-5 for f in PLACES}, note='the inverse of a turn is answered by its transpose')


def floor(m, this, args):
    """The floor of the C library: the number is on the stack, as a double."""
    return math.floor(struct.unpack('<d', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 8))[0])


def rising(v, r):
    if 9e-5 < math.hypot(real(v['forward']), real(v['strafe'])) < 1.1e-4:
        v['strafe'] = 0  # the edge where the stick counts as still: the last bit of the turn decides
    for name in ('Light', 'Heavy'):
        at = 0.
        for i in range(3):
            v[f'self.AccelCurve_{name}Weapon[{i}].InVal'] = bits(at)
            at = real(bits(at + r.uniform(50, 500)))


CURVES = ('AccelCurve_LightWeapon', 'AccelCurve_HeavyWeapon')
case('sprint_acceleration', 0x12BD920, 0x12BDFCE, 'src/core/me_player.cpp:395', {'self': 'TdPlayerPawn', 'weapon': 'TdWeapon', 'volume': 'PhysicsVolume'},
     [F('forward', 'f', -1, 1), F('strafe', 'f', -1, 1), F('turn', 'i', -9000, 9000, far=False), F('dt', 'f', .01, .1, far=False), *axes('self.Velocity', -900, 900, far=False), *TURN,
      F('self.Physics', 'y', 1, 2), F('self.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 2), F('volume.GroundFriction', 'f', 0, 12),
      *[F(f'self.{k}', 'f', lo, hi, far=False) for k, lo, hi in (('SpeedMaxBaseVelocity', 100, 500), ('SpeedSprintVelocityAccelerationFactor', 1, 60), ('SpeedTurnDecelerationFactor', 0, 9))],
      F('self.SpeedSprintEnergy', 'f', 0, 300), *[F(f'self.{c}[{i}].InVal', 'f', 0, 900, far=False) for c in CURVES for i in range(3)],
      *[F(f'self.{c}[{i}].OutVal', 'f', -100, 1200, far=False) for c in CURVES for i in range(3)], *[F(f'self.{c}[{i}].InterpMode', 'y', choices=[0]) for c in CURVES for i in range(3)]],
     out3('ret') + [('self.SpeedSprintEnergy', 'f')], title='ATdPawn::GetSprintAcceleration', args=['&ret', 'forward', 'strafe', 'turn', 'dt'], blocks={'ret': 12},
     host='native:GetSprintAcceleration', host_args=['forward', 'strafe', 'turn', 'dt'], arrays={f'self.{c}': 3 for c in CURVES}, elements={f'self.{c}': CURVE for c in CURVES},
     refs={'self.PhysicsVolume': 'volume'}, code=[MATRIX, (0xD4A1D0, 0xD4A650)], tables=SINES, stubs={0x131172C: Stub('floor', 0, floor, 'f')}, shape=rising,
     near={k: .105 for k, _ in out3('ret')}, note='the answer goes by steps of a tenth: a last bit can turn into one step')


def eyes(m, this, args):
    for at, field in zip(args, ('Location', 'Rotation')):
        for n in XYZ:
            m.uc.mem_write(at + n, struct.pack('<I', m.log['values'][f'eye.{field}+{n}']))


SCORE = [(0x11C2DC0, 0x11C2FA2), (0x1172060, 0x1172120), MATRIX]
ENEMIES = ('one', 'two', 'three')
for name, pc, end, title, who in (('aim_target', 0x11C2FB0, 0x11C3094, 'GetAATarget', 'eye'), ('melee_target', 0x11C30A0, 0x11C314A, 'GetMeleeTarget', 'pawn')):
    case(name, pc, end, 'src/core/me_player.cpp:1158', {'self': 'TdPlayerController', 'pawn': 'TdPlayerPawn', 'eye': 'TdPlayerPawn', **{e: 'TdBotPawn' for e in ENEMIES}},
         [F('range', 'f', 1, 900, far=False), *axes(f'{who}.Location', -900, 900), *[F(f'{who}.Rotation+{n}', 'i', -32768, 32767) for n in XYZ],
          *[f for i, e in enumerate(ENEMIES) for f in (*axes(f'{e}.Location', -900, 900), F(f'self.LocalEnemies[{i}].Enemy', f'r:{e}', choices=[0, 1, 1, 1, 1]), F(f'self.LocalEnemies[{i}].bVisible', 'b', choices=[0, 1, 1, 1]))],
          *[F(f'{k}.bDeleteMe', 'b', choices=[0]) for k in (*ENEMIES, 'pawn')],
          *([F('self.PlayerCamera', 'r:eye', choices=[0])] + [F(f'self.{k}+{n}', t, choices=[0]) for k, t in (('Location', 'f'), ('Rotation', 'i')) for n in XYZ] if who == 'eye' else [])],
         [(f'ret={e}', 'b') for e in ENEMIES], title=f'ATdPlayerController::{title}', args=['range'], ret='i', host=f'native:{title}', arrays={'self.LocalEnemies': 3},
         elements={'self.LocalEnemies': 'TdGame.TdPlayerController.LocalEnemy'}, refs={'self.Pawn': 'pawn', 'self.ViewTarget': 'eye'}, code=SCORE, tables=SINES,
         stubs={0x5D94F0: Stub('GetPlayerViewPoint', 2, eyes)} if who == 'eye' else {})


def box(m, this, args):
    """The box and its place are kept, the case says if it meets something."""
    for n in XYZ:
        m.log[f'trace.start+{n}'], = struct.unpack('<I', m.uc.mem_read(args[1] + n, 4))
        m.log[f'trace.extent+{n}'], = struct.unpack('<I', m.uc.mem_read(args[2] + n, 4))
    return m.log['values']['hit']


case('can_drop_weapon', 0x12BADD0, 0x12BAF7F, 'src/core/me_sp01.cpp:287', {'self': 'TdBotPawn'}, [*axes('self.Location', -9000, 9000), *TURN, F('hit', 'b')],
     [('ret', 'b'), *out3('trace.start'), *out3('trace.extent')], title='ATdPawn::CanDropWeapon', ret='b', code=[MATRIX], tables=SINES, globals={0x1FFBCA4: 0},
     stubs={0xC13B00: Stub('a box against the world', 4, box)}, near={k: 2e-3 for k, _ in out3('trace.start')}, note='our matrix of a turn multiplies in another order')

# What a link with a move costs. The set-up is that of the common link in cases.py.
import cases as links  # noqa: E402  it is complete when it loads this file


def runs(v, r):
    """Short runs and sharp turns before the link."""
    links.ways(v, r)
    v['spec.CostForHeightDiff'] = 0  # another lane repairs it, 25f523bc
    for a, b in (('from', 'before'), ('before', 'far')):
        for k in (0, 4):
            v[f'{b}.Location+{k}'] = bits(real(v[f'{a}.Location+{k}']) + r.uniform(-420, 420))


MOVES_COST = [F('before.previousPath', 'r:far', choices=[0, 1, 1, 1]), F('spec.WalkToNodeCost', 'i', 0, 2000, far=False), *axes('far.Location', -3000, 3000)]
for name, cls, node, pc, end, title in (('path_cost_move', 'TdMoveReachSpec', 'TdMoveNode', 0x12433B0, 0x12435DD, 'UTdMoveReachSpec::GetDefaultCostFor'),
                                        ('path_cost_grab', 'TdReachSpec_GrabHeave', 'TdMoveNode', 0x12433B0, 0x12435DD, 'UTdMoveReachSpec::GetDefaultCostFor, a grab'),
                                        ('path_cost_vault', 'TdReachSpec_Vault', 'TdMoveNode_Vault', 0x1244410, 0x1244457, 'UTdReachSpec_Vault::GetDefaultCostFor')):
    vault = node == 'TdMoveNode_Vault'
    case(name, pc, end, 'src/core/me_path.cpp:163', {**links.ROUTE, 'spec': cls, 'to': node, 'far': 'NavigationPoint'},
         [F(x.key, x.kind, choices=[0]) if x.key == 'to.bBlocked' else x for x in links.OPEN] + links.OWN_COST + MOVES_COST + ([F('spec.bHighVault', 'b'), F('to.iHighVaultCost', 'i', 0, 900, far=False), F('to.iVaultOntoCost', 'i', 0, 900, far=False)] if vault else []),
         [('ret', 'i')], title=title, host='path_cost', this='spec', args=['&pawn'], host_args=[], ret='i', refs=links.ROUTE_REFS,
         code=[(0x1242770, 0x1242AB5), (0xF9F910, 0xF9FAED), (0x11E7C00, 0x11E7C9B), *([(0x12433B0, 0x12435DD)] if vault else [])],
         stubs={**links.ROUTE_CASTS, 0x1240420: is_a('TdReachSpec_GrabHeave', *(['spec'] if cls.endswith('GrabHeave') else [])), 0x1243290: is_a('TdMoveNode_Vault', 'to')}, shape=runs)


# What the scripts ask of a policeman.
case('is_moving', 0x11E7E70, 0x11E7E96, 'src/core/me_sp01.cpp:219', {'self': 'TdAIController', 'pawn': 'TdBotPawn'},
     [F('pawn.CurrentWalkingState', 'y', 0, 4), F('pawn.MovementState', 'y', 0, 60)], [('ret', 'b')], title='ATdAIController::IsMoving', ret='b', host='native:IsMoving', refs={'self.myPawn': 'pawn'})
case('ignores_move_input', 0x1232FD0, 0x1232FDD, 'src/core/me_sp01.cpp:228', {'self': 'TdBotPawn'}, [F('self.bAIIgnoreMoveInput', 'b')], [('ret', 'b')],
     title='ATdBotPawn::GetIgnoreMoveInput', ret='b', host='native:GetIgnoreMoveInput')
case('in_melee_state', 0x120CFA0, 0x120CFAD, 'src/core/me_sp01.cpp:212', {'self': 'TdAIAnimationController'}, [F('self.AnimationState', 'y', 0, 5)], [('ret', 'b')],
     title='ATdAIAnimationController::IsInMeleeState', ret='b', host='native:IsInMeleeState')
case('riot_is_wide', 0x11EAF30, 0x11EAF4B, 'src/core/me_sp01.cpp:234', {'self': 'TdAI_Riot', 'man': 'TdBotPawn'}, [F(f'self.Clients[{i}]', 'r:man') for i in range(5)], [('ret', 'b')],
     title='ATdAI_Riot::IsWide', ret='b', host='native:IsWide', arrays={'self.Clients': 5})
