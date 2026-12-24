"""The functions under the bench. Addresses, field names and thresholds only."""
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub
import hulls
import math, struct
import unicorn.x86_const as ux


def vector(m, at):
    return struct.unpack('<3I', m.uc.mem_read(at, 12))


CASES = []
OWNER_OF_HIT = 0x12B0E90


def case(*a, **k):
    CASES.append(Case(*a, **k))


# The trace itself (0x00c10f70) is answered: what counts is what each side asks of the world, and what it does with a hit.
def blocking_trace(m, this, args):
    _, end, start, extent, flags, source, light = args
    given = m.log['values']
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(vector(m, at)):
            m.log[f'trace.{name}+{4 * k}'] = v
    m.log['trace.flags'] = flags
    # Whatever the direction, the PC gives no choice of contacts, and returns "blocked" for any hit it is handed.
    m.log['trace.any_contact'] = 1
    if source != m.objects['pawn'] or light:
        raise BenchFailure('the trace has another source')
    if given['new_chunk']:
        m.set_global(0x20186EC, 0x2010)
    if not given['hit']:
        return 0
    at = m.spans_by_label['record']
    m.uc.mem_write(at + 0x28, struct.pack('<I', m.objects['pawn'] if given['component'] else 0))
    return at


def rise(v, r):
    """Mostly straight up, as the check for free headroom asks it."""
    up, side = r.choice((57., 34., 92., -40., 0., r.uniform(1, 120))), r.choice((0., 0., r.uniform(-60, 60)))
    for k, d in enumerate((side, 0., up)):
        v[f'end+{4 * k}'] = bits(real(v[f'start+{4 * k}']) + d)


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def movement_trace(name, note):
    """`name` is also the way our function is called: with the walking cap of our own, or without."""
    case(name, 0x11F97E0, 0x11F9857, 'src/core/me_player.cpp:1579',
         {'self': 'TdMove:TdMove_Walking', 'pawn': 'TdPlayerPawn'},
         [*axes('start', -5000, 5000), *axes('end', -5200, 5200),
          F('radius', 'f', 0, 60, edges=[30], far=False), F('height', 'f', 0, 100, edges=[92, 57.5], far=False),
          F('pawn.bCollideWorld', 'b'), F('hit', 'b'), F('component', 'b'), F('new_chunk', 'b')],
         [(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
         [('trace.flags', 'i'), ('trace.any_contact', 'b'), ('pawn.bCollideWorld', 'b'), ('ret', 'b')],
         title='UTdMove::MovementTraceForBlocking', ret='b', shape=rise, note=note, refs={'self.PawnOwner': 'pawn'},
         args=[f'{n}+{4 * k}' for n in ('end', 'start') for k in range(3)] + ['radius', 'radius', 'height'],
         code=[(0x11F3F40, 0x11F4047)], blocks={'record': 0x4C}, readable=['record'],
         stubs={0xC10F70: Stub('trace', 7, blocking_trace),
                0x11731B0: Stub('free the chunks', 1, lambda m, this, args: 0),
                # Slot 0x134 of the component in the hit gives the actor that owns it. Our pawn stands for the component,
                # so this is the function in that slot of a pawn.
                OWNER_OF_HIT: Stub('owner of the component', 1, lambda m, this, args: this)},
         # The temporary memory (its top and its chunk), the world, the class asked of the owner.
         globals={0x20186E0: 0x1000, 0x20186EC: 0x2000, 0x1FFBCA4: 0x3000, 0x1FFA334: 0x4000},
         scratch={0x20186E0: 4, 0x1F75CE0: 0x4C})


movement_trace('trace_for_blocking', 'known wrong rule (the 30-unit check), the red case of the bench')
movement_trace('trace_for_blocking_plain', 'the same function called with allow_walking_cap=false')

case('average_speed', 0x12BA620, 0x12BA829, 'src/core/me_parkour.cpp:774', {'self': 'TdPawn'},
     [F('duration', 'f', 0, 1.5, edges=[.15]), F('self.ASFilterTime', 'f', .5, 2, far=False),
      F('self.ASPollSlots', 'i', choices=[13]), F('self.ASSlotPointer', 'i', 0, 12, far=False)] +
     [F(f'self.ASTimeData[{n}]', 'f', .01, .2, far=False) for n in range(13)] +
     [F(f'self.ASDistanceData[{n}]', 'f', 0, 120) for n in range(13)],
     [('ret', 'f')], title='ATdPawn::GetAverageSpeed', args=['duration'], ret='f',
     arrays={'self.ASTimeData': 13, 'self.ASDistanceData': 13})


# The arithmetic of the engine.
SINES = 0x2028088
# What 0x0116e630 leaves there: the case below compares it with ours.
SINE_TABLE = struct.pack('<16384f', *(math.sin(i * 2. * math.pi / 16384) for i in range(16384)))
case('sine_table', 0x116E630, 0x116E665, 'src/core/ue_math.h:23', {}, [], [(f'table+{4 * i}', 'f') for i in range(16384)],
     title='the sine table of the engine', this='table', blocks={'table': 65536}, rows=1)
case('vector_to_rot', 0x116E670, 0x116E6CE, 'src/core/ue_math.h:51', {}, axes('v', -1, 1), [(f'rot+{4 * k}', 'i') for k in range(3)],
     title='FVector::Rotation', this='v', blocks={'v': 12, 'rot': 12}, readable=['v'], args=['&rot'], host_args=[])

# The pawn.
case('velocity_variables', 0x12B0B20, 0x12B0C99, 'src/core/me_player.cpp:264', {'self': 'TdPawn'}, axes('self.Velocity', -2000, 2000),
     [(f'self.VelocityMagnitude{d}', 'f') for d in ('', '2D')] + [(f'self.VelocityDir{d}+{4 * k}', 'f') for d in ('', '2D') for k in range(3)],
     title='ATdPawn::UpdateVelocityVariables', host='native:UpdateVelocityVariables')

case('regenerate_health', 0x12B18F0, 0x12B1A33, 'src/core/me_player.cpp:235', {'self': 'TdPawn'},
     [F('dt', 'f', .001, .1), F('self.TimeSinceLastDamage', 'f', 0, 20), F('self.TimeSinceLastTaserDamage', 'f', 0, 20),
      F('self.RegenerateDelay', 'f', 0, 10), F('self.TaserRegenerateDelay', 'f', 0, 10),
      F('self.Health', 'i', 0, 100, edges=[0, 100]), F('self.MaxHealth', 'i', choices=[100, 99, 50, 1]),
      F('self.HealthFrac', 'f', 0, 1), F('self.RegenerateHealthPerSecond', 'f', 0, 100),
      F('self.StunDamageLevel', 'f', 0, 100), F('self.RegenerateFromStunPerSecond', 'f', 0, 50),
      F('self.TaserDamageLevel', 'f', 0, 100), F('self.RegenerateFromTaserPerSecond', 'f', 0, 50)],
     [(f'self.{k}', 'f') for k in ('TimeSinceLastDamage', 'TimeSinceLastTaserDamage', 'HealthFrac', 'StunDamageLevel', 'TaserDamageLevel')] +
     [('self.Health', 'i')],
     title='ATdPawn::RegenerateHealth', args=['dt'], host='native:RegenerateHealth')

SPEEDS = [F('self.ASFilterTime', 'f', .5, 2, far=False), F('self.ASPollSlots', 'i', choices=[13]), F('self.ASSlotPointer', 'i', 0, 12, far=False)] + \
    [F(f'self.ASTimeData[{n}]', 'f', .01, .2, far=False) for n in range(13)] + [F(f'self.ASDistanceData[{n}]', 'f', 0, 120, far=False) for n in range(13)]
case('update_leaning', 0x1236220, 0x12362E0, 'src/core/me_sp01.cpp:232', {'self': 'TdBotPawn'},
     [F('dt', 'f', .001, .1, far=False), F('self.OldYaw', 'i', -70000, 70000, edges=[32768, -32768]), F('self.Rotation+4', 'i', -70000, 70000),
      F('self.AnimationRunSpeed', 'f', 100, 600, far=False),
      F('self.RotationSpeedForMaxLean', 'f', 1, 200000, far=False)] + SPEEDS,
     [('self.OldYaw', 'i'), ('self.CurveSteepness', 'f')],
     title='ATdBotPawn::UpdateLeaning', args=['dt'], host='native:UpdateLeaning', code=[(0x12BA620, 0x12BA829)],
     arrays={'self.ASTimeData': 13, 'self.ASDistanceData': 13}, near={'self.CurveSteepness': 2e-7},
     note='covers the second copy of average_speed, me_sp01.cpp:198. Ours rounds each step to a float. A time, a run speed or a turn '
          'for the full lean of 0 or less, not in the game, gives no lean in ours and the PC divides')

MOVES = {f'move{n}': 'TdMove:TdMove_Walking' for n in range(3)}
PENALTIES = [F(f'move{n}.AiAimOneShotPenalty', 'f', 0, 300) for n in range(3)]
case('one_shot_penalty', 0x12BA8D0, 0x12BA8F1, 'src/core/me_ai.cpp:349', {'self': 'TdPlayerPawn', **MOVES},
     [F('self.MovementState', 'y', 0, 2), F('self.AIAimOldMovementState', 'y', 0, 3)] + PENALTIES, [('ret', 'f')],
     title='ATdPawn::GetAIAimingOneShotPenalty', ret='f', host='native:GetAIAimingOneShotPenalty', arrays={'self.Moves': 3},
     refs={f'self.Moves[{n}]': f'move{n}' for n in range(3)})

AIM = [F('bot.Enemy', 'r:enemy'), F('bot.EnemyVisible', 'b'), F('bot.Suppression', 'f', -2, 2, edges=[0]),
       F('pawn.FiringRange', 'y', 0, 3), F('enemy.MovementState', 'y', 0, 2), F('enemy.AIAimOldMovementState', 'y', 0, 2),
       *axes('enemy.Velocity', -700, 700, edges=[200]), *axes('enemy.Location', -5000, 5000), *axes('pawn.Location', -5000, 5000)] + \
    PENALTIES + [F(f'move{n}.AiAimPenalty', 'f', 0, 2) for n in range(3)] + \
    [F(f'self.ImprovementRate_{k}', 'f', 0, 500) for k in ('Far', 'Medium', 'Near')] + \
    [F(f'self.Move{k}Multiplier', 'f', 0, 2) for k in ('Sideways', 'Away', 'Toward')] + \
    [F('self.ImprovementRate', 'f', 0, 500), F('self.OverriddenImprovementRate', 'f', choices=[0, bits(-1.), bits(50.), bits(.5)])]
case('update_dispersion', 0x12537F0, 0x1253992, 'src/core/me_ai.cpp:396',
     {'self': 'TdAimBot', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'enemy': 'TdPlayerPawn', 'template': 'AITemplate', **MOVES},
     [F('dt', 'f', .001, .1)] + AIM + [F(f'self.{k}', 'f', a, b) for k, a, b in (
         ('BaseDispersion', 0, 500), ('MinDispersion', 0, 50), ('MaxDispersion', 50, 500), ('BaseOffset', 0, 500), ('MinOffset', 0, 50),
         ('BaseYOffset', 0, 500), ('MinYOffset', 0, 50), ('MaxYOffset', 50, 500))] + axes('template.HorizontalOffset_Max', 50, 500),
     [(f'self.{k}', 'f') for k in ('BaseDispersion', 'BaseOffset', 'BaseYOffset')],
     ignored={'self.ImprovementRate': 'compared in improvement_rate; with a rate of Kismet the PC keeps a product there that nothing reads'}, title='UTdAimBot::UpdateDispersion', args=['dt'], host='native:UpdateDispersion', outer={'self': 'bot'},
     refs={'bot.myPawn': 'pawn', 'bot.Pawn': 'pawn', 'bot.myEnemy': 'enemy', 'bot.myTemplate': 'template',
           **{f'enemy.Moves[{n}]': f'move{n}' for n in range(3)}}, arrays={'enemy.Moves': 3},
     code=[(0x1252610, 0x1252977), (0x12BA8B0, 0x12BA8C4), (0x12BA8D0, 0x12BA8F1), (0x1233480, 0x1233487), (0x11E7F90, 0x11E7FA5)])
case('improvement_rate', 0x1252610, 0x1252977, 'src/core/me_ai.cpp:371',
     {'self': 'TdAimBot', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'enemy': 'TdPlayerPawn', **MOVES}, [F('bot.Enemy', 'r:enemy', choices=[1])] + AIM[1:],
     [('ret', 'f'), ('self.ImprovementRate', 'f')], title='UTdAimBot::GetImprovementRate', ret='f', host='native:GetImprovementRate', outer={'self': 'bot'},
     refs={'bot.myPawn': 'pawn', 'bot.Pawn': 'pawn', 'bot.myEnemy': 'enemy', **{f'enemy.Moves[{n}]': f'move{n}' for n in range(3)}}, arrays={'enemy.Moves': 3},
     code=[(0x12BA8B0, 0x12BA8C4), (0x1233480, 0x1233487)])

# The moves.
NAME = {0x1000: 'OnMoveTimer', 0x1001: 'CeaseFire'}


def find_event(m, this, args):
    if args[0] not in NAME or args[1]:
        raise BenchFailure(f'looks for the script function {args[0]:x}, {args[1]}')
    return args[0]


def fire_event(m, this, args):
    key = 'event.' + NAME[args[0]]
    m.log[key] = m.log.get(key, 0) + 1


EVENTS = {0x11090D0: Stub('find a script function', 3, find_event), 0x114AB80: Stub('run a script function', 3, fire_event)}
case('move_timer', 0x11F2CF0, 0x11F2D61, 'src/core/me_parkour.cpp:1756', {'self': 'TdMove:TdMove_Walking'},
     [F('dt', 'f', .001, .1), F('self.Timer', 'f', -.1, 2), F('self.MoveActiveTime', 'f', 0, 60)],
     [('self.Timer', 'f'), ('self.MoveActiveTime', 'f'), ('event.OnMoveTimer', 'i')], title='UTdMove::vf_11C, the timer of a move',
     args=['dt'], stubs=EVENTS, globals={0x2055704: 0x1000, 0x2055708: 0})

case('swan_neck', 0x11B3A00, 0x11B3A57, 'src/core/me_player.cpp:606', {'self': 'TdSwanNeck'},
     [*axes('self.Translation', -40, 40), F('frame+0', 'i', -16384, 16384), F('frame+4', 'i', -40000, 40000), F('frame+8', 'i', -500, 500)],
     [(f'ret+{4 * k}', 'f') for k in range(3)], title='UTdSwanNeck::GetSwanNeckPos', args=['&ret', 'frame+0', 'frame+4', 'frame+8'],
     blocks={'ret': 12}, host='native:GetSwanNeckPos', code=[(0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE})

# The collision of the engine: the box branch of the check of one hull. All of it is in the space of the hull.
SHAPES = [(f'{name}+{4 * k}', 'f') for name, most in zip(('points', 'faces', 'edges'), hulls.MOST) for k in range(3 * most)]
SHAPES += [(f'planes+{4 * k}', 'f') for k in range(3 * hulls.MOST[0])]
case('box_hull', 0xDD2000, 0xDD2F50, 'src/core/hull_check.cpp:box_hull_check', {},
     [F(k, 'i', choices=[0]) for k in ('hull+4', 'hull+16', 'hull+52', 'hull+40')] + [F(k, 'i', choices=[1]) for k in ('hull+28', 'hull+64')] +
     [F(k, t, choices=[0]) for k, t in SHAPES + [(f'{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
      [(f'axes+{16 * a + 4 * k}', 'f') for a in range(3) for k in range(3)] + [('hit+32', 'f')]],
     [('ret', 'b'), ('hit+32', 'f'), *[(f'hit+{k}', 'f') for k in (20, 24, 28)], ('hit+68', 'i'), ('hit+72', 'i')],
     title='FKConvexElem::LineCheck', this='hull', args=['&hit', '&axes', '&end', '&start', '&extent'], ret='b', shape=hulls.sweep,
     blocks={'hull': 0x64, 'points': 12 * hulls.MOST[0], 'faces': 12 * hulls.MOST[1], 'edges': 12 * hulls.MOST[2], 'planes': 12 * hulls.MOST[0], 'hit': 0x4C, 'axes': 0x40,
             'start': 12, 'end': 12, 'extent': 12},
     refs={'hull+0': 'points', 'hull+12': 'planes', 'hull+48': 'faces', 'hull+36': 'edges'}, readable=['axes'],
     code=[(0xDD1BD0, 0xDD1EBB), (0xDD1EC0, 0xDD1FF4), (0xB516F0, 0xB5172E)], scratch={0x1FFD1C8: 16},
     near={**{f'hit+{k}': 1e-6 for k in (20, 24, 28)}, 'hit+32': 0.},
     note='the branch of a box; an extent of zero is another check. A unit normal has other last bits: the PC starts it from rsqrtss')

# The functions that call nothing, or nearly.
case('walking_state', 0x12B1660, 0x12B1729, 'src/core/me_player.cpp:842', {'self': 'TdPlayerPawn', 'weapon': 'TdWeapon'},
     [F('self.OverrideWalkingState', 'y', 0, 6, choices=[0, 1, 2, 3, 4, 5, 6, 6, 6, 6, 6]), *axes('self.Velocity', -600, 600),
      F('self.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 2),
      *[F(f'self.{k}Velocity', 'f', a, b) for k, a, b in (('Sneak', 5, 5), ('Walk', 50, 50), ('Jog', 200, 260), ('Run', 400, 400), ('Sprint', 500, 700))]],
     [('self.CurrentWalkingState', 'y')], title='ATdPawn::UpdateWalkingState', host='native:UpdateWalkingState')
case('bot_walking_state', 0x1236450, 0x12364CB, 'src/core/me_sp01.cpp:115', {'self': 'TdBotPawn', 'weapon': 'TdWeapon'},
     [F('self.OverrideWalkingState', 'y', 0, 6, choices=[0, 1, 2, 3, 4, 5, 6, 6, 6, 6, 6]), F('self.VelocityMagnitude', 'f', 0, 700, edges=[.1]),
      F('self.AnimationWalkSpeed', 'f', 100, 300), F('self.bIsAccelerating', 'b'), F('self.bIsWalking', 'b')],
     [('self.CurrentWalkingState', 'y')], title='ATdBotPawn::UpdateWalkingState', host='native:UpdateWalkingState')
case('is_in_move', 0x12B1730, 0x12B1742, 'src/core/me_player.cpp:109', {'self': 'TdPlayerPawn'},
     [F('move', 'y', 0, 8), F('self.MovementState', 'y', 0, 8)], [('ret', 'b')], title='ATdPawn::IsInMove', args=['move'], ret='b',
     host='native:IsInMove')
FOCUS = [F('self.CurrentFocus', 'y', 0, 5)]
case('has_focus', 0x1239820, 0x1239838, 'src/core/me_sp01.cpp:464', {'self': 'TdFocusHandler'}, FOCUS, [('ret', 'b')],
     title='UTdFocusHandler::HasFocus', ret='b', host='native:HasFocus')
case('focus_location', 0x1239A40, 0x1239ADD, 'src/core/me_sp01.cpp:469',
     {'self': 'TdFocusHandler', 'actor': 'TdPlayerPawn', 'bot': 'TdAIController', 'player': 'TdPlayerPawn'},
     FOCUS + axes('self.FocusPoint', -9000, 9000) + [F('self.FocusedActor', 'r:actor'), F('self.myOwner', 'r:bot'), F('bot.Player', 'r:player')] +
     axes('actor.Location', -9000, 9000) + axes('player.FocusLocation', -9000, 9000),
     [(f'ret+{4 * k}', 'f') for k in range(3)], title='UTdFocusHandler::GetFocusLocation', args=['&ret'], blocks={'ret': 12}, host_args=[],
     host='native:GetFocusLocation')
case('aim_penalty', 0x12BA8B0, 0x12BA8C4, 'src/core/me_ai.cpp:342', {'self': 'TdPlayerPawn', **MOVES},
     [F('self.MovementState', 'y', 0, 2)] + [F(f'move{n}.AiAimPenalty', 'f', 0, 300) for n in range(3)], [('ret', 'f')],
     title='ATdPawn::GetAIAimingPenalty', ret='f', host='native:GetAIAimingPenalty', arrays={'self.Moves': 3},
     refs={f'self.Moves[{n}]': f'move{n}' for n in range(3)})
case('target_mesh_z', 0x12B1610, 0x12B1654, 'src/core/me_parkour.cpp:249',
     {'self': 'TdPlayerPawn', 'first': 'TdSkeletalMeshComponent', 'third': 'TdSkeletalMeshComponent'},
     [F('z', 'f', -100, 100), F('force', 'b'), F('self.Mesh1p', 'r:first', choices=[1]), F('self.Mesh3p', 'r:third'),
      F('first.Translation+8', 'f', -120, 120), F('third.Translation+8', 'f', -120, 120)],
     [('self.TargetMeshTranslationZ', 'f'), ('first.Translation+8', 'f'), ('third.Translation+8', 'f')],
     title='ATdPawn::SetTargetMeshZ', args=['z', 'force'], host='native:SetTargetMeshZ', code=[(0x12BA240, 0x12BA2D2)])
NODES = {f'node{n}': 'NavigationPoint' for n in range(3)}
for count in (0, 3):
    case(f'route_distance_{count}', 0x11E9550, 0x11E970B, 'src/core/me_path.cpp:648',
         {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'goal': 'NavigationPoint', **(NODES if count else {})},
         axes('pawn.Location', -5000, 5000, far=False) + axes('goal.Location', -5000, 5000, far=False) + [F('self.MoveGoal', 'r:goal'), F('self.bCurrentRouteContainsMoves', 'b')] +
         [F(f'self.MovePoint+{4 * k}', 'f', choices=[0, 0, bits(1.), bits(-731.25), bits(2212.5)]) for k in range(3)] +
         [x for n in range(count) for x in axes(f'node{n}.Location', -5000, 5000, far=False) + [F(f'node{n}.bIsSpecialMove', 'b')]],
         [('ret', 'f'), ('self.bCurrentRouteContainsMoves', 'b')], near={'ret': .01}, title='ATdAIController::CurrentRouteDist', ret='f', host='route_distance',
         arrays={'self.RouteCache': count}, refs={'self.Pawn': 'pawn', **{f'self.RouteCache[{n}]': f'node{n}' for n in range(count)}})
case('move_flags', 0x1232680, 0x12326B5, 'src/core/me_path_fields.h:217', {'self': 'TdBotPawn'},
     [F(f'self.{k}', 'b') for k in ('bCanWalk', 'bCanFly', 'bCanSwim', 'bCanDoTakedownMoves')], [('ret', 'i')], title='ATdBotPawn::calcMoveFlags', ret='i')


# The cost of a link for a guard: with the terms of the class alone, then with the terms of his orders.
def ways(v, r):
    """Heights around the limit of 200, a pawn and a goal on the floors of the link."""
    for a in ('from', 'to', 'before', 'pawn'):
        for k in (0, 4):
            v[f'{a}.Location+{k}'] = bits(r.uniform(-3000, 3000))
    floors = [0., 0., 150., 199., 200., 201., 420., -300., r.uniform(-600, 600)]
    for key in ('from.Location+8', 'to.Location+8', 'pawn.Location+8', 'bot.PathfindingGoalPos+8'):
        v[key] = bits(r.choice(floors))
    if r.random() < .7:
        v['from.Location+8'] = v['pawn.Location+8']


def zero(m, this, args):
    return 0


def path_cast(name, *labels):
    """The engine asks if an object is of a class: yes for the objects of these labels."""
    def answer(m, this, args):
        at, = struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))
        return at if at in [m.objects[x] for x in labels] else 0
    return Stub(f'is a {name}', 0, answer)


def facing(m, this, args):
    pitch, yaw = struct.unpack('<2i', m.uc.mem_read(this, 8))
    a, b = pitch * math.pi / 32768, yaw * math.pi / 32768
    m.uc.mem_write(args[0], struct.pack('<3f', math.cos(a) * math.cos(b), math.cos(a) * math.sin(b), math.sin(a)))
    return args[0]


def orders(v, r):
    ways(v, r)
    for k in (0, 4):
        v[f'manager.LastSeenLocation+{k}'] = bits(real(v[f'to.Location+{k}']) + r.uniform(-1100, 1100))


ROUTE = {'spec': 'TdReachSpec', 'from': 'NavigationPoint', 'to': 'TdMoveNode', 'before': 'NavigationPoint', 'pawn': 'TdBotPawn',
         'bot': 'TdAIController'}
ROUTE_CASTS = {0x11EB900: path_cast('TdMoveNode', 'to'), 0xEBB600: path_cast('CoverSlotMarker'), 0x11F3660: path_cast('TdBotPawn', 'pawn'),
               0x11F1CE0: path_cast('TdAIController', 'bot', 'peer0', 'peer1')}
# Fields that decide if the link is open at all: open here, and closed by the flag of the node alone.
OPEN = [F('spec.CollisionRadius', 'i', choices=[200]), F('spec.CollisionHeight', 'i', choices=[300]), F('spec.MaxLandingVelocity', 'i', choices=[0]),
        F('to.bBlocked', 'b', choices=[0] * 9 + [1]), F('to.bBlockedForVehicles', 'b', choices=[0]), F('pawn.bCanDoTakedownMoves', 'b', choices=[1]),
        F('spec.BlockedBy', 'r:pawn', choices=[0]), F('to.bDeleteMe', 'b', choices=[0]),
        F('bot.PathLimits', 'r:pawn', choices=[0])]
OWN_COST = [F('spec.Distance', 'i', 50, 3000, far=False), F('spec.CostFor90DegTurn', 'i', choices=[0, 500, 1000]), F('spec.CostForHeightDiff', 'i', choices=[2000]),
            F('spec.CostForJumpSpecs', 'i', choices=[1000]), F('spec.reachFlags', 'i', choices=[0, 8]), F('to.Cost', 'i', 0, 900, far=False),
            F('to.SpecialMoveCost', 'i', 0, 700, far=False), F('from.previousPath', 'r:before'), *axes('bot.PathfindingGoalPos', -3000, 3000),
            *[x for a in ('from', 'to', 'before', 'pawn') for x in axes(f'{a}.Location', -3000, 3000)]]
ROUTE_REFS = {'spec.Start': 'from', 'spec.End': 'to', 'pawn.Controller': 'bot', 'pawn.myController': 'bot'}
case('path_cost_own', 0x1242770, 0x1242AB5, 'src/core/me_path.cpp:188', ROUTE, OPEN + OWN_COST, [('ret', 'i')], title='UTdReachSpec::GetDefaultCostFor',
     host='path_cost', this='spec', args=['&pawn'], host_args=[], ret='i', refs=ROUTE_REFS, code=[(0xF9F910, 0xF9FAED)], stubs=ROUTE_CASTS, shape=ways)
case('path_cost', 0x123CFF0, 0x123D566, 'src/core/me_path.cpp:188',
     {**ROUTE, 'peer0': 'TdAIController', 'peer1': 'TdAIController', 'enemy': 'TdPlayerPawn', 'manager': 'TdAIManager', 'player': 'NavigationPoint'},
     [F(x.key, x.kind, choices=[0]) if x.key == 'to.bBlocked' else x for x in OPEN] + OWN_COST +
     [F('spec.CostForDirectionSwitch', 'i', choices=[800]), F('spec.UsageCost', 'f', choices=[bits(.5), bits(2.)]), F('spec.ExposureDistanceLimit', 'f', 1000, 3000),
      F('pawn.Anchor', 'r:from'), F('pawn.AnimationWalkSpeed', 'f', 100, 200), F('pawn.VelocityMagnitude2D', 'f', 0, 500),
      F('pawn.Rotation', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535),
      F('bot.bUseSaferPaths', 'b'), F('bot.bAvoidPopulatedPaths', 'b'), F('bot.Enemy', 'r:enemy'), F('bot.EnemyDistance', 'f', 0, 3000, edges=[800]),
      F('bot.EnemyDistance2d', 'f', 0, 3000, edges=[800]), F('bot.PopulatedPathsCost', 'f', choices=[0, bits(.5), bits(3.)]),
      F('bot.MoveGoal', 'r:to'), F('from.UsageCount', 'i', choices=[2]),
      F('peer0.EnemyDistance2d', 'f', 0, 3000), F('peer1.EnemyDistance2d', 'f', 0, 3000),
      *axes('manager.LastSeenLocation', -3000, 3000), F('manager.PlayerNavigationPoint', 'r:player')],
     [('ret', 'i')], title='UTdReachSpec::CostFor', this='spec', args=['&pawn'], host_args=[], ret='i',
     refs={**ROUTE_REFS, 'bot.AIManager': 'manager', 'from.Users[0]': 'peer0', 'from.Users[1]': 'peer1', 'to.CanSeeMePoints[0]': 'player'},
     arrays={'from.Users': 2, 'to.CanSeeMePoints': 1, 'bot.OldPath': 0},
     code=[(0x1242770, 0x1242AB5), (0xF9F910, 0xF9FAED), (0xEAA4A0, 0xEAA4A7), (0xEB9DB0, 0xEB9DE6)],
     stubs={**ROUTE_CASTS, 0x1172060: Stub('facing', 1, facing)}, shape=orders)


case('breath', 0x12B5E30, 0x12B5EA5, 'src/core/audio_runtime.cpp:3492',
     {'self': 'TdPlayerPawn', 'notify': 'TdAnimNotify_CharacterSound', 'controller': 'TdPlayerController', 'cue': 'SoundCue'},
     [F('notify.TriggerType', 'y', 0, 8), F('trigger', 'i', choices=[0]), F('self.NoOfBreathingSounds', 'y', 0, 6), F('self.bDisableCharacterSounds', 'b', choices=[0, 0, 0, 1]),
      F('self.bCharacterInhaling', 'b'), F('self.bAlternateSound', 'b'), F('self.bDeleteMe', 'b', choices=[0])],
     [('self.bCharacterInhaling', 'b'), ('self.bAlternateSound', 'b')], title='ATdPawn::vf_48C (breath in or out)', args=['trigger', 1], host_args=[],
     refs={'self.Controller': 'controller', **{f'self.CharacterSoundCues[{n}]': 'cue' for n in range(16)}}, arrays={'self.CharacterSoundCues': 16}, shape=lambda v, r: v.update(trigger=v['notify.TriggerType']),
     note='the cue itself is not compared: the library has no mixer here')


for name, cls, at, end in (('mobility_player', 'TdPlayerPawn', 0x12B4870, 0x12B48B4), ('mobility', 'TdBotPawn', 0x12B3000, 0x12B3044)):
    case(name, at, end, 'src/core/me_player.cpp:225', {'self': cls}, [F('self.TaserDamageLevel', 'f', 0, 120, edges=[0, 100])], [('ret', 'f')],
         title=f'{cls}.GetMobilityMultiplier', ret='f', host='native:GetMobilityMultiplier')
case('combat_distance', 0x11E7E60, 0x11E7E6B, 'src/core/me_player.cpp:1511', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'weapon': 'TdWeapon'},
     [F('pawn.bUseTemporaryCombatRange', 'b'), F('pawn.TemporaryCombatRange', 'f', 0, 5000), F('pawn.bForceCombatRange_Max', 'b'),
      F('pawn.ForcedCombatRange_Max', 'f', 0, 5000), F('pawn.MyWeapon', 'r:weapon'), F('pawn.Weapon', 'r:weapon', choices=[0]), F('pawn.bChaseAI', 'b'),
      F('weapon.CombatRange_Max', 'f', 0, 5000), F('weapon.CombatRange_Max_CHASE', 'f', 0, 5000)], [('ret', 'f')], title='ATdAIController::GetCombatDistance',
     ret='f', host='native:GetCombatDistance', refs={'self.myPawn': 'pawn', 'weapon.Owner': 'pawn'}, code=[(0x12362E0, 0x123633D), (0x120C890, 0x120C8BC)],
     stubs={0x11F3660: path_cast('TdBotPawn', 'pawn')}, note='a pawn with a Weapon and no MyWeapon is left out')

ANCHORS = {'self': 'TdBotPawn', 'old': 'NavigationPoint', 'node': 'NavigationPoint', 'other': 'TdBotPawn'}
case('set_anchor', 0x1232810, 0x123282D, 'src/core/me_navigation.cpp:242', ANCHORS,
     [F('now', 'f', choices=[0]), F('self.Controller', 'r:other', choices=[0]), F('node.NetworkID', 'i', -1, 9), F('self.Anchor', 'r:old'), F('old.AnchoredPawn', 'r:self')],
     [('self.LastAnchorNetworkId', 'i'), ('self.LastAnchor', 'r:node'), ('self.LastValidAnchorTime', 'f'), ('node.AnchoredPawn', 'r:self'),
      ('old.AnchoredPawn', 'r:self'), ('old.LastAnchoredPawnTime', 'f'), ('self.Anchor', 'r:old')], title='ATdBotPawn::SetAnchor', args=['&node'],
     host='set_anchor', host_args=[], code=[(0xF2E0D0, 0xF2E159)], stubs={0xB83190: Stub('time', 0, lambda m, this, args: real(m.log['values']['now']), 'f')},
     globals={0x1FFBCA4: 0}, note='the pawn has no controller, the clock is at 0')
CROUCH = [F('animation.AnimationState', 'y', 0, 3), F('self.myAnimationController', 'r:animation', choices=[1])]
CROUCHING = dict(refs={'animation.AiPawn': 'self'}, stubs={0x12B1760: Stub('no custom animation', 1, zero)})
case('crouching', 0x1232F80, 0x1232FB4, 'src/core/me_sp01.cpp:2283', {'self': 'TdBotPawn', 'animation': 'TdAIAnimationController'}, CROUCH, [('ret', 'b')],
     title='ATdBotPawn::IsCrouching', ret='b', host='native:IsCrouching', code=[(0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA)], **CROUCHING)
case('viewpoint', 0x12333A0, 0x123345F, 'src/core/me_sp01.cpp:600', {'self': 'TdBotPawn', 'bot': 'TdAIController', 'animation': 'TdAIAnimationController'},
     [*axes('self.Location', -9000, 9000), F('crouched', 'b'), F('self.myController', 'r:bot'), F('bot.IsInCover', 'b', choices=[0]), *CROUCH],
     [(f'ret+{4 * k}', 'f') for k in range(3)], title='ATdBotPawn::GetViewpointLocation', args=['&ret', 'crouched'], blocks={'ret': 12}, host_args=['crouched'],
     host='native:GetViewpointLocation', code=[(0x1232F80, 0x1232FB4), (0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA)], note='out of cover, no custom animation',
     **CROUCHING)


# The eyes and the gun of a guard.
def logged(name, answer=None):
    """A script function, called: counted, and answered from the input `answer`."""
    def run(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        return m.log['values'][answer] if answer else 0
    return Stub(name, 0, run)


for name, at, field in (('min_keep_firing', 0x120C830, 'MinKeepFiringTime'), ('max_keep_firing', 0x120C860, 'MaxKeepFiringTime')):
    case(name, at, at + 0x2C, 'src/core/me_ai.cpp:188', {'self': 'TdWeapon', 'pawn': 'TdBotPawn'},
         [F('pawn.bChaseAI', 'b'), F(f'self.{field}', 'f', 0, 9), F(f'self.{field}_CHASE', 'f', 0, 9), F('self.Owner', 'r:pawn')], [('ret', 'f')],
         title=f'ATdWeapon::Get{field}', ret='f', host=f'native:Get{field}', stubs={0x11F3660: path_cast('TdBotPawn', 'pawn')})
case('max_offset', 0x12525C0, 0x125260B, 'src/core/me_ai.cpp:327', {'self': 'TdAimBot', 'bot': 'TdAIController', 'pawn': 'TdBotPawn', 'template': 'AITemplate'},
     [F('pawn.FiringRange', 'y', 0, 3)] + axes('template.HorizontalOffset_Max', 0, 900), [('ret', 'f')], title='UTdAimBotBase::GetMaxOffset', ret='f',
     host='native:GetMaxOffset', outer={'self': 'bot'}, refs={'bot.myPawn': 'pawn', 'bot.myTemplate': 'template'}, code=[(0x1233480, 0x1233487)])
PEERS = {f'bot{n}': 'TdAIController' for n in range(5)}
case('closest_friend', 0x11EAD00, 0x11EAF2F, 'src/core/me_ai.cpp:49',
     {'self': 'TdAIController', 'manager': 'TdAIManager', 'pawn': 'TdBotPawn', **PEERS, **{f'pawn{n}': 'TdBotPawn' for n in range(5)}},
     [F('self.Pawn', 'r:pawn', choices=[1] * 9 + [0]), *[x for n in ('', *range(5)) for x in axes(f'pawn{n}.Location', -5000, 5000)]] +
     [F(f'bot{n}.Pawn', f'r:pawn{n}') for n in range(5)], [('ret', 'b')] + [(f'ret=bot{n}', 'b') for n in range(5)], title='ATdAIController::ClosestFriend', ret='i',
     host='native:ClosestFriend', arrays={'manager.AIControllers': 6},
     refs={'self.AIManager': 'manager', 'manager.AIControllers[2]': 'self', **{f'manager.AIControllers[{k}]': f'bot{n}' for n, k in enumerate((0, 1, 3, 4, 5))}})
SIGHT = [F('self.EnemyVisible', 'b'), F('self.FireWeapon', 'b'), F('self.WantedFocus', 'y', 0, 4, choices=[2, 2, 2, 0, 1, 3]), F('self.IsInCover', 'b'),
         F('self.EnemyNotVisibleTimeStamp', 'f', -4, .5), F('template.SuppressionTime', 'f', 0, 6), F('latent', 'i', choices=[0, 501, 503, 7]),
         F('pawn.CurrentWalkingState', 'y', 0, 5), F('info.TimeSeconds', 'f', choices=[0]), *axes('self.LastActuallySeenLocation', -3000, 3000, edges=[0])]
GUARD = {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'template': 'AITemplate', 'info': 'WorldInfo'}
GUARD_REFS = {'self.myPawn': 'pawn', 'self.Pawn': 'pawn', 'self.myTemplate': 'template', 'self.WorldInfo': 'info'}
LATENT = {0xFA3780: Stub('InLatentExecution', 1, lambda m, this, args: int(args[0] == m.log['values']['latent']))}


def nowhere(v, r):
    if r.random() < .1:
        for k in (0, 4, 8):
            v[f'self.LastActuallySeenLocation+{k}'] = 0
    if r.random() < .5:
        v.update({'self.EnemyVisible': 0, 'self.FireWeapon': 1, 'self.WantedFocus': 2, 'self.IsInCover': 0})


case('suppression', 0x11E9F80, 0x11EA062, 'src/core/me_ai.cpp:256', GUARD, SIGHT, [('ret', 'b')], title='ATdAIController::OkToLaySuppressionFire', ret='b',
     host='suppression', host_args=[], refs=GUARD_REFS, stubs=LATENT, shape=nowhere, note='the clock of the level is at 0')
case('fire_condition', 0x11EA200, 0x11EA642, 'src/core/me_ai.cpp:474', {**GUARD, 'weapon': 'TdWeapon', 'manager': 'TdAIManager', 'animation': 'TdAIAnimationController'},
     SIGHT + axes('pawn.Location', -3000, 3000) + [F('pawn.Rotation', 'i', choices=[0]), F('pawn.Rotation+4', 'i', -32768, 32767),
      F('self.bForceFire', 'b', choices=[0] * 7 + [1]), F('template.CanUseSuppressionFire', 'b'), F('template.CosHalfAttackAngle', 'f', 0, 1), F('self.EnemyDot', 'f', -1, 1),
      F('pawn.Weapon', 'r:weapon', choices=[1, 1, 1, 0]), F('weapon.WeaponRange', 'f', 500, 9000), F('self.EnemyDistance', 'f', 0, 6000), F('self.KeepFiringTime', 'f', 0, 4),
      F('self.CheckedBlockingPawnTimeStamp', 'f', -1.5, 0), F('self.BlockingPawn', 'r:pawn'), F('pawn.bCanFire', 'b'), F('pawn.bWantsToFire', 'b'),
      F('animation.AnimationState', 'y', 0, 2), F('self.bFirstShot', 'b'), F('answer.AllowFire', 'i', choices=[0, 1, 1]),
      *[F(f'self.{k}', 'b') for k in ('bIsOkToFire', 'bCanFireFromHere', 'bIsWithinAttackAngle', 'bHasLineOfFire', 'bIsWithinFiringDistance')]],
     [(f'self.{k}', 'b') for k in ('bFirstShot', 'bIsOkToFire', 'bCanFireFromHere', 'bIsWithinAttackAngle', 'bHasLineOfFire', 'bIsWithinFiringDistance')] +
     [('self.BlockingPawn', 'r:pawn'), ('self.CheckedBlockingPawnTimeStamp', 'f')] + [(f'event.{k}', 'i') for k in ('AllowFire', 'FireWhenReady', 'CeaseFire')],
     title='ATdAIController::CheckFireCondition', host='fire_condition', host_args=[], refs={**GUARD_REFS, 'self.AIManager': 'manager', 'pawn.myAnimationController': 'animation',
     'animation.AiPawn': 'pawn', 'manager.AIControllers[0]': 'self', 'manager.WorldInfo': 'info'}, arrays={'manager.AIControllers': 1}, shape=nowhere,
     code=[(0x11E9F80, 0x11EA062), (0x11E7F60, 0x11E7F88), (0x120CF90, 0x120CF9D), (0x120D170, 0x120D1CA), (0x1246E00, 0x12474AE)],
     stubs={**LATENT, 0x1172060: Stub('facing', 1, facing), 0x12B1760: Stub('no custom animation', 1, zero), 0x11E7850: logged('AllowFire', 'answer.AllowFire'),
            0x11E7770: logged('FireWhenReady'), **EVENTS, 0xB8E5D0: Stub('run a script function', 3, fire_event)}, globals={0x20554D8: 0x1001, 0x20554DC: 0}, note='alone in his squad; the clock of the level is at 0')


def sight_ray(m, this, args):
    result, source, end, start, flags, extent, light = args
    n = m.log['rays'] = m.log.get('rays', 0) + 1
    for k, x in enumerate((*vector(m, start), *vector(m, end))):
        m.log[f'ray{n - 1}+{4 * k}'] = x
    m.log['flags'] = flags
    if source != m.objects['self'] or light or any(vector(m, extent)):
        raise BenchFailure('another kind of ray')
    m.uc.mem_write(result + 4, struct.pack('<I', m.objects['wall'] if m.log['values'][f'wall{n - 1}'] else 0))
    return 0


def body_box(m, this, args):
    h = real(m.log['values']['cylinder.CollisionHeight'])
    m.uc.mem_write(args[0], struct.pack('<6f', -30, -30, -h, 30, 30, h))
    return args[0]


def seen_from(v, r):
    d = r.choice((30, 60, 300, 1500, 2100, 6000))
    for k in range(3):
        at = real(v[f'player.Location+{4 * k}'])
        v[f'from+{4 * k}'] = bits(at + r.uniform(-d, d) / 1.6)
        v[f'manager.PlayerViewpointLocation+{4 * k}'] = bits(at + r.uniform(-20, 20))


def in_line(v, r):
    """Colleagues close to the line of the shot, before and behind him."""
    a, b = r.uniform(-math.pi, math.pi), r.uniform(-.6, .6)
    d = (math.cos(a) * math.cos(b), math.sin(a) * math.cos(b), math.sin(b))
    for k in range(3):
        v[f'self.EnemyDir+{4 * k}'] = bits(d[k])
    eye = 'pawn.ViewPointLocation_Crouching' if v['crouch'] else 'pawn.ViewPointLocation'
    for k in range(3):
        v[f'pawn.Location+{4 * k}'] = bits(real(v[f'{eye}+{4 * k}']) - (50 if k == 2 else 0))
    for n in range(2):
        t, side = r.uniform(-200, 2500), r.choice((20, 60, 120, 400))
        for k in range(3):
            at = real(v[f'{eye}+{4 * k}']) + t * d[k] + r.uniform(-side, side) + (25 if k == 2 else 0)
            v[f'pawn{n}.ViewPointLocation+{4 * k}'] = bits(at)
            v[f'pawn{n}.Location+{4 * k}'] = bits(at - (50 if k == 2 else 0))


for name, me, other in (('blocking_pawn', 'TdAIController', 'TdAIController'), ('blocking_pawn_riot', 'TdAIController', 'TdAI_Riot'), ('blocking_pawn_squad', 'TdAI_Riot', 'TdAI_Riot')):
    case(name, 0x1246E00, 0x12474AE, 'src/core/me_ai.cpp:275',
         {'self': me, 'manager': 'TdAIManager', 'pawn': 'TdBotPawn', 'weapon': 'TdWeapon', 'info': 'WorldInfo', 'bot0': other, 'bot1': 'TdAIController', 'pawn0': 'TdBotPawn', 'pawn1': 'TdBotPawn'},
         [F('crouch', 'b'), F('update', 'b'), F('info.TimeSeconds', 'f', choices=[0]), F('weapon.WeaponRange', 'f', 500, 5000, far=False), F('self.EnemyDistance', 'f', 200, 4000, far=False),
          F('self.CurrentAimDispersion', 'f', 0, 200), F('self.MaxDistFromLineToBlock', 'i', 20, 90), F('self.LineOfFireMoveDir', 'y', 0, 2), *axes('self.EnemyDir', -1, 1),
          *[x for f in ('Location', 'ViewPointLocation', 'ViewPointLocation_Crouching') for x in axes(f'pawn.{f}', -2000, 2000, far=False)],
          *[x for n in range(2) for f in ('Location', 'ViewPointLocation') for x in axes(f'pawn{n}.{f}', -2000, 2000, far=False)],
          *[F(f'pawn{n}.Health', 'i', choices=[100, 100, 100, 0]) for n in range(2)], *[F(f'bot{n}.Pawn', f'r:pawn{n}', choices=[1, 1, 1, 0]) for n in range(2)]],
         [('ret', 'b'), ('ret=pawn0', 'b'), ('ret=pawn1', 'b'), ('self.LineOfFireMoveDir', 'y'), ('self.CheckedBlockingPawnTimeStamp', 'f')], title='ATdAIManager::vf_318, a colleague in the line of fire', this='manager',
         args=['&self', 'crouch', 'update'], ret='b', host='native:manager.GetBlockingPawn', host_args=['&self', 'crouch', 'update'], shape=in_line, arrays={'manager.AIControllers': 3},
         refs={'manager.AIControllers[0]': 'bot0', 'manager.AIControllers[1]': 'self', 'manager.AIControllers[2]': 'bot1', 'manager.WorldInfo': 'info', 'self.Pawn': 'pawn', 'self.myPawn': 'pawn',
               'pawn.Weapon': 'weapon', 'bot0.myPawn': 'pawn0', 'bot1.myPawn': 'pawn1'},
         code=[(0x409400, 0x409426)], stubs={0x1117920: Stub('a name', 3, zero), 0x119D1B0: Stub('the class', 0, zero), 0x119D360: Stub('the class', 0, zero),
                                              0x408930: Stub('is a riot policeman', 1, lambda m, this, args, riot=(me, other): int(m.objects['self'] == this and 'Riot' in riot[0] or m.objects['bot0'] == this and 'Riot' in riot[1]))})

case('sight', 0x11EBAA0, 0x11EC190, 'src/core/me_ai.cpp:201',
     {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'player': 'TdPlayerPawn', 'manager': 'TdAIManager', 'cylinder': 'CylinderComponent', 'wall': 'Actor'},
     [*axes('from', -5000, 5000, far=False), *axes('player.Location', -5000, 5000, far=False), *axes('manager.PlayerViewpointLocation', -5000, 5000, far=False),
      F('self.PlayerLookAtOffsetZ', 'f', -30, 30, far=False), F('self.Enemy', 'r:player'), F('cylinder.CollisionHeight', 'f', choices=[bits(90.)]),
      F('cylinder.CollisionRadius', 'f', choices=[bits(30.)]), F('self.bIsPlayer', 'b', choices=[0]), *[F(f'wall{n}', 'i', choices=[0, 1, 1, 1]) for n in range(4)]],
     [('ret', 'b'), ('rays', 'i'), ('flags', 'i')] + [(f'ray{n}+{4 * k}', 'f') for n in range(4) for k in range(6)], title='ATdAIController::vf_348, can he see the player',
     args=['&player', 0, '&from', 0], ret='b', host_args=[], blocks={'from': 12}, readable=['from'], shape=seen_from, code=[(0xB8EC40, 0xB8EC61), (0xB99640, 0xB99643)],
     refs={'self.myPawn': 'pawn', 'self.Pawn': 'pawn', 'self.AIManager': 'manager', 'player.CollisionComponent': 'cylinder'}, globals={0x1FFBCA4: 0},
     stubs={0xC14910: Stub('ray', 7, sight_ray), 0xB938B0: Stub('box', 2, body_box), 0xB976C0: Stub('nothing', 1, zero), 0xB92990: Stub('a collision component', 0, path_cast('', 'cylinder').answer)},
     note='the walls are inputs: which one a ray hits is not compared')


def near_points(v, r):
    for a in ('pawn', *(f'node{n}' for n in range(4))):
        for k in (0, 4):
            v[f'{a}.Location+{k}'] = bits(r.uniform(-2000, 2000))


SPOTS = {f'node{n}': c for n, c in enumerate(('NavigationPoint', 'PathNode', 'NavigationPoint', 'CoverSlotMarker'))}
case('firing_position', 0x11EC190, 0x11EC348, 'src/core/me_ai.cpp:81',
     {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'manager': 'TdAIManager', 'spot': 'NavigationPoint', **SPOTS, 'bot0': 'TdAIController', 'bot1': 'TdAIController'},
     [F('network', 'i', 0, 7), F('self.PathNetworkMask', 'i', choices=[0, 1, 3, 0xFFFFFFFF]), F('manager.PlayerNavigationPoint', 'r:spot', choices=[1] * 9 + [0]), F('self.PathLimits', 'r:spot', choices=[0]),
      F('pawn.bCanFly', 'b'), *axes('pawn.Location', -2000, 2000), F('bot0.GoodFiringPosition', 'r:node0'), F('bot1.GoodFiringPosition', 'r:node1'), F('self.GoodFiringPosition', 'r:node2')] +
     [x for n in range(4) for x in axes(f'node{n}.Location', -2000, 2000) + [F(f'node{n}.NetworkID', 'i', 0, 3), F(f'node{n}.bBlocked', 'b', choices=[0, 0, 0, 1]),
      F(f'node{n}.bFlyingPreferred', 'b', choices=[0, 0, 0, 1]), F(f'node{n}.bBlockedForVehicles', 'b'), F(f'node{n}.bDeleteMe', 'b', choices=[0])]],
     [(f'ret=node{n}', 'b') for n in range(4)], title='ATdAIController::FindGoodFiringPosition', args=['network', 0], ret='i', host='native:FindGoodFiringPosition', host_args=['network', '0'],
     shape=near_points, arrays={'manager.AIControllers': 3, 'spot.CanSeeMePoints': 4},
     refs={'self.Pawn': 'pawn', 'self.AIManager': 'manager', 'manager.AIControllers[0]': 'bot0', 'manager.AIControllers[1]': 'self', 'manager.AIControllers[2]': 'bot1',
           **{f'spot.CanSeeMePoints[{n}]': f'node{n}' for n in range(4)}},
     code=[(0x11E9150, 0x11E91F0), (0xEAEC30, 0xEAEC99)], globals={0x1FFD9B8: 1, 0x1FFBE5C: 2},
     stubs={0x5AFE50: path_cast('CoverLink'), 0x408930: Stub('is a', 1, lambda m, this, args: int(args[0] == 1 and this == m.objects['node3']))}, note='no filter of class')


def flyby(m, this, args):
    m.log['played'] = 1
    for k, x in enumerate(vector(m, args[4])):
        m.log[f'at+{4 * k}'] = x
    return 0


def past_him(v, r):
    a, b = r.uniform(-math.pi, math.pi), r.uniform(-.4, .4)
    d = (math.cos(a) * math.cos(b), math.sin(a) * math.cos(b), math.sin(b))
    length, t, side = r.choice((60, 149, 151, 900, 3000)), r.uniform(0, 3000), r.choice((20, 150, 400))
    for k in range(3):
        start = real(v[f'start+{4 * k}'])
        eye = start + t * d[k] + r.uniform(-side, side)
        v[f'end+{4 * k}'] = bits(start + length * d[k])
        v[f'manager.PlayerViewpointLocation+{4 * k}'] = bits(eye)
        v[f'player.Location+{4 * k}'] = bits(eye - (60 if k == 2 else 0))


case('proximity_shots', 0x1232FE0, 0x12331FA, 'src/core/me_ai.cpp:442',
     {'self': 'TdBotPawn', 'bot': 'TdAIController', 'enemy': 'TdPlayerPawn', 'player': 'TdPlayerPawn', 'manager': 'TdAIManager', 'weapon': 'TdWeapon', 'cue': 'SoundCue', 'info': 'WorldInfo'},
     [*axes('start', -3000, 3000, far=False), *axes('end', -3000, 3000, far=False), *axes('player.Location', -3000, 3000, far=False), *axes('manager.PlayerViewpointLocation', -3000, 3000, far=False),
      F('self.myController', 'r:bot'), F('bot.Enemy', 'r:enemy'), F('self.MyWeapon', 'r:weapon'), F('weapon.bPlayFlyBys', 'b', choices=[1, 1, 1, 0]), F('player.LastFlybyStamp', 'f', -3, .3),
      F('info.TimeSeconds', 'f', choices=[0]), F('self.bulletFlyby', 'r:cue', choices=[1])],
     [('player.LastFlybyStamp', 'f')], title='ATdBotPawn::CheckForProximityShots', args=[*(f'{a}+{4 * k}' for a in ('start', 'end') for k in range(3))], host='native:CheckForProximityShots',
     shape=past_him, refs={'bot.Player': 'player', 'bot.myEnemy': 'player', 'bot.AIManager': 'manager', 'self.WorldInfo': 'info'}, globals={0x1FFBCA4: 0},
     stubs={0xB83190: Stub('time', 0, zero, 'f'), 0x421670: Stub('random', 0, lambda m, this, args: .5, 'f'), 0xEF81A0: Stub('play', 7, flyby)},
     note='the random draw is one half on both sides; the sound itself is not compared')


# The nodes under a guard.
case('update_anchor', 0x11E7EC0, 0x11E7EFD, 'src/core/me_sp01.cpp:328', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'node': 'NavigationPoint'},
     [F('self.scriptingActivated', 'b', choices=[0, 0, 0, 1]), F('pawn.Anchor', 'r:node', choices=[0, 0, 1]), F('pawn.MovementState', 'y', 0, 90, choices=[1, 1, 0, 2, 20])],
     [('event.SetBestAnchor', 'i'), ('event.NoReachableAnchor', 'i')], title='ATdAIController::UpdateAnchor', host='native:UpdateAnchor',
     refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn'}, stubs={0x11E7F00: logged('SetBestAnchor'), 0x11E7890: logged('NoReachableAnchor')})


def wide_search(m, this, args):
    m.log['event.search'] = m.log.get('event.search', 0) + 1
    m.log['width'], = struct.unpack('<I', m.uc.mem_read(m.objects['cylinder'] + 0x1C0, 4))


def resize(m, this, args):
    m.uc.mem_write(m.objects['cylinder'] + 0x1BC, struct.pack('<2I', args[1], args[0]))
    return 0


case('riot_anchor', 0x11E8040, 0x11E80C6, 'src/core/me_sp01.cpp:334', {'self': 'TdAI_Riot', 'pawn': 'TdBotPawn', 'cylinder': 'CylinderComponent', 'client': 'TdAI_Riot'},
     [F('self.IAmShieldMaster', 'b', choices=[1, 1, 1, 0]), F('self.FormationCollisionRadius', 'f', 30, 300), F('cylinder.CollisionRadius', 'f', 10, 60), F('cylinder.CollisionHeight', 'f', 40, 100),
      *[F(f'self.Clients[{n}]', 'r:client') for n in range(5)]], [('event.search', 'i'), ('width', 'f'), ('cylinder.CollisionRadius', 'f')], title='ATdAI_Riot::SetBestAnchor',
     host='native:SetBestAnchor', arrays={'self.Clients': 5}, refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn', 'pawn.CollisionComponent': 'cylinder', 'pawn.CylinderComponent': 'cylinder'}, code=[(0x11EAF30, 0x11EAF4B)],
     stubs={0x11E7F00: Stub('search', 0, wide_search), 0xB9ADA0: Stub('set the size', 2, resize)}, note='the search of the node itself is not compared')
NODES = {'near': 'PathNode', 'far': 'NavigationPoint', 'jump': 'TdMoveNode', 'start': 'TdPlaceableCheckpoint'}
IN_ROW = [*NODES, None]


def scattered(v, r):
    for name in ('pawn', *NODES):
        if r.random() < .3: v[f'{name}.Location+8'] = bits(0.)


case('nearest_anchor', 0x11EAC10, 0x11EACFF, 'src/core/me_navigation.cpp:581', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'level': 'WorldInfo', **NODES},
     [*[x for n in ('pawn', *NODES) for x in axes(f'{n}.Location', -5000, 5000)], F('pawn.LastAnchorNetworkId', 'i', 0, 7, choices=[0, 0, 1, 2, 5]), F('self.PathNetworkMask', 'i', choices=[0xFFFFFFFF, 0xFFFFFFFF, 0, 1, 3]),
      F('pawn.bCanFly', 'b'), F('jump.bIsSkippable', 'b'), *[F(f'{n}.{f}', x) for n in NODES for f, x in (('bBlocked', 'b'), ('bFlyingPreferred', 'b'))],
      *[F(f'{n}.NetworkID', 'i', 0, 7) for n in NODES], F('start.nextNavigationPoint', 'r:near', choices=[0])],
     [(f'ret=' + n, 'b') for n in NODES], title='ATdAIController::GetNearestAnchor', ret='i', host='native:GetNearestAnchor', code=[(0xEAEC30, 0xEAEC99), (0x1239F60, 0x1239F6F), (0x11BDB30, 0x11BDB40)], shape=scattered,
     refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn', 'level.NavigationPointList': 'near', **{f'{a}.nextNavigationPoint': b for a, b in zip(IN_ROW, IN_ROW[1:]) if b}},
     globals={0x1FFBE5C: 1, 0x1FFBCA4: 0}, stubs={0xB822C0: Stub('the level', 0, lambda m, this, args: m.objects['level']), 0x408930: Stub('is a vehicle', 1, zero)})


# The ledges. Each ray is answered from the row, the same on both sides, in the order they are asked. Our trace turns a normal
# that looks along the ray, so the answer of the PC is turned too.
def ledge_ray(size):
    """`size`: 5 for the ray of a move (0x011f3f40), 7 for the one of the world (0x00c14910)."""
    def run(m, this, args):
        hit, end, start, extent, flags = args if size == 5 else (args[0], args[2], args[3], args[5], args[4])
        if size == 7 and (args[1] != m.objects['self'] or args[6]):
            raise BenchFailure('the ray has another source')
        given = m.log['values']
        n = 'ray'
        if 'wall1.hit' in given:
            n = 'room' if not flags & 8 else 'wall' if any(vector(m, extent)) else 'lip'
        k = m.log['asked ' + n] = m.log.get('asked ' + n, 0) + 1
        n += str(k)
        if n + '.hit' not in given:
            raise BenchFailure('more rays than the case answers')
        ends = {}
        for name, at in (('start', start), ('end', end), ('extent', extent)):
            ends[name] = vector(m, at)
            for k, v in enumerate(ends[name]):
                m.log[f'{n}.{name}+{4 * k}'] = v
        m.log[f'{n}.flags'] = flags | (0x400 if size == 5 else 0)
        if not given[f'{n}.hit']:
            m.uc.mem_write(hit + 0x20, struct.pack('<f', 1.))  # both do it: 0x00c149a6
            m.uc.mem_write(hit + 4, bytes(4))
            return 0
        normal = [real(given[f'{n}.normal+{4 * k}']) for k in range(3)]
        if sum(x * (real(e) - real(s)) for x, e, s in zip(normal, ends['end'], ends['start'])) > 0:
            normal = [-x for x in normal]
        m.uc.mem_write(hit + 8, struct.pack('<3I', *(given[f'{n}.location+{4 * k}'] for k in range(3))))
        m.uc.mem_write(hit + 0x14, struct.pack('<3f', *normal))
        m.uc.mem_write(hit + 0x20, struct.pack('<I', given[f'{n}.time']))
        if 'wall' in m.objects:
            m.uc.mem_write(hit + 4, struct.pack('<I', m.objects['wall']))
            m.uc.mem_write(hit + 0x30, struct.pack('<I', m.objects['part'] if given.get('part_hit') else 0))
        return 1
    return Stub('ray', size, run)


def ray_names(which):
    return [f'ray{n}' for n in range(1, which + 1)] if isinstance(which, int) else which


def ray_inputs(which):
    return [x for n in ray_names(which) for x in [F(f'{n}.hit', 'b'), F(f'{n}.time', 'f', 0, 1, far=False),
                                                  *axes(f'{n}.normal', -1, 1, far=False), *axes(f'{n}.location', -100, 100, far=False)]]


def ray_outputs(which):
    return [(f'{n}.{p}+{4 * k}', 'f') for n in ray_names(which) for p in ('start', 'end', 'extent') for k in range(3)] + \
        [(f'{n}.flags', 'i') for n in ray_names(which)]


def ray_near(which, most):
    return {f'{n}.{p}+{4 * k}': most for n in ray_names(which) for p in ('start', 'end') for k in range(3)}


def unit(r, *lean):
    """A wall (or a floor) as levels have them: mostly on an axis or at 45 degrees, sometimes leaning."""
    a, z = r.choice((0, 90, 180, 270, 45, 135, r.uniform(0, 360))) * math.pi / 180, r.choice(lean)
    f = math.sqrt(1 - z * z)
    return f * math.cos(a), f * math.sin(a), z


def set_vector(v, key, xyz):
    for k, x in enumerate(xyz):
        v[f'{key}+{4 * k}'] = bits(x)


def in_front(v, r):
    at = [real(v[f'pawn.Location+{4 * k}']) for k in range(3)]
    for n, lean in ((1, (0., 0., .1, -.1)), (2, (1., .95))):
        v[f'ray{n}.hit'] = int(r.random() < .9)
        normal = unit(r, *lean)
        if n == 1:  # the wall faces her, up to 60 degrees aside: a ray along a wall does not hit it
            a, flat = v['pawn.Rotation+4'] * math.pi / 32768 + math.pi + r.uniform(-1.05, 1.05), math.hypot(*normal[:2])
            normal = (flat * math.cos(a), flat * math.sin(a), normal[2])
        set_vector(v, f'ray{n}.normal', normal)
        set_vector(v, f'ray{n}.location', [x + r.uniform(-80, 80) for x in at])


FLAGS_OF_WALL = [F(f'{o}.{f}', 'b') for o in ('wall', 'owner') for f in ('bExludeHandMoves', 'bExludeFootMoves')] + \
    [F(f'part.{f}', 'b') for f in ('bDenyHandMoves', 'bDenyFootMoves')]
FOUND = [('pawn.MovementActor', 'r:old'), ('pawn.MovementExclusionVolume', 'r:old'), ('pawn.bFoundLedgeExcludesHandMoves', 'b'),
         ('pawn.bFoundLedgeExcludesFootMoves', 'b')]
case('ledge_in_front', 0x12050F0, 0x1205391, 'src/core/me_parkour.cpp:2292',
     {'self': 'TdMove:TdMove_Walking', 'pawn': 'TdPlayerPawn', 'wall': 'StaticMeshActor', 'owner': 'StaticMeshActor',
      'part': 'StaticMeshComponent', 'old': 'TdMovementExclusionVolume'},
     [*axes('pawn.Location', -5000, 5000, far=False), F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535, far=False),
      F('pawn.Rotation+8', 'i', choices=[0]), F('pawn.LedgeFindDistance', 'f', 20, 200, far=False), F('pawn.LedgeFindDepth', 'f', 1, 10, far=False),
      F('pawn.LedgeFindExtent+0', 'f', 5, 40, far=False), F('pawn.LedgeFindExtent+4', 'f', 5, 40, far=False), F('pawn.LedgeFindExtent+8', 'f', 20, 100, far=False),
      F('pawn.MovementActor', 'r:old'), F('pawn.MovementExclusionVolume', 'r:old'), F('pawn.bFoundLedgeExcludesHandMoves', 'b'),
      F('pawn.bFoundLedgeExcludesFootMoves', 'b'), F('part_hit', 'b'), *FLAGS_OF_WALL, *ray_inputs(2)],
     [(f'{k}+{4 * n}', 'f') for k in ('location', 'up', 'normal') for n in range(3)] + [('ret', 'b')] + FOUND + ray_outputs(2),
     title='UTdMove::FindLedgeInFrontOfPlayer', ret='b', near={**ray_near(2, .002), **{f'location+{4 * k}': .002 for k in range(3)}}, args=['&location', '&up', '&normal'], host_args=[], shape=in_front,
     blocks={'location': 12, 'up': 12, 'normal': 12}, refs={'self.PawnOwner': 'pawn', 'part.Owner': 'owner'},
     code=[(0x11F4160, 0x11F47A0), (0x11F4050, 0x11F4158), (0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE},
     stubs={0x11F3F40: ledge_ray(5), 0x1205010: Stub('the volume there', 3, lambda m, this, args: 0)},
     note='with the search 0x011f4160. No exclusion volume at the ledge: a test in the level covers one')


def over_edge(v, r):
    at = [real(v[f'self.Location+{4 * k}']) for k in range(3)]
    a, step = r.choice((0, 45, 90, 180, r.uniform(0, 360))) * math.pi / 180, r.uniform(.5, 20)
    set_vector(v, 'delta', (step * math.cos(a), step * math.sin(a), 0.))
    for n in range(1, 4):
        v[f'ray{n}.hit'] = int(r.random() < .5)
        set_vector(v, f'ray{n}.normal', unit(r, 1., 1., .95, .5))
    for n in (4, 5):
        v[f'ray{n}.hit'] = int(r.random() < .8)
        set_vector(v, f'ray{n}.normal', unit(r, 0., 0., .2, -.2))
        far = r.choice((10, 25, 40, 90))
        set_vector(v, f'ray{n}.location', [x + r.uniform(-far, far) for x in at[:2]] + [at[2] - 95])


case('check_ledge', 0x12B8A30, 0x12B9F71, 'src/core/me_parkour.cpp:2546',
     {'self': 'TdPlayerPawn', 'cylinder': 'CylinderComponent', 'move0': 'TdMove:TdMove_Walking'},
     [*axes('self.Location', -5000, 5000, far=False), *axes('cylinder.Translation', -20, 20, far=False), *axes('delta', -20, 20, far=False),
      F('cylinder.CollisionHeight', 'f', 40, 100, far=False), F('cylinder.CollisionRadius', 'f', 20, 40, far=False), F('self.EdgeCheckDistance', 'f', 5, 40, far=False),
      F('self.EdgeStopMinHeight', 'f', 50, 300, far=False), F('self.MaxStepHeight', 'f', 10, 40, far=False), F('self.WalkableFloorZ', 'f', choices=[bits(.7)]),
      F('self.EdgeCheckMaxSpeed', 'f', 100, 500, far=False), *axes('self.Velocity', -300, 300, far=False), F('self.MoveActionHint', 'y', 0, 6),
      F('timer', 'b'), F('self.bStatic', 'b', choices=[0]), F('self.MovementState', 'y', choices=[15]), F('move0.bAvoidLedges', 'b', choices=[1]), F('self.bAvoidLedges', 'b', choices=[1]), *ray_inputs(5)],
     [(f'move+{4 * k}', 'f') for k in range(3)] + ray_outputs(5),
     title='ATdPawn::CheckLedge', near=ray_near(5, .0005), args=['&move', 'delta+0', 'delta+4', 'delta+8', '&edge'], host_args=[], shape=over_edge,
     blocks={'move': 12, 'edge': 12}, arrays={'self.Moves': 16}, refs={'self.CylinderComponent': 'cylinder', 'self.CollisionComponent': 'cylinder', 'self.Moves[15]': 'move0'},
     globals={0x20567F4: 1, 0x20567F8: 0, 0x1FFBCA4: 0x3000},
     code=[(0x48DAB0, 0x48DB0D)], ignored={f'edge+{4 * k}': 'the place of the edge, an answer that ours does not give' for k in range(3)},
     stubs={0xC14910: ledge_ray(7), 0xEF0330: Stub('is the timer active', 3, lambda m, this, args: m.log['values']['timer']),
            0xEF36F0: Stub('set the timer', 5, lambda m, this, args: 0)})


def next_wall(v, r):
    """She hangs at one wall, the search finds another: both hands on the same wall, mostly."""
    v['self.TransferHint'] = v['pawn.MoveActionHint']
    for k in (0, 4, 8):
        v[f'view.Rotation+{k}'] = v[f'pawn.Rotation+{k}']
    old, new = unit(r, 0.), unit(r, 0., 0., 0., .1)
    # The new wall faces the search, up to 60 degrees aside.
    turn = {1: -16384, 2: 16384}.get(v['pawn.MoveActionHint'], 0)
    a, flat = (v['pawn.Rotation+4'] + turn) * math.pi / 32768 + math.pi + r.uniform(-1.05, 1.05), math.hypot(*new[:2])
    new = (flat * math.cos(a), flat * math.sin(a), new[2])
    set_vector(v, 'pawn.MoveNormal', old)
    at = [real(v[f'pawn.Location+{4 * k}']) + r.uniform(-60, 60) for k in range(3)]
    wide, high = r.uniform(10, 50), at[2] + r.uniform(0, 90)
    set_vector(v, 'pawn.MoveLedgeLocation', (at[0], at[1], at[2] + r.uniform(-30, 30)))
    for n, side in (('1', -1), ('2', 1)):
        v[f'room{n}.hit'], v[f'wall{n}.hit'], v[f'lip{n}.hit'] = 0, int(r.random() < .97), 1
        flat = math.hypot(new[0], new[1])
        set_vector(v, f'wall{n}.normal', new)
        set_vector(v, f'wall{n}.location', (at[0] - side * wide * new[1] / flat, at[1] + side * wide * new[0] / flat, at[2]))
        set_vector(v, f'lip{n}.normal', (0., 0., 1.))
        set_vector(v, f'lip{n}.location', (at[0], at[1], high))
        for k in ('room', 'wall', 'lip'):
            v[f'{k}{n}.time'] = bits(r.uniform(.1, .9))


HANDS = [k + n for k in ('room', 'wall', 'lip') for n in '12']
case('grab_transfer', 0x1208060, 0x1208513, 'src/core/me_parkour.cpp:1319',
     {'self': 'TdMove_GrabTransfer', 'pawn': 'TdPlayerPawn', 'view': 'TdPlayerController', 'grab': 'TdMove_Grab', 'round': 'CylinderComponent', 'usual': 'TdPlayerPawn',
      'wall': 'StaticMeshActor', 'owner': 'StaticMeshActor', 'part': 'StaticMeshComponent'},
     [*axes('pawn.Location', -5000, 5000, far=False), F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535, far=False), F('pawn.Rotation+8', 'i', choices=[0]),
      *[F(f'view.Rotation+{k}', 'i', 0, 65535, far=False) for k in (0, 4, 8)], *axes('pawn.MoveNormal', -1, 1, far=False), *axes('pawn.MoveLedgeLocation', -100, 100, far=False),
      F('pawn.MoveActionHint', 'y', 0, 3), F('pawn.Class', 'i', choices=[0]), F('self.TransferHint', 'y', 0, 3), F('pawn.MovementState', 'y', choices=[14]),
      F('round.CollisionRadius', 'f', choices=[bits(30.), bits(34.)]), F('round.CollisionHeight', 'f', choices=[bits(92.), bits(94.)]),
      F('self.Allowed2DTransferDistance', 'f', 50, 300, far=False), F('self.AllowedZTransferDistance', 'f', 50, 200, far=False),
      F('self.HandPlantExtentCheckWidth', 'f', 5, 20, far=False), F('self.HandPlantExtentCheckHeight', 'f', 10, 60, far=False), F('self.HandPlantCheckHeight', 'f', 90, 200, far=False),
      F('self.bCheckForEdgeInVelDir', 'b', choices=[0]), F('self.TransferMove', 'y', choices=[14]), F('pawn.LedgeFindDepth', 'f', 1, 10, far=False), F('pawn.bIllegalLedgeTimer', 'f', choices=[0]),
      *axes('grab.GrabDesiredLedgeOffset', -120, 120, far=False), F('grab.GrabType', 'y', choices=[0]), F('pawn.bFoundLedge', 'b'), F('part_hit', 'b'),
      *[F(f'{o}.{f}', 'b', choices=[0]) for o in ('wall', 'owner') for f in ('bExludeHandMoves', 'bExludeFootMoves')], *[F(f'part.{f}', 'b', choices=[0]) for f in ('bDenyHandMoves', 'bDenyFootMoves')],
      *ray_inputs(HANDS)],
     [(f'{k}+{4 * n}', 'f') for k in ('location', 'normal', 'edge', 'up') for n in range(3)] + [('ret', 'b'), ('pawn.bFoundLedge', 'b'), ('pawn.MovementActor', 'r'), ('pawn.MovementExclusionVolume', 'r'), ('pawn.bFoundLedgeExcludesHandMoves', 'b'), ('pawn.bFoundLedgeExcludesFootMoves', 'b')],
     title='TdMove_GrabTransfer, the next ledge', ret='b', args=['&location', '&normal', '&edge', '&up'], host_args=[], shape=next_wall,
     blocks={k: 12 for k in ('location', 'normal', 'edge', 'up')}, arrays={'pawn.Moves': 4},
     refs={'self.PawnOwner': 'pawn', 'part.Owner': 'owner', 'pawn.Controller': 'view', 'pawn.Moves[3]': 'grab', 'pawn.CylinderComponent': 'round', 'usual.CylinderComponent': 'round'},
     code=[(0x11F3C40, 0x11F3F40), (0xEEDC30, 0xEEDC93), (0x12053A0, 0x12062C0), (0x11F47A0, 0x11F4FF0), (0x11F4050, 0x11F4158), (0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)],
     tables={SINES: SINE_TABLE},
     stubs={0x11F3F40: ledge_ray(5), 0x1205010: Stub('the volume there', 3, lambda m, this, args: 0), 0x10FC960: Stub('the usual pawn', 1, lambda m, this, args: m.objects['usual']),
            0x11C3390: Stub('as a pawn', 0, lambda m, this, args: m.objects['usual']), 0x1206A90: Stub('as the grab', 0, lambda m, this, args: m.objects['grab'])},
     near={f'{k}+{4 * n}': .002 for k in ('location', 'edge') for n in range(2)},
     note='with the search of the hands 0x012053a0. TransferMove is 14 before: the PC writes it in the caller 0x0120c1a0, ours in here')
case('relative_extent', 0x11F3C40, 0x11F3F40, 'src/core/me_parkour.cpp:941', {'self': 'TdMove:TdMove_IntoGrab', 'pawn': 'TdPlayerPawn'},
     [F('base', 'f', 10, 60, far=False), *axes('pawn.MoveNormal', -1, 1), F('pawn.Rotation+0', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535, far=False), F('pawn.Rotation+8', 'i', choices=[0])],
     [('ret', 'f')], title='UTdMove::CalculateRelativeExtent', near={'ret': 2e-5}, ret='f', args=['base'], host='native:CalculateRelativeExtent', refs={'self.PawnOwner': 'pawn'},
     code=[(0x1172060, 0x1172130), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE})
