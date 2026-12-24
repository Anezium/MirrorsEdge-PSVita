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

# The same trace asked by a disarm: a thin box, against the fixed world alone.
case('trace_between_actors', 0x11F9920, 0x11F9961, 'src/core/me_parkour.cpp:554',
     {'self': 'TdMove:TdMOVE_Disarm', 'pawn': 'TdPlayerPawn'},
     [*axes('start', -5000, 5000), *axes('end', -5200, 5200), F('pawn.bCollideWorld', 'b'), F('hit', 'b'), F('component', 'b'),
      F('new_chunk', 'b')],
     [(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
     [('trace.flags', 'i'), ('trace.any_contact', 'b'), ('pawn.bCollideWorld', 'b'), ('ret', 'b')],
     title='UTdMove::MovementTraceForBlockingBetweenActors', ret='b', refs={'self.PawnOwner': 'pawn'},
     args=[f'{n}+{4 * k}' for n in ('end', 'start') for k in range(3)], code=[(0x11F3F40, 0x11F4047)], blocks={'record': 0x4C},
     readable=['record'],
     stubs={0xC10F70: Stub('trace', 7, blocking_trace), 0x11731B0: Stub('free the chunks', 1, lambda m, this, args: 0),
            OWNER_OF_HIT: Stub('owner of the component', 1, lambda m, this, args: this)},
     globals={0x20186E0: 0x1000, 0x20186EC: 0x2000, 0x1FFBCA4: 0x3000, 0x1FFA334: 0x4000}, scratch={0x20186E0: 4, 0x1F75CE0: 0x4C})

# What that trace may hit: the filter of each kind of actor, with the flags of the case above.
# Without an asset: `empty` is what ours looks at to find the asset, the PC looks at the flags alone.
for kind, cls, at, end, title, empty in (('actor', 'StaticMeshActor', 0xB92180, 0xB921FA, 'AActor', ['mesh.StaticMesh']),
                                         ('mover', 'InterpActor', 0xB92200, 0xB9225F, 'AInterpActor', ['mesh.StaticMesh', 'self.ReplicatedMesh']),
                                         ('volume', 'BlockingVolume', 0xB92260, 0xB922D2, 'AVolume', ['mesh.StaticMesh', 'self.Brush']),
                                         ('kactor', 'KActor', 0xEA0CB0, 0xEA0D0F, 'AKActor', ['mesh.StaticMesh', 'self.ReplicatedMesh'])):
    case(f'fixed_world_{kind}', at, end, 'src/core/me_parkour.cpp:543',
         {'self': cls, 'pawn': 'TdPlayerPawn', 'mesh': 'StaticMeshComponent'},
         [F('flags', 'i', choices=[0x480]), F('mesh.bIsTransparentToPlayerAndAI', 'b'), F('self.bWorldGeometry', 'b'), F('self.bProjTarget', 'b'), F('self.bBlockActors', 'b'),
          F('self.bCollideActors', 'b'), F('self.bIgnoreForAITraces', 'b'), *[F(k, 'r:mesh', choices=[0]) for k in empty]],
         [('ret', 'b')], title=f'{title}::ShouldTrace, flags 0x480 only', args=['&mesh', '&pawn', 'flags'], host_args=[], ret='b',
         host='fixed_world')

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

# Whether a controller sees a point. No level here: the trace of the PC (true: nothing in the way) is answered by hand.
case('can_see_by_points', 0xFA52A0, 0xFA54CE, 'src/core/natives_engine.cpp:6536', {'self': 'TdAIController', 'pawn': 'TdBotPawn'},
     [*axes('from', -3000, 3000), *axes('to', -3000, 3000), F('look+0', 'i', -16384, 16384), F('look+4', 'i', -65536, 65536),
      F('look+8', 'i', choices=[0]), F('pawn.SightRadius', 'f', 0, 8000), F('pawn.PeripheralVision', 'f', -1, 1),
      F('self.Pawn', 'r:pawn')],
     [('ret', 'b')], title='AController::CanSeeByPoints', ret='b', host='native:CanSeeByPoints',
     args=[f'{n}+{4 * k}' for n in ('from', 'to', 'look') for k in range(3)],
     blocks={'from': 12, 'to': 12, 'look': 12}, code=[(0x1172060, 0x1172100), (0x4A0D70, 0x4A0F10)], tables={SINES: SINE_TABLE},
     stubs={0xC14910: Stub('nothing in the way', 7, lambda m, this, args: 1), 0x843280: Stub('empty hit', 0, lambda m, this, args: this)},
     globals={0x1FFBCA4: 0x3000})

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
     [(f'self.{k}', 'f') for k in ('BaseDispersion', 'BaseOffset', 'BaseYOffset', 'ImprovementRate')],
     title='UTdAimBot::UpdateDispersion', args=['dt'], host='native:UpdateDispersion', outer={'self': 'bot'},
     refs={'bot.myPawn': 'pawn', 'bot.Pawn': 'pawn', 'bot.myEnemy': 'enemy', 'bot.myTemplate': 'template',
           **{f'enemy.Moves[{n}]': f'move{n}' for n in range(3)}}, arrays={'enemy.Moves': 3},
     code=[(0x1252610, 0x1252977), (0x12BA8B0, 0x12BA8C4), (0x12BA8D0, 0x12BA8F1), (0x1233480, 0x1233487), (0x11E7F90, 0x11E7FA5)])

# The moves.
NAME = {0x1000: 'OnMoveTimer'}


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
         axes('pawn.Location', -5000, 5000) + axes('goal.Location', -5000, 5000) + [F('self.MoveGoal', 'r:goal')] +
         [F(f'self.MovePoint+{4 * k}', 'f', choices=[0, 0, bits(1.), bits(-731.25), bits(2212.5)]) for k in range(3)] +
         [x for n in range(count) for x in axes(f'node{n}.Location', -5000, 5000) + [F(f'node{n}.bIsSpecialMove', 'b')]],
         [('ret', 'f'), ('self.bCurrentRouteContainsMoves', 'b')], title='ATdAIController::CurrentRouteDist', ret='f', host='route_distance',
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
    v['pawn.VelocityMagnitude2D'] = v['pawn.Velocity+0']


ROUTE = {'spec': 'TdReachSpec', 'from': 'NavigationPoint', 'to': 'TdMoveNode', 'before': 'NavigationPoint', 'pawn': 'TdBotPawn',
         'bot': 'TdAIController'}
ROUTE_CASTS = {0x11EB900: path_cast('TdMoveNode', 'to'), 0xEBB600: path_cast('CoverSlotMarker'), 0x11F3660: path_cast('TdBotPawn', 'pawn'),
               0x11F1CE0: path_cast('TdAIController', 'bot', 'peer0', 'peer1')}
# Fields that decide if the link is open at all: open here, and closed by the flag of the node alone.
OPEN = [F('spec.CollisionRadius', 'i', choices=[200]), F('spec.CollisionHeight', 'i', choices=[300]), F('spec.MaxLandingVelocity', 'i', choices=[0]),
        F('to.bBlocked', 'b', choices=[0] * 9 + [1]), F('to.bBlockedForVehicles', 'b', choices=[0]), F('pawn.bCanDoTakedownMoves', 'b', choices=[1]),
        F('spec.BlockedBy', 'r:pawn', choices=[0])]
OWN_COST = [F('spec.Distance', 'i', 50, 3000), F('spec.CostFor90DegTurn', 'i', choices=[0, 500, 1000]), F('spec.CostForHeightDiff', 'i', choices=[2000]),
            F('spec.CostForJumpSpecs', 'i', choices=[1000]), F('spec.reachFlags', 'i', choices=[0, 8]), F('to.Cost', 'i', 0, 900),
            F('to.SpecialMoveCost', 'i', 0, 700), F('from.previousPath', 'r:before'), *axes('bot.PathfindingGoalPos', -3000, 3000),
            *[x for a in ('from', 'to', 'before', 'pawn') for x in axes(f'{a}.Location', -3000, 3000)]]
ROUTE_REFS = {'spec.Start': 'from', 'spec.End': 'to', 'pawn.Controller': 'bot', 'pawn.myController': 'bot'}
case('path_cost_own', 0x1242770, 0x1242AB5, 'src/core/me_path.cpp:188', ROUTE, OPEN + OWN_COST, [('ret', 'i')], title='UTdReachSpec::GetDefaultCostFor',
     host='path_cost', this='spec', args=['&pawn'], host_args=[], ret='i', refs=ROUTE_REFS, code=[(0xF9F910, 0xF9FAED)], stubs=ROUTE_CASTS, shape=ways)
case('path_cost', 0x123CFF0, 0x123D566, 'src/core/me_path.cpp:188',
     {**ROUTE, 'peer0': 'TdAIController', 'peer1': 'TdAIController', 'enemy': 'TdPlayerPawn', 'manager': 'TdAIManager', 'player': 'NavigationPoint'},
     OPEN + OWN_COST +
     [F('spec.CostForDirectionSwitch', 'i', choices=[800]), F('spec.UsageCost', 'f', choices=[bits(.5), bits(2.)]), F('spec.ExposureDistanceLimit', 'f', 1000, 3000),
      F('pawn.Anchor', 'r:from'), F('pawn.AnimationWalkSpeed', 'f', 100, 200), F('pawn.VelocityMagnitude2D', 'f', 0, 500), F('pawn.Velocity+0', 'f', 0, 500),
      F('pawn.Rotation', 'i', choices=[0]), F('pawn.Rotation+4', 'i', 0, 65535),
      F('bot.bUseSaferPaths', 'b'), F('bot.bAvoidPopulatedPaths', 'b'), F('bot.Enemy', 'r:enemy'), F('bot.EnemyDistance', 'f', 0, 3000, edges=[800]),
      F('bot.EnemyDistance2d', 'f', 0, 3000, edges=[800]), F('bot.PopulatedPathsCost', 'f', choices=[0, bits(.5), bits(3.)]),
      F('bot.PathLimits', 'r:pawn', choices=[0]), F('bot.MoveGoal', 'r:to'), F('from.UsageCount', 'i', choices=[2]),
      F('peer0.EnemyDistance2d', 'f', 0, 3000), F('peer1.EnemyDistance2d', 'f', 0, 3000),
      *axes('manager.LastSeenLocation', -3000, 3000), F('manager.PlayerNavigationPoint', 'r:player')],
     [('ret', 'i')], title='UTdReachSpec::CostFor', this='spec', args=['&pawn'], host_args=[], ret='i',
     refs={**ROUTE_REFS, 'bot.AIManager': 'manager', 'from.Users[0]': 'peer0', 'from.Users[1]': 'peer1', 'to.CanSeeMePoints[0]': 'player'},
     arrays={'from.Users': 2, 'to.CanSeeMePoints': 1, 'bot.OldPath': 0},
     code=[(0x1242770, 0x1242AB5), (0xF9F910, 0xF9FAED), (0xEAA4A0, 0xEAA4A7), (0xEB9DB0, 0xEB9DE6)],
     stubs={**ROUTE_CASTS, 0x1172060: Stub('facing', 1, facing)}, shape=orders)

# The weapon. The gun is a plain block here, because its list of impacts holds records.
WEAPON_TABLE, IMPACT = 30379728, 0x4C
WEAPON_EVENTS = {0x1000: 'PlayImpactEffects', 0x1001: 'InitLOIMtrlInstances'}


def find_weapon_event(m, this, args):
    # With parameters: the name, a zero, where they are, a zero. The PC leaves the last three for the call that follows.
    if args[0] not in WEAPON_EVENTS or args[1]:
        raise BenchFailure(f'looks for the script function {args[0]:x}, {args[1]}')
    return args[0]


def fire_weapon_event(m, this, args):
    name = WEAPON_EVENTS[args[0]]
    m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    if name == 'PlayImpactEffects':
        m.log['order'] = m.log.get('order', 0) * 8 + struct.unpack('<I', m.uc.mem_read(args[1] + 0x44, 4))[0]


def remove_impact(m, this, args):
    n, count, size, _ = args
    data, num = struct.unpack('<Ii', m.uc.mem_read(this, 8))
    if count != 1 or size != IMPACT or not 0 <= n < num:
        raise BenchFailure(f'removes {count} records of {size} bytes at {n} of {num}')
    rest = bytes(m.uc.mem_read(data + (n + 1) * size, (3 - n - 1) * size))
    m.uc.mem_write(data + n * size, rest + bytes(size))
    m.uc.mem_write(this + 4, struct.pack('<i', num - 1))


def set_scalar(m, this, args):
    if this != m.objects['mat'] or args[:2] != (0x2222, 0):
        raise BenchFailure('sets another parameter')
    m.log['red'] = args[2]
    m.log['event.SetScalarParameterValue'] = m.log.get('event.SetScalarParameterValue', 0) + 1


def full_list(v, r):
    for n in range(v.get('gun+1384', 0), 3):
        v[f'list+{n * IMPACT}'] = v[f'list+{n * IMPACT + 0x48}'] = 0


def weapon(name, pc, end, first, title, code=(), impacts=()):
    fields = [F('gun+0', 'i', choices=[WEAPON_TABLE]), F('gun+1448', 'i', choices=[0x2222]), F('gun+1452', 'i', choices=[0]),
              F('gun+1432', 'i', choices=[0, 1, 2]), F('gun+1444', 'f', -.1, 2, edges=[0]), F('gun+1440', 'f', 0, 1, edges=[0, 1]),
              F('gun+1456', 'f', .3, 2), F('self.bDeleteMe', 'b', choices=[0])]
    case(name, pc, end, 'src/core/me_weapon_tick.cpp', {'self': 'TdWeapon', 'mat': 'MaterialInstanceConstant'}, [first, *fields, *impacts],
         [('gun+1444', 'f'), ('gun+1440', 'f'), ('red', 'f'), ('event.SetScalarParameterValue', 'i'), ('event.InitLOIMtrlInstances', 'i')] +
         ([('order', 'i'), ('event.PlayImpactEffects', 'i'), ('gun+1384', 'i')] + [(f.key, f.kind) for f in impacts[1:]] if impacts else []),
         title=title, this='gun', args=[first.key], blocks={'gun': 0x5B8, 'mats': 8, 'list': 3 * IMPACT}, readable=['mats', 'list'],
         refs={'gun+1428': 'mats', 'gun+1380': 'list', 'mats+0': 'mat', 'mats+4': 'mat'}, code=code, shape=full_list,
         stubs={0x11090D0: Stub('find a script function', 3, find_weapon_event),
                0xB8E5D0: Stub('run a script function', 3, fire_weapon_event), 0xE58650: Stub('set a parameter', 3, set_scalar),
                0x10DE6C0: Stub('remove a record', 4, remove_impact), 0x1311720: Stub('pow', 0, lambda x, y: math.pow(x, y), 'x87')},
         globals={0x20557FC: 0x1000, 0x2055800: 0, 0x20557F4: 0x1001, 0x20557F8: 0})


weapon('weapon_red', 0x120C630, 0x120C6EA, F('on', 'b'), 'ATdWeapon::LOINotify')
weapon('weapon_tick', 0x120C990, 0x120CA80, F('dt', 'f', .001, .1), 'ATdWeapon::TickSpecial', code=[(0x120C770, 0x120C827), (0x120C630, 0x120C6EA)],
       impacts=[F('gun+1384', 'i', choices=[0, 1, 2, 3])] +
       [x for n in range(3) for x in (F(f'list+{n * IMPACT}', 'f', -.02, .15, edges=[0]), F(f'list+{n * IMPACT + 0x48}', 'i', choices=[n + 1]))])

# The flinch of a policeman who is hit. The C library gives no number for the root of a negative base.
def power(x, y):
    return math.nan if x < 0 and y != int(y) else math.pow(x, y)


def flinch(v, r):
    """Hits around the height where he bends the other way, and a direction of length 1."""
    x, y, z = (r.gauss(0, 1) for _ in range(3))
    n = math.sqrt(x * x + y * y + z * z)
    for k, d in enumerate((x, y, z)):
        v[f'self.LastPhysHitInfo+{12 + 4 * k}'] = bits(d / n)
    v['self.LastPhysHitInfo+8'] = bits(real(v['self.Location+8']) + r.choice([30., 29.9, 30.1, r.uniform(-90, 90)]))


def single(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


# The table as ours makes it, with an angle in single precision: the difference between the two tables is a case of its own.
OUR_SINES = struct.pack('<16384f', *(math.sin(single(single(i * 2. * single(math.pi)) / 16384)) for i in range(16384)))
NODES2 = [f'{n}.Aim+{k}' for n in ('node', 'node2') for k in (0, 4)]
RELAYS = [f'self.HitReactionRelay{n}' for n in (1, 2)]
case('hit_reaction', 0x1236510, 0x123688C, 'src/core/me_sp01.cpp:643',
     {'self': 'TdBotPawn', 'node': 'TdAnimNodeAimOffset', 'node2': 'TdAnimNodeAimOffset'},
     [F('dt', 'f', .001, .2), *[F(f'self.Rotation+{4 * k}', 'i', -70000, 70000, far=False) for k in range(3)], F('self.Location+8', 'f', -3000, 3000, far=False),
      *axes('self.LastPhysHitInfo', -1, 1, far=False), *[F(f'self.LastPhysHitInfo+{k}', 'f', -1, 1, far=False) for k in (12, 16, 20)],
      F('self.PhysicsHitReactionBlendTimer', 'f', choices=[0, 0, bits(-.01), bits(.08), bits(.03)]),
      F('self.PhysicsHitReactionBlendOut', 'f', 0, 1, edges=[0, .25, .5, 1], far=False),
      F('self.PhysicsHitReactionBlendOutTime', 'f', choices=[bits(.6), bits(.6), bits(.25), 0]), F('self.PhysicsHitReactionScale', 'f', .25, 2, far=False)] +
     [F(k, 'f', -1, 1, far=False) for k in NODES2 + RELAYS],
     [(k, 'f') for k in NODES2 + RELAYS + ['self.PhysicsHitReactionBlendOut']], title='ATdBotPawn::UpdateHitReaction', args=['dt'],
     host='native:UpdateHitReaction', refs={'self.HitReactionNode': 'node', 'self.HitReactionNode2': 'node2'}, shape=flinch,
     code=[(0x4A0D70, 0x4A0F10), (0x1171B10, 0x1171B73)], note='with our table of sines',
     tables={SINES: OUR_SINES}, stubs={0x1311720: Stub('pow', 0, power, 'x87')})

# The scripted sounds.
RAMP = [('PlaybackTime', 0, 20), ('AdjustVolumeStartTime', 0, 20), ('AdjustVolumeStopTime', 0, 20)]
LEVELS = [0, bits(.3), bits(.3), bits(1.), bits(.65), bits(2.5)]
case('sound_ramp', 0xB65C20, 0xB65D19, 'src/core/scripted_sound.cpp', {'self': 'AudioComponent'},
     [F(f'self.{k}', 'f', a, b) for k, a, b in RAMP] +
     [F(f'self.{k}', 'f', choices=LEVELS) for k in ('AdjustVolumeTargetVolume', 'CurrAdjustVolumeTargetVolume')],
     [('ret', 'f'), ('self.CurrAdjustVolumeTargetVolume', 'f')], title='UAudioComponent, the value of AdjustVolume', ret='f')


def line_of_sound(m, this, args):
    _, source, end, start, flags, _, light = args
    if flags != 0x2286 or light or end != m.spans_by_label['listener'] or source or start != m.objects['self'] + 0x164:
        raise BenchFailure(f'another line: {flags:x}')
    return m.log['values']['clear']


def sound_event(m, this, args):
    m.log['event.OcclusionChanged'] = m.log.get('event.OcclusionChanged', 0) + 1
    m.log['changed_to'] = args[0]


def near_interval(v, r):
    if r.random() < .3:
        v['now'] = bits(real(v['self.LastOcclusionCheckTime']) + real(v['self.OcclusionCheckInterval']))


case('sound_occlusion', 0xB65860, 0xB659A6, 'src/core/scripted_sound.cpp', {'self': 'AudioComponent', 'cue': 'SoundCue'},
     [F('now', 'f', 0, 600), F('clear', 'b'), F('self.OcclusionCheckInterval', 'f', choices=[0, bits(.2), bits(1.), bits(2.), bits(-1.)]),
      F('self.LastOcclusionCheckTime', 'f', 0, 600), F('self.bWasOccluded', 'b'), F('self.Owner', 'r:cue', choices=[0]),
      F('cue.MaxAudibleDistance', 'f', choices=[bits(524288.), bits(8000.), bits(524287.), 0])],
     [('self.LastOcclusionCheckTime', 'f'), ('self.bWasOccluded', 'b'), ('event.OcclusionChanged', 'i'), ('changed_to', 'i')],
     title='UAudioComponent, the test for a wall', args=['&listener'], blocks={'listener': 12}, refs={'self.SoundCue': 'cue'}, shape=near_interval,
     globals={0x1FFBCA4: 0x3000}, stubs={0xB83190: Stub('the clock', 0, lambda m, t, a: real(m.log['values']['now']), 'f'),
                                         0xC14910: Stub('a line', 7, line_of_sound), 0xB64E20: Stub('OcclusionChanged', 1, sound_event)})


# The list that the walk keeps on the heap: always the same block here.
def list_add(m, this, args):
    data, num, size = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    m.compare(m.spans_by_label['heap'], 256)
    m.uc.mem_write(this, struct.pack('<Iii', m.spans_by_label['heap'], num + args[0], 64))
    return num


def list_cut(m, this, args):
    data, num, size = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    if args[0] != num - args[1]:
        raise BenchFailure('removes from the middle')
    m.uc.mem_write(this + 4, struct.pack('<i', num - args[1]))


FREE = 0x125C025  # the space after the function, for the way back into the allocator
SOUNDS = {'cue': 'SoundCue', 'mix': 'SoundNodeMixer', 'delay': 'SoundNodeDelay', **{f'wave{n}': 'SoundNodeWave' for n in range(3)}}
case('longest_wave', 0x125BE60, 0x125C025, 'src/core/scripted_sound.cpp', SOUNDS,
     [F('cue.FirstNode', 'r:mix', choices=[1]), F('mix.ChildNodes[0]', 'r:delay'), F('mix.ChildNodes[1]', 'r:wave0'), F('mix.ChildNodes[2]', 'r:wave1'),
      F('delay.ChildNodes[0]', 'r:wave2'), F('delay.ChildNodes[1]', 'r:wave0')] + [F(f'wave{n}.Duration', 'f', 0, 60, edges=[0]) for n in range(3)] +
     [F('table+12', 'i', choices=[FREE])],
     [('ret', 'f')], title='the longest wave of a cue', args=['&mix'], ret='xmm0',
     arrays={'mix.ChildNodes': 3, 'delay.ChildNodes': 2, **{f'wave{n}.ChildNodes': 0 for n in range(3)}}, blocks={'heap': 256, 'allocator': 4, 'table': 16}, refs={'allocator+0': 'table'},
     globals={0x1F78AA0: 0x1234, 0x2018708: 0}, stubs={FREE: Stub('free', 1, lambda m, t, a: 0),
                                         0x404320: Stub('the allocator', 0, lambda m, t, a: m.set_global(0x2018708, m.spans_by_label['allocator'])),
                                         0x4DF380: path_cast('SoundNodeWave', 'wave0', 'wave1', 'wave2'), 0x40ADC0: Stub('add', 3, list_add),
                                         0x10DE6C0: Stub('cut', 4, list_cut)})

# The node where a guard starts again when none is near.
ANCHORS = {'node0': 'PathNode', 'node1': 'TdMoveNode', 'node2': 'PathNode', 'node3': 'CoverLink', 'node4': 'PathNode'}


def same_place(v, r):
    if r.random() < .2:
        for k in (0, 4, 8):
            v[f'node2.Location+{k}'] = v[f'node0.Location+{k}']


case('nearest_anchor', 0x11EAC10, 0x11EAD00, 'src/core/me_navigation.cpp', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'world': 'WorldInfo', **ANCHORS},
     [F('world.NavigationPointList', 'r:node0', choices=[1, 1, 1, 0]), F('self.PathNetworkMask', 'i', choices=[0xFF, 0xF0, 0, 0xFFFFFFFF]),
      F('pawn.LastAnchorNetworkId', 'i', choices=[0, 1, 2, 0x12]), F('pawn.bCanFly', 'b'), *axes('pawn.Location', -9000, 9000)] +
     [x for n, c in ANCHORS.items() for x in (*axes(f'{n}.Location', -9000, 9000), F(f'{n}.NetworkID', 'i', choices=[1, 1, 2, 0x12]),
      F(f'{n}.bBlocked', 'b', choices=[0, 0, 1]), F(f'{n}.bFlyingPreferred', 'b', choices=[0, 0, 1]), F(f'{n}.bIsSkippable', 'b'),
      F(f'{n}.bBlockedForVehicles', 'b'))] + [F(f'node{n}.nextNavigationPoint', f'r:node{n + 1}', choices=[1, 1, 1, 0]) for n in range(4)] +
     [F('node4.nextNavigationPoint', 'r:node0', choices=[0])],
     [(f'ret={n}', 'b') for n in ANCHORS], title='ATdAIController::GetNearestAnchor', ret='i', shape=same_place,
     refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn'},
     code=[(0xEAEC30, 0xEAEC99), (0x1239F60, 0x1239F6F), (0xEBADF0, 0xEBADF5)], globals={0x1FFBCA4: 0x3000, 0x1FFBE5C: 0x3000},
     stubs={0xB822C0: Stub('the world', 0, lambda m, t, a: m.objects['world']), 0x408930: Stub('is a vehicle', 1, lambda m, t, a: 0)})


def count_event(name):
    def answer(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    return Stub(name, 0, answer)


case('update_anchor', 0x11E7EC0, 0x11E7EFE, 'src/core/me_navigation.cpp', {'self': 'TdAIController', 'pawn': 'TdBotPawn', 'node': 'PathNode'},
     [F('self.scriptingActivated', 'b'), F('pawn.Anchor', 'r:node'), F('pawn.MovementState', 'y', 0, 8)],
     [('event.SetBestAnchor', 'i'), ('event.NoReachableAnchor', 'i')], title='ATdAIController::UpdateAnchor', host='native:UpdateAnchor',
     refs={'self.Pawn': 'pawn', 'self.myPawn': 'pawn'}, stubs={0x11E7F00: count_event('SetBestAnchor'), 0x11E7890: count_event('NoReachableAnchor')})
case('wall_is_wide', 0x11EAF30, 0x11EAF4B, 'src/core/me_navigation.cpp', {'self': 'TdAI_Riot', 'other': 'TdAI_Riot'},
     [F(f'self.Clients[{n}]', 'r:other') for n in range(5)], [('ret', 'b')], title='ATdAI_Riot::IsWide', ret='b', host='native:IsWide', arrays={'self.Clients': 5})

# The background sound of a place. Three addresses that the case never runs stand for the virtual functions.
DEVICE, SET_VOLUME, SET_FILTER = 0xFE1040, 0xFE10C0, 0xF7F0B0


def rows_of_groups(m):
    rows = [struct.unpack('<3f', m.uc.mem_read(m.spans_by_label['groups'] + 0x30 * n, 12)) for n in range(4)]
    if any(r[0] != r[2] for r in rows) or len({r[0] for r in rows[1:]}) != 1:
        raise BenchFailure('two levels in one place')
    return bits(rows[0][0]), bits(rows[1][0])


def zone_levels(m, this, args):
    m.log['event.levels'] = m.log.get('event.levels', 0) + 1
    m.log['indoor'], m.log['outdoor'] = rows_of_groups(m)


def mix_group(m, this, args):
    group, level, seconds, last = args
    if level != rows_of_groups(m)[group - 7] or last:
        raise BenchFailure('another level for the group of the mix')
    m.log['levels_seconds'] = seconds


def zone_fade(way):
    def answer(m, this, args):
        key = way + ('_V' if this == m.objects['sound'] else '_C')
        m.log['event.' + key] = m.log.get('event.' + key, 0) + 1
        m.log[way + '_seconds'] = args[0]
        if way == 'in':
            m.log['in_level'] = args[1]
        elif args[1]:
            raise BenchFailure('fades to another level')
    return Stub(way, 2, answer)


def heard_before(v, r):
    if v['found'] and v['self.CurrentReverbVolume']:
        v['last.AmbientSoundComponent'] = 1


case('zone', 0x12C3E60, 0x12C4647, 'src/core/zone_ambience.cpp',
     {'self': 'TdPlayerPawn', 'zone': 'TdReverbVolume', 'last': 'TdReverbVolume', 'sound': 'AudioComponent', 'old': 'AudioComponent', 'cue': 'SoundCue'},
     [F('dt', 'f', .001, .1), F('found', 'b', choices=[1, 1, 0]), F('same_name', 'b', choices=[0, 0, 0, 1]), F('self.CurrentReverbVolume', 'r:last', choices=[1, 1, 0]),
      F('self.IndoorSoundGroupIndex', 'i', choices=[0, 0, 0, 0, 0xFFFFFFFF]), F('group', 'i', choices=[0]),
      *[F(f'self.OutdoorSoundGroupIndexes[{n}]', 'i', choices=[n + 1]) for n in range(3)], F('self.IndoorMixGroupIndex', 'i', choices=[7]),
      F('self.OutdoorMixGroupIndex', 'i', choices=[8]), F('self.ReverbVolumeTimer', 'f', .3, .6), F('self.ReverbVolumePollTime', 'f', choices=[bits(.4)]),
      F('self.OcclusionDuckLevel', 'f', 0, 1, edges=[.15]), F('self.OcclusionDuckFadeTime', 'f', 0, 2, edges=[.6]),
      F('zone.vType', 'y', 0, 2), F('last.vType', 'y', 0, 2), F('last.bDeleteMe', 'b', choices=[0]), F('zone.Brush', 'r:cue', choices=[0]), F('last.Brush', 'r:cue', choices=[0]), F('sound.SoundCue', 'r:cue'), F('last.AmbientSoundComponent', 'r:old'),
      F('zone.StereoAmbient', 'r:cue'), F('zone.StereoAmbient+4', 'f', 0, 1), F('zone.StereoAmbient+8', 'f', 0, 5), F('last.StereoAmbient+12', 'f', 0, 5)],
     [('self.ReverbVolumeTimer', 'f'), ('self.CurrentReverbVolume=zone', 'b'), ('self.CurrentReverbVolume=last', 'b'), ('sound.SoundCue', 'r:cue')] +
     [('event.' + k, 'i') for k in ('levels', 'in_V', 'in_C', 'out_V', 'out_C')] +
     [(k, 'f') for k in ('indoor', 'outdoor', 'levels_seconds', 'in_seconds', 'in_level', 'out_seconds')],
     title="ATdPlayerPawn, the background sound of each place", args=['dt'], shape=lambda v, r: (heard_before(v, r), v.update(group=v['self.IndoorSoundGroupIndex'])),
     refs={'zone.AmbientSoundComponent': 'sound', 'engine+696': 'client', 'client+0': 'client_table', 'device+352': 'mix', 'mix+0': 'mix_table', 'device+284': 'groups'},
     arrays={'self.OutdoorSoundGroupIndexes': 3}, code=[(0x12279B0, 0x1227A02), (0x1227990, 0x12279AE)],
     blocks={'engine': 0x2C0, 'client': 4, 'client_table': 0x130, 'device': 0x170, 'mix': 4, 'mix_table': 0x24, 'groups': 0xC0},
     ignored={**{f'device+{n}': 'the time of the fade' for n in (328, 332, 336, 340)}, **{f'groups+{0x30 * n + k}': 'read by the stand-in' for n in range(4) for k in (0, 8)}},
     words={'client_table+300': DEVICE, 'mix_table+16': SET_VOLUME, 'mix_table+32': SET_FILTER},
     globals={0x1F78AA0: 0x1234, 0x1FFBCA4: 0x3000}, pointers={0x1FF8B20: 'engine'},
     stubs={0xB82C60: Stub('the world', 0, lambda m, t, a: 0), 0x410D50: Stub('a cast', 0, lambda m, t, a: 0), 0xB822C0: Stub('the world', 0, lambda m, t, a: 0x3000),
            0xC0F170: Stub('the first place', 1, lambda m, t, a: m.objects['zone'] if m.log['values']['found'] else 0), 0x1229240: path_cast('TdReverbVolume', 'zone'),
            0x42E730: Stub('a name', 1, lambda m, t, a: a[0]), 0x45ADD0: Stub('other names', 1, lambda m, t, a: int(not m.log['values']['same_name'])),
            0x4036D0: Stub('free a text', 0, lambda m, t, a: 0), 0x4083A0: Stub('the clock', 0, lambda m, t, a: 1., 'f'),
            0xB6D260: Stub('copy the levels', 1, lambda m, t, a: 0), 0xB6C1E0: Stub('copy the levels', 1, lambda m, t, a: 0), 0xB6DB90: Stub('new levels', 0, zone_levels),
            DEVICE: Stub('the device', 0, lambda m, t, a: m.spans_by_label['device']), SET_VOLUME: Stub('mix volume', 4, mix_group), SET_FILTER: Stub('mix filter', 4, mix_group),
            0xB6A300: zone_fade('in'), 0xB6FE70: zone_fade('out')})

# What a blast gives to one body. Five addresses that the case never runs stand for the functions of the body, two for those of C.
GET_BODY = 0xD42E20  # the slot of a StaticMeshComponent
BODY = {0x74: 0xFE1040, 0x16C: 0xFE10C0, 0xAC: 0xF7F0B0, 0x120: 0xFE1140, 0x15C: 0xFE11C0}
IS_NAN, IS_FINITE = 0xFE1240, 0xFE12C0


def centre_of_mass(m, this, args):
    m.uc.mem_write(args[0], struct.pack('<3I', *(m.log['values'][f'centre+{4 * k}'] for k in range(3))))
    return args[0]


def give_impulse(m, this, args):
    if args[1] != (2 if m.log['values']['velocity'] else 1) or args[2] != 1:
        raise BenchFailure('another kind of push')
    for k, v in enumerate(vector(m, args[0])):
        m.log['event.' + 'xyz'[k]] = v


case('radial_impulse', 0xD45C80, 0xD45CFB, 'src/core/me_rigid_body.cpp', {'self': 'StaticMeshComponent'},
     [*axes('origin', -3000, 3000), F('radius', 'f', 0, 8000), F('strength', 'f', -2000, 2000), F('falloff', 'i', choices=[0, 1]), F('velocity', 'b'), F('self.bIgnoreRadialImpulse', 'b', choices=[0]), F('self.StaticMesh', 'r:self', choices=[0]),
      *axes('centre', -60, 60)],
     [(f'event.{k}', 'f') for k in 'xyz'], title='UPrimitiveComponent::AddRadialImpulse', args=['&origin', 'radius', 'strength', 'falloff', 'velocity'],
     host_args=[], blocks={'origin': 12, 'body': 4, 'body_table': 0x180}, readable=['origin', 'body', 'body_table'], refs={'body+0': 'body_table'},
     words={f'body_table+{k}': v for k, v in BODY.items()}, code=[(0xD44FB0, 0xD450F4), (0xF8C510, 0xF8C549), (0xD42960, 0xD429FB), (0x6BF3F0, 0x6BF404)],
     globals={0x1A8B694: IS_NAN, 0x1A8B690: IS_FINITE},
     stubs={GET_BODY: Stub('the body', 2, lambda m, t, a: m.spans_by_label['body']), BODY[0x74]: Stub('it moves', 0, lambda m, t, a: 1),
            BODY[0x16C]: Stub('it is not held', 1, lambda m, t, a: 0), BODY[0xAC]: Stub('centre of mass', 1, centre_of_mass),
            BODY[0x120]: Stub('push', 3, give_impulse), BODY[0x15C]: Stub('wake', 1, lambda m, t, a: 0),
            IS_NAN: Stub('not a number', 0, lambda m, t, a: 0), IS_FINITE: Stub('finite', 0, lambda m, t, a: 1)})

# How far a guard fights, and the times of his bursts. The weapon asks its owner if he chases her.
ARMED = {'self': 'TdBotPawn', 'weapon': 'TdWeapon', 'owner': 'TdBotPawn', 'bot': 'TdAIController'}
ARMED_CASTS = {0x11F3660: path_cast('TdBotPawn', 'self', 'owner')}
OF_WEAPON = [F('weapon.Owner', 'r:owner'), F('owner.bChaseAI', 'b'), F('self.bChaseAI', 'b')]
RANGES = [(0x120C890, 0x120C8BC), (0x120C8C0, 0x120C8EC)]


def fight_distance(name, title, lo, hi, kinds, temporary=True, weapon='r:weapon', **k):
    more = [F('self.bUseTemporaryCombatRange', 'b'), F('self.TemporaryCombatRange', 'f', 0, 3000)] if temporary else []
    for kind in kinds:
        more += [F(f'self.bForceCombatRange_{kind}', 'b'), F(f'self.ForcedCombatRange_{kind}', 'f', 0, 3000)]
        more += [F(f'weapon.CombatRange_{kind}{c}', 'f', 0, 3000) for c in ('', '_CHASE')]
    case(name, lo, hi, 'src/core/me_player.cpp:1187', ARMED, more + OF_WEAPON + k.pop('fields', []) + [F('self.MyWeapon', weapon)],
         [('ret', 'f')], title=f'ATdBotPawn::{title}', ret='f', host=f'native:{title}', code=RANGES + k.pop('code', []), stubs=ARMED_CASTS, **k)


fight_distance('fight_most', 'GetMaxCombatDistance', 0x12362E0, 0x123633D, ['Max'])
fight_distance('fight_most_own', 'GetMaxCombatDistance_Internal', 0x1232F40, 0x1232F79, ['Max'], temporary=False)
fight_distance('fight_preferred', 'GetPreferredCombatDistance', 0x1236890, 0x12368E8, ['Preferred'])
fight_distance('fight_preferred_own', 'GetPreferredCombatDistance_Internal', 0x1233490, 0x12334C9, ['Preferred'], temporary=False)


def armed(v, r):
    """The PC reads the weapon in his hand without a test once he owns one."""
    if v['self.Weapon']:
        v['self.MyWeapon'] = 1


fight_distance('fight_least', 'GetMinCombatDistance', 0x1236DC0, 0x1236E50, ['Preferred'], shape=armed,
               fields=[F('self.Weapon', 'r:weapon'), F('weapon.CombatRange_Min', 'f', 0, 3000)],
               code=[(0x120C3B0, 0x120C3B7), (0x1236890, 0x12368E8)])

FIRING = [F('squared', 'f', 0, 9e6, edges=[240000]), F('weapon.CombatRange_Max', 'f', 0, 3000), F('weapon.CombatRange_Max_CHASE', 'f', 0, 3000),
          *OF_WEAPON]
case('firing_range', 0x1236340, 0x1236375, 'src/core/me_player.cpp:1240', ARMED, FIRING + [F('self.MyWeapon', 'r:weapon', choices=[1])],
     [('ret', 'y')], title='ATdBotPawn::ClassifyAIFiringRange', args=['squared'], ret='b', host='native:ClassifyAIFiringRange',
     code=RANGES, stubs=ARMED_CASTS)
BURSTS = [f'weapon.AimedBurst_{n}{c}+{k}' for n in ('Near', 'Mid', 'Far') for c in ('', '_CHASE') for k in (0, 4, 8, 12)]
case('firing_state', 0x1236380, 0x1236449, 'src/core/me_player.cpp:1258', ARMED,
     [F('mood', 'y', 0, 1), *FIRING, F('self.Weapon', 'r:weapon'), F('self.MyWeapon', 'r:weapon'), F('self.Controller', 'r:bot'),
      F('self.FiringMood', 'y', 0, 1), F('self.FiringRange', 'y', 0, 2),
      *[F(b, 'i', 1, 20) if b[-2:] in ('+0', '+4') else F(b, 'f', 0, 5) for b in BURSTS]],
     [('self.FiringMood', 'y'), ('self.FiringRange', 'y'), ('self.CurrentBurstMin', 'i'), ('self.CurrentBurstMax', 'i'),
      ('self.BurstDelayMin', 'f'), ('self.BurstDelayMax', 'f')],
     title='ATdBotPawn::SetAIFiringState', args=['mood', 'squared'], host='native:SetAIFiringState', shape=armed,
     code=[*RANGES, (0x120C8F0, 0x120C97A)], stubs=ARMED_CASTS)


# Which actors touch. The box of the first comes from its cylinder, as in the game.
def reach(v, r):
    for k in range(3):
        at = real(v[f'self.Location+{4 * k}'])
        v[f'other.Location+{4 * k}'] = bits(at + r.uniform(-1, 1) * (420, 420, 200)[k])
        v[f'cyl.Bounds+{4 * k}'] = v[f'cyl.LocalToWorld+{48 + 4 * k}'] = v[f'self.Location+{4 * k}']
        v[f'cyl.Bounds+{12 + 4 * k}'] = v['cyl.CollisionHeight' if k == 2 else 'cyl.CollisionRadius']
        v[f'ring.Bounds+{4 * k}'] = v[f'ring.LocalToWorld+{48 + 4 * k}'] = v[f'other.Location+{4 * k}']


def component_cast(name, *labels):
    def answer(m, this, args):
        at, = struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4, 4))
        return at if at in [m.objects[x] for x in labels] else 0
    return Stub(f'is a {name}', 0, answer)


for name, primary, note in (('touch_pickup', 'mesh', 'the other is a weapon on the ground: its primary component is a mesh without a shape'),
                            ('touch_cylinder', 'ring', 'the other moves with its cylinder')):
    case(name, 0xB93A80, 0xB93F01, 'src/core/actor_collision.cpp:2745',
         {'self': 'TdPlayerPawn', 'other': 'TdPickup', 'cyl': 'CylinderComponent', 'ring': 'CylinderComponent', 'mesh': 'SkeletalMeshComponent'},
         [*axes('self.Location', -4000, 4000), *axes('other.Location', -4000, 4000), F('cyl.CollisionRadius', 'f', 20, 60, far=False),
          F('cyl.CollisionHeight', 'f', 30, 100, far=False), F('ring.CollisionRadius', 'f', 20, 300, far=False),
          F('ring.CollisionHeight', 'f', 20, 100, far=False), F('ring.CollideActors', 'b', choices=[1, 1, 1, 0]),
          F('ring.BlockNonZeroExtent', 'b', choices=[1, 1, 1, 0]), F('mesh.CollideActors', 'b'), F('mesh.BlockNonZeroExtent', 'b'),
          F('self.bCollideActors', 'b', choices=[1]), F('other.bCollideActors', 'b', choices=[1, 1, 1, 0]),
          F('self.Physics', 'y', choices=[1, 2]), F('other.Physics', 'y', choices=[2, 0]), F('self.bStatic', 'b', choices=[0]), F('self.bCollideComplex', 'b', choices=[0]),
          F('self.Base', 'r:other', choices=[0, 0, 0, 1]), F('other.Base', 'r:self', choices=[0, 0, 0, 1]),
          F('other.Components[0]', 'r:ring', choices=[1]), F('other.Components[1]', 'r:mesh', choices=[1])] +
         [F(f'{c}.Bounds+{4 * k}', 'f', -4500, 4500) for c in ('cyl',) for k in range(6)] + [F(f'ring.Bounds+{4 * k}', 'f', -4500, 4500) for k in range(3)] +
         [F(f'{c}.LocalToWorld+{48 + 4 * k}', 'f', -4500, 4500) for c in ('cyl', 'ring') for k in range(3)],
         [('ret', 'b')], title='AActor::IsOverlapping', args=['&other', 0, 0], host_args=[], ret='b', shape=reach, host='touch', note=note,
         refs={'self.CollisionComponent': 'cyl', 'other.CollisionComponent': primary, 'cyl.Owner': 'self', 'ring.Owner': 'other', 'mesh.Owner': 'other'},
         arrays={'other.Components': 2}, globals={0x1FFBCA4: 0x3000, 0x1FFBF34: 0, 0x1FFBF38: 0, 0x1FFBF3C: 0},
         code=[(0xB5F760, 0xB5F763), (0xB5F7D0, 0xB5F7D3), (0xB52710, 0xB52730), (0xB900B0, 0xB900CD), (0xB8F170, 0xB8F18B),
               (0x4B6B70, 0x4B6C10), (0x695AC0, 0x695B70), (0x843280, 0x8432C5), (0xD33260, 0xD3362C)],
         stubs={0xB822C0: Stub('the WorldInfo', 0, lambda m, this, args: 0), 0xB92990: component_cast('CylinderComponent', 'cyl', 'ring'),
                0x7DC7B0: component_cast('PrimitiveComponent', 'cyl', 'ring', 'mesh'),
                0xD502F0: Stub('point against the mesh', 4, lambda m, this, args: 1)})


# Script turns the collision of a component on or off. The case plays the two arguments of the call.
def next_flag(m, this, args):
    n = m.log['asked'] = m.log.get('asked', 0) + 1
    m.uc.mem_write(args[1], struct.pack('<I', m.log['values']['collide' if n == 1 else 'block']))
    return 0


case('component_collision', 0xD32520, 0xD325FB, 'src/core/natives_engine.cpp:933', {'self': 'CylinderComponent', 'owner': 'TdPickup'},
     [F('collide', 'b'), F('block', 'b'), F('self.CollideActors', 'b'), F('self.BlockActors', 'b'), F('owner.bCollideActors', 'b'),
      F('owner.bBlockActors', 'b')],
     [('self.CollideActors', 'b'), ('self.BlockActors', 'b'), ('owner.bCollideActors', 'b'), ('owner.bBlockActors', 'b')],
     title='UPrimitiveComponent::SetActorCollision', args=['&frame', 0], host_args=['collide', 'block'], host='native:SetActorCollision',
     blocks={'frame': 32, 'code': 8}, readable=['code'], ignored={'frame+12': 'the place in the script'}, refs={'self.Owner': 'owner', 'frame+8': 'self', 'frame+12': 'code'},
     words={'code+0': 0x00162727}, globals={0x20504E0 + 4 * 0x27: 0xD32600},
     stubs={0xD32600: Stub('the next argument', 2, next_flag), 0xC169A0: Stub('attach again later', 0, lambda m, this, args: 0)})
