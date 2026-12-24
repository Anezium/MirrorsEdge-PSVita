"""The moves that only the pursuit cop has: his jumps, his slide, his runs up a wall and his step back."""
import math
import struct
import cases as links
import cases_moves as mv
from bench import F, bits, real
from cases_moves import ABOVE, ABOVE_NOTE, AIR, BODY, FREE, LOCAL_TRACE, PLACE, QUIET_PHYSICS, SPEED, also, angles, asked, axes, fired, hits, off
from pcfn import Stub

CASTS = {0x11F3660: links.ROUTE_CASTS[0x11F3660], 0x11F1CE0: links.path_cast('TdAIController', 'bot')}
# His move is the one of his state, and he stands on no physics that ours runs in the same call.
STEP = F('dt', 'f', .001, .1, far=False)  # ours has no tick without time
HIS = [F('pawn.MovementState', 'y', choices=[2]), F('pawn.Physics', 'y', choices=[0])]
TICK = dict(host='bot_tick', pawn='TdBotPawn', refs={'pawn.Moves[2]': 'self'}, arrays={'pawn.Moves': 3}, stubs={**ABOVE, **CASTS}, note=ABOVE_NOTE)
SPED = [(f'pawn.{n}+{4 * k}', 'f') for n in ('Velocity', 'Acceleration') for k in range(3)]


def bot(name, pc, end, line, cls, inputs, outputs, title, **k):
    before = len(mv.CASES)
    mv.move(name, pc, end, f'src/core/me_parkour.cpp:{line}', cls, inputs, outputs, title, **k)
    CASES.extend(mv.CASES[before:])
    del mv.CASES[before:]


# Half of the inputs stand within one part in five hundred of the moment at which the rule turns.
def near_the_place(v, r):
    height = r.uniform(-50, 900)
    if r.random() < .5: height = -real(v['pawn.Velocity+8']) * real(v['self.AnticipationTime']) * r.uniform(.998, 1.002)
    v.update({'pawn.Location+8': bits(real(v['self.PreciseLocation+8']) + height)})


CASES = []
for name, pc, end, line, cls, where, flag in (('bot_jump_tick', 0x1207970, 0x12079F0, 2471, 'TdMove_BotJump', 0x11F2160, True),
                                              ('bot_leap_tick', 0x12079F0, 0x1207A6B, 2471, 'TdMove_JumpBot_Base', 0x11F2200, False)):
    bot(name, pc, end, line, cls,
        [STEP, *HIS, F('self.bAnticipating', 'b'), *([F('self.bDoAnticipation', 'b')] if flag else []), F('self.AnticipationTime', 'f', 0, 1.5), *axes('self.PreciseLocation', -5000, 5000), *PLACE, *SPEED, *QUIET_PHYSICS],
        fired('StartAnticipation'), f'U{cls}::TickMove', events=['StartAnticipation'], code=[(where, where + 0x2E)], shape=near_the_place, **TICK)

for name, pc, end, line, cls, empty in (('bot_jump_place', 0x11F7A50, 0x11F7BBE, 2363, 'TdMove_BotJump', 0), ('bot_leap_place', 0x11F7BC0, 0x11F7D59, 2363, 'TdMove_JumpBot_Base', 1)):
    bot(name, pc, end, line, cls, [*PLACE, *axes('node.Location', -5000, 5000), F('bot.MoveTarget', 'r:node', choices=[0, 1, 1, 1, 1] if empty else [1]), F('pawn.bCollideWorld', 'b'), *AIR, *hits(1)],
        [*[(f'ret+{4 * k}', 'f') for k in range(3)], ('pawn.bCollideWorld', 'b'), *asked(1)], f'U{cls}::GetPreciseLandingLocation', world=True, args=['&ret'], blocks={'ret': 12}, host='native_in_world:GetPreciseLandingLocation', pawn='TdBotPawn',
        note='' if empty else 'the PC stops with a fault when he has no MoveTarget: left out',
        **also(BODY, dict(objects={'bot': 'TdAIController', 'node': 'NavigationPoint'}, refs={'pawn.myController': 'bot'}, stubs={**CASTS}, code=[LOCAL_TRACE])))


def on_the_way(values, r):
    """A route that goes on in his way for some nodes, and then turns."""
    v = [real(values[f'pawn.VelocityDir2D+{4 * k}']) for k in range(2)]
    size = math.hypot(*v) or 1.
    if r.random() < .85:
        v = [x / size for x in v]
        values.update({f'pawn.VelocityDir2D+{4 * k}': bits(x) for k, x in enumerate(v)})
    at, straight = [real(values[f'pawn.Location+{4 * k}']) for k in range(2)], r.randint(0, 5)
    angle = math.atan2(v[1], v[0])
    for n in range(5):
        a, far = angle + (r.uniform(-.66, .66) if n < straight else r.uniform(-3, 3)), 200. * (n + 1) + r.uniform(-90, 90)
        if r.random() < .02:
            far = r.choice([0., 1e-5, 1e-4])
        values.update({f'n{n}.Location': bits(at[0] + far * math.cos(a)), f'n{n}.Location+4': bits(at[1] + far * math.sin(a))})


for count, more in ((5, ''), (1, '_short')):
    NODES = [f'n{i}' for i in range(5)][:count]
    bot('bot_landing_stretch' + more, 0x12406F0, 0x12408EC, 2383, 'TdMove_BotLanding',
        [*PLACE, *axes('pawn.VelocityDir2D', -1, 1, far=False)[:2], F('pawn.VelocityDir2D+8', 'f', choices=[0]), *[f for n in NODES for f in (*axes(f'{n}.Location', -5000, 5000)[:2], F(f'{n}.bIsSpecialMove', 'b'))],
         *[f for i, t in enumerate([*NODES[1:], 'n0']) for f in (F(f's{i}.MustJump', 'b'), F(f's{i}.End', f'r:{t}', choices=[0, 1, 1, 1, 1]))]],
        [('ret', 'f')], 'UTdMove_BotLanding::CalculateLandingStretch' + (', no route' if more else ''), args=(), ret='f', host='native:CalculateLandingStretch', pawn='TdBotPawn', shape=None if more else on_the_way,
        objects={'bot': 'TdAIController', **{n: 'NavigationPoint' for n in NODES}, **{f's{i}': ('TdReachSpec_Jump', 'TdMoveReachSpec')[i % 2] for i in range(count)}},
        refs={'pawn.Controller': 'bot', **{f'bot.RouteCache[{i}]': n for i, n in enumerate(NODES)}, **{f'{n}.PathList[0]': f's{i}' for i, n in enumerate(NODES)}},
        arrays={'bot.RouteCache': count, **{f'{n}.PathList': 1 for n in NODES}}, code=[(0xEAB0B0, 0xEAB0F4)],
        stubs={**CASTS, 0x12404E0: links.path_cast('TdReachSpec_Jump', 's0', 's2', 's4')})

bot('bot_jump_into_grab', 0x120C060, 0x120C11B, 2425, 'TdMove_JumpIntoGrabBot', [STEP, *HIS, *axes('self.PreciseLocation', -5000, 5000), *PLACE, *SPEED, *QUIET_PHYSICS],
    fired('PrepareForGrab'), 'UTdMove_JumpIntoGrabBot::TickMove', events=['PrepareForGrab'],
    shape=lambda v, r: v.update({f'pawn.Location+{4 * k}': bits(real(v[f'self.PreciseLocation+{4 * k}']) + r.uniform(-90, 90)) for k in range(2)}) if r.random() < .8 else None, **TICK)

bot('bot_slide_tick', 0x1208D20, 0x1208D6D, 2448, 'TdMove_SlideBot',
    [STEP, *HIS, *axes('self.startPos', -5000, 5000), F('self.DistanceToTravel', 'f', 0, 900), *PLACE, *axes('pawn.Velocity', -90, 90), *QUIET_PHYSICS],
    fired('AbortSlide'), 'UTdMove_SlideBot::TickMove', events=['AbortSlide'], code=[(0x11F8930, 0x11F89DF)],
    shape=lambda v, r: v.update({f'pawn.Location+{4 * k}': bits(real(v[f'self.startPos+{4 * k}']) + r.uniform(-450, 450)) for k in range(3)}), **TICK)

CLIP = [STEP, *HIS, F('self.bControlPawnMovement', 'b'), F('pawn.bIsUsingRootMotion', 'b'), *axes('self.PawnLocation', -5000, 5000), *axes('self.PawnRotation', -1, 1), F('self.VerticalTranslation', 'f', -50, 400),
        F('self.HorizontalTranslation', 'f', -50, 200), F('self.StartTime', 'f', 0, 900), F('self.EndTime', 'f', 0, 900), F('info.TimeSeconds', 'f', 0, 900), *PLACE, *SPEED, *axes('pawn.Acceleration', -2000, 2000), *QUIET_PHYSICS]


def in_the_clip(values, r):
    start, size = real(values['self.StartTime']), r.uniform(.05, 2)
    values.update({'self.EndTime': bits(start + size), 'info.TimeSeconds': bits(start + size * r.uniform(0, 1.1))})


def far(m, this, args):
    m.uc.mem_write(this + 0xE8, struct.pack('<3I', *args))
    m.uc.mem_write(this + m.layout.fields('TdBotPawn')['Floor'][0], struct.pack('<3f', 0, 0, 1))  # SetBase of nothing, 0x00c1549c in FarMoveActor
    return 1


ROSE = [*[(f'pawn.Location+{4 * k}', 'f') for k in range(3)], *SPED]
HOLD = also(BODY, dict(objects={'info': 'WorldInfo'}, refs={'pawn.WorldInfo': 'info'}))
bot('bot_wall_run_tick', 0x120BC00, 0x120BD67, 2432, 'TdMove_WallRunBot', [*CLIP, *mv.SHAPE, *axes('pawn.Floor', -1, 1)], [*ROSE, *[(f'pawn.Floor+{4 * k}', 'f') for k in range(3)]], 'UTdMove_WallRunBot::TickMove', shape=in_the_clip,
    **also(also(TICK, HOLD), dict(stubs={0xEEDBF0: Stub('AActor::SetLocation', 3, far)})))
bot('bot_heave_tick', 0x120BD80, 0x120BF63, 2432, 'TdMove_StandGrabHeaveBot', [*CLIP, *mv.SHAPE], ROSE, 'UTdMove_StandGrabHeaveBot::TickMove', shape=in_the_clip,
    globals={0x1FFBCA4: 0x3000}, **also(also(TICK, HOLD), dict(stubs=FREE)))
bot('bot_get_distance', 0x11F8AC0, 0x11F8B90, 2455, 'TdMove_BotPursuitGetDistance',
    [STEP, *HIS, F('self.MoveActiveTime', 'f', 0, .6), *[F(f'self.{n}', 'i', -32768, 32768) for n in ('InitialPawnRotationYaw', 'DeltaPawnRotationYaw', 'InitialLegRotationYaw', 'DeltaLegRotationYaw')], *angles('pawn.Rotation'), F('pawn.LegRotation', 'i', -32768, 32768),
     F('info.TimeDilation', 'f', choices=[bits(1.), bits(1.), bits(.3), 0]), F('game.PauseGameSpeed', 'f', choices=[0, 0, bits(.3)])],
    [*[(f'pawn.Rotation+{4 * k}', 'i') for k in range(3)], ('pawn.LegRotation', 'i')], 'UTdMove_BotPursuitGetDistance::TickMove', globals={0x1FFBCA4: 0x3000},
    **also(TICK, dict(objects={'info': 'WorldInfo', 'game': 'TdGameInfo'}, refs={'pawn.WorldInfo': 'info', 'info.Game': 'game', 'game.WorldInfo': 'info'}, code=[(0xEEDEE0, 0xEEDF04), (0xEEF970, 0xEEFA11)],
                      stubs={**FREE, 0xB822C0: Stub('the world info', 0, lambda m, this, args: m.objects['info'])})))
