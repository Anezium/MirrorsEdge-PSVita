"""The functions under the bench. Addresses, field names and thresholds only."""
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub
import hulls
import math, struct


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
