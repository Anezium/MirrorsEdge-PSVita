"""The moves of the policemen: turning in a run, the blow, the fall, the stop. Read at the end of cases.py."""
from cases import *
from cases import axes, logged, BenchFailure, NAME, SINES, SINE_TABLE, case, path_cast, vector, zero

SET_MOVE = {0x20555D0: 0x1010, 0x20555D4: 0}
NAME[0x1010] = 'SetMove'


def script_call(m, this, args):
    """A script function, run: counted, with the first byte of what it is given."""
    name = NAME[args[0]]
    m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
    if args[1]:
        m.log['given.' + name] = m.uc.mem_read(args[1], 1)[0]


def can_do_move(m, this, args):
    m.log['event.CanDoMove'] = m.log.get('event.CanDoMove', 0) + 1
    m.log['given.CanDoMove'] = args[0] & 0xFF
    return m.log['values']['answer.CanDoMove']


def set_rotation(m, this, args):
    m.uc.mem_write(m.objects['pawn'] + m.layout.fields('TdBotPawn')['Rotation'][0], struct.pack('<3I', *args))
    return 1


SCRIPT = {0x11090D0: Stub('find a script function', 3, lambda m, this, args: args[0] if args[0] in NAME else m.stop(f'unknown name {args[0]:x}')),
          0xB8E5D0: Stub('run a script function', 3, script_call), 0x114AB80: Stub('run a script function', 3, script_call)}
IS_POLICEMAN = {0x11F3660: path_cast('policeman', 'pawn')}


def run_back(v, r):
    """A goal somewhere round him, often the end of the order, at a distance and an angle near the limits."""
    if r.random() < .1:
        return
    yaw = (v['pawn.Rotation+4'] ^ 0x80000000) - 0x80000000
    turn = r.choice((90, 125, 180, -90, -125, r.uniform(-180, 180))) + r.choice((0, 0, r.uniform(-1, 1)))
    a, d = (yaw * 360 / 65536 + turn) * math.pi / 180, r.choice((99., 100., 101., 400., r.uniform(5, 2000)))
    end = 'goal.Location' if v['bot.MoveGoal'] else 'bot.MovePoint'
    same = r.random() < .6
    for k, x in enumerate((math.cos(a) * d, math.sin(a) * d, r.choice((0., r.uniform(-80, 80))))):
        v[f'point+{4 * k}'] = bits(real(v[f'pawn.Location+{4 * k}']) + x)
        if same:
            v[f'{end}+{4 * k}'] = v[f'point+{4 * k}']
    if r.random() < .8:
        v.update({'pawn.CurrentWalkingState': 4, 'pawn.bIsWalking': 0, 'pawn.MovementState': 1, 'answer.CanDoMove': 1})


RUNNER = [*axes('point', -5000, 5000), F('away', 'f', 0, 2000, edges=[100]), *axes('pawn.Location', -5000, 5000), *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)],
          F('pawn.CurrentWalkingState', 'y', 0, 5), F('pawn.bIsWalking', 'b'), F('pawn.bRunPastNode', 'b'), F('pawn.MovementState', 'y', 0, 3),
          F('bot.MoveGoal', 'r:goal'), *axes('goal.Location', -5000, 5000), *axes('bot.MovePoint', -5000, 5000), F('bot.bFirstMoveTowards', 'b'), F('answer.CanDoMove', 'i', choices=[0, 1])]
RUN = {'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'goal': 'PathNode'}
case('turn_running', 0x1234440, 0x1234654, 'src/core/me_path.cpp turn_running', RUN, RUNNER,
     [('ret', 'b'), ('pawn.bRunPastNode', 'b'), *[(f'{a}.{n}', t) for n in ('CanDoMove', 'SetMove') for a, t in (('event', 'i'), ('given', 'i'))]],
     title='ATdBotPawn::UpdateTurnRunning (our name), the turn-around in a run', this='pawn', args=['&point', 'away'], host_args=[], ret='b', shape=run_back,
     refs={'pawn.myController': 'bot'}, blocks={'point': 12}, code=[(0x12B1730, 0x12B1742), (0x116E670, 0x116E6CE), (0xB516F0, 0xB5172E), (0xEEDC10, 0xEEDC26)],
     stubs={**SCRIPT, 0x12337C0: Stub('CanDoMove', 1, can_do_move)}, globals=SET_MOVE)
case('turn_running_tick', 0x120B770, 0x120B7F4, 'src/core/me_path.cpp me_tick_bot_gait', {'self': 'TdMove_BotTurnRunning', 'pawn': 'TdBotPawn', 'bot': 'TdAIController'},
     [F('dt', 'f', .001, .1, far=False), F('self.RotationCompensationRate', 'f', -200, 200, far=False), F('pawn.bIsUsingRootRotation', 'b'), F('pawn.LegRotation', 'i', -70000, 70000),
      *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)], F('pawn.MovementState', 'y', choices=[44])],
     [*[(f'pawn.Rotation+{4 * k}', 'i') for k in range(3)], ('pawn.LegRotation', 'i')], title='UTdMove_BotTurnRunning::PrePerformPhysics', args=['dt'], host='bot_gait',
     refs={'self.PawnOwner': 'pawn', 'pawn.myController': 'bot'}, stubs={**IS_POLICEMAN, 0x1206DF0: Stub('the parent', 1, zero), 0xEEF970: Stub('SetRotation', 3, set_rotation)},
     note='the parent function is answered')


def in_full_run(v, r):
    run_back(v, r)
    if math.dist(*([real(v[f'{a}+{4 * k}']) for k in range(3)] for a in ('point', 'pawn.Location'))) < 150:
        v['point+0'] = bits(real(v['pawn.Location+0']) + 400.)
    v['away'] = bits(400.)


STEP = {'pawn.ThisTick': ('f', 1 / 30), 'pawn.Physics': ('y', 1), 'pawn.Velocity+0': ('f', 500.), 'pawn.AnimationWalkSpeed': ('f', 150.), 'pawn.AnimationRunSpeed': ('f', 500.),
        **{f'bot.{k}': ('b', 0) for k in ('bForceMoveTowardToReturn', 'bMoveJustFinished', 'bClearFirstMoveTowards', 'bWaitForRotation', 'bIsWalkingToNode', 'bAdjusting',
                                         'HaltAfterMoveToGoal', 'IsMovingToCover')},
        **{f'pawn.{k}': ('b', 0) for k in ('bAIIgnoreMoveInput', 'bHasStoppedAtFinalGoal')}}
case('turn_running_step', 0x1234440, 0x1234654, 'src/core/me_path.cpp walk_toward', RUN,
     [F(x.key, x.kind, choices=[4]) if x.key.endswith('WalkingState') else F(x.key, x.kind, choices=[1]) if x.key.endswith('MovementState') else F(x.key, x.kind, choices=[0]) if x.key == 'pawn.bIsWalking' else
      F(x.key, x.kind, choices=[1]) if x.key == 'answer.CanDoMove' else F(x.key, x.kind, -5000, 5000, far=False) if 'Location' in x.key or 'point+' in x.key else x for x in RUNNER] +
     [F(k, t, choices=[bits(x) if t == 'f' else x]) for k, (t, x) in STEP.items()],
     [(f'{a}.{n}', 'i') for n in ('CanDoMove', 'SetMove') for a in ('event', 'given')], title='the turn-around in a run, asked by the whole step of ours', this='pawn', args=['&point', 'away'], host='step_scripts', host_args=[], ret='b',
     shape=in_full_run, refs={'pawn.myController': 'bot', 'pawn.Controller': 'bot', 'bot.Pawn': 'pawn'}, blocks={'point': 12}, code=[(0x12B1730, 0x12B1742), (0x116E670, 0x116E6CE), (0xB516F0, 0xB5172E), (0xEEDC10, 0xEEDC26)],
     stubs={**SCRIPT, 0x12337C0: Stub('CanDoMove', 1, can_do_move)}, globals=SET_MOVE, ignored={'pawn.bRunPastNode': 'compared in turn_running'})


# The blow, the fall, the stop.
NAME.update({0x1011: 'TestHit', 0x1012: 'TriggerHitPlayer', 0x1013: 'TriggerHit', 0x1014: 'OnAfterFirstAnimation', 0x1015: 'CloseToGround'})


def test_hit(m, this, args):
    m.log['event.TestHit'] = m.log.get('event.TestHit', 0) + 1
    return m.log['values']['answer.TestHit']


ATTACK = {'RotationSpeed': 0x18, 'RotationLimitAngle': 0x1C, 'HitDetectionStartTime': 0x20, 'PredictionTime': 0x24, 'PredictionWeight': 0x28}
A = {k: f'self.AttackProperties+{v}' for k, v in ATTACK.items()}


def blow(v, r):
    """She is near him, often in front, at angles near the limit of the turn."""
    if r.random() < .1:
        return
    yaw = (v['pawn.Rotation+4'] ^ 0x80000000) - 0x80000000
    a = yaw * math.pi / 32768 + r.choice((r.uniform(-.05, .05), r.uniform(-math.pi, math.pi), math.acos(-.44807) + r.uniform(-1e-3, 1e-3)))
    d = r.choice((0., 1e-5, r.uniform(20, 300)))
    if r.random() < .8:
        v['pawn.Rotation+0'] = 0
    for k, x in enumerate((math.cos(a) * d, math.sin(a) * d, r.choice((0., r.uniform(-60, 60))))):
        v[f'enemy.Location+{4 * k}'] = bits(real(v[f'pawn.Location+{4 * k}']) + x)
        for f in ('EnemyStartLocation', 'PredictedEnemyLocation'):
            v[f'self.{f}+{4 * k}'] = bits(real(v[f'enemy.Location+{4 * k}']) + r.uniform(-150, 150))
    if r.random() < .6:
        v.update({A['PredictionTime']: bits(-.1), A['RotationSpeed']: bits(360.), A['RotationLimitAngle']: bits(180.)})


TURNED = [(f'{a}+{4 * k}', 'i') for a in ('pawn.Rotation', 'self.WantedRotation') for k in range(3)]
case('melee_turn', 0x120ACC0, 0x120B3AB, 'src/core/me_parkour.cpp tick_bot_melee', {'self': 'TdMove_BotMelee', 'pawn': 'TdBotPawn', 'bot': 'TdAIController', 'enemy': 'TdPlayerPawn'},
     [F('dt', 'f', .001, .1, far=False), F('self.MoveActiveTime', 'f', 0, 2, edges=[.3], far=False), *[x for a in ('pawn.Location', 'enemy.Location', 'self.EnemyStartLocation', 'self.PredictedEnemyLocation') for x in axes(a, -5000, 5000)],
      *[F(k, 'i', -70000, 70000) for k, _ in TURNED], F('pawn.LegRotation', 'i', -70000, 70000), F(A['RotationSpeed'], 'f', 0, 720, far=False), F(A['RotationLimitAngle'], 'f', 0, 360, far=False),
      F(A['HitDetectionStartTime'], 'f', -1, 1), F(A['PredictionTime'], 'f', -.1, 1), F(A['PredictionWeight'], 'f', 0, 1), F('answer.TestHit', 'i', choices=[0, 1]), F('self.DrawDebug', 'b', choices=[0])],
     [*TURNED, ('pawn.LegRotation', 'i'), (A['PredictionTime'], 'f'), *[(f'self.PredictedEnemyLocation+{4 * k}', 'f') for k in range(3)],
      *[(f'event.{n}', 'i') for n in ('TestHit', 'TriggerHitPlayer', 'TriggerHit', 'OnAfterFirstAnimation')]],
     title='UTdMove_BotMelee::PrePerformPhysics', args=['dt'], shape=blow, refs={'self.PawnOwner': 'pawn', 'pawn.myController': 'bot', 'bot.myEnemy': 'enemy'},
     code=[(0x11F89E0, 0x11F8AB5), (0x116E670, 0x116E6CE), (0x1172060, 0x117208E), (0x4A0D70, 0x4A0F10), (0x4250E0, 0x42519E), (0xEEDC30, 0xEEDC93)], tables={SINES: SINE_TABLE},
     stubs={**IS_POLICEMAN, 0x1206DF0: Stub('the parent', 1, zero), 0x11C3390: path_cast('player', 'enemy'), 0xEEF970: Stub('SetRotation', 3, set_rotation), 0x11F2410: Stub('TestHit', 0, test_hit),
            0x11F23B0: logged('TriggerHitPlayer'), 0x11F23E0: logged('TriggerHit'), 0x11F2450: logged('OnAfterFirstAnimation')},
     note='the parent function is answered; the lines of DrawDebug are not drawn by ours')


def ground(m, this, args):
    hit, source, end, start, flags, extent, light = args
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, x in enumerate(vector(m, at)):
            m.log[f'trace.{name}+{4 * k}'] = x
    m.log['trace.flags'] = flags | 0x400  # 00C14910 adds it
    if source != m.objects['pawn'] or light:
        raise BenchFailure('the trace has another source')
    if not m.log['values']['hit']:
        return 1
    m.uc.mem_write(hit + 8, struct.pack('<3I', *vector(m, start)[:2], m.log['values']['ground']))
    return 0


def falling(v, r):
    if r.random() < .9:
        feet, speed = real(v['pawn.Location+8']) - real(v['cylinder.CollisionHeight']), r.choice((-600., -1000., r.uniform(-1500, -1)))
        v['pawn.Velocity+8'], v['hit'] = bits(speed), int(r.random() < .9)
        v['ground'] = bits(feet + r.choice((speed / 2 + r.choice((0., r.uniform(-2, 2))), -r.uniform(0, 500))))


case('falling_bot', 0x1207800, 0x120796C, 'src/core/me_parkour.cpp tick_bot_fall', {'self': 'TdMove_FallingBot', 'pawn': 'TdBotPawn', 'cylinder': 'CylinderComponent'},
     [F('dt', 'f', .001, .1), F('self.bPrepareLanding', 'b', choices=[0, 0, 0, 1]), F('pawn.Velocity+8', 'f', -1500, 300), *axes('pawn.Location', -5000, 5000), F('cylinder.CollisionHeight', 'f', 40, 100),
      F('hit', 'b'), F('ground', 'f', -6000, 5000)],
     [('event.CloseToGround', 'i'), ('trace.flags', 'i'), *[(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)]],
     title='UTdMove_FallingBot::PrePerformPhysics', args=['dt'], shape=falling, refs={'self.PawnOwner': 'pawn', 'pawn.CylinderComponent': 'cylinder'},
     stubs={0x1206DF0: Stub('the parent', 1, zero), 0x11F21B0: logged('CloseToGround'), 0xC14910: Stub('a line in the world', 7, ground)}, globals={0x1FFBCA4: 0},
     note='the parent function and the line are answered; ours asks for the height of the line that it wants')


def stopping(v, r):
    """One tick of a stop: his speed is a little beside the way he looks."""
    v['pawn.ThisTick'] = v['dt']
    if r.random() < .9:
        a, s = r.uniform(-math.pi, math.pi), r.choice((r.uniform(1, 600), 500.))
        b = a + r.choice((0., math.radians(20), r.uniform(-1, 1)))
        for k, f in enumerate((math.cos, math.sin)):
            v[f'pawn.Velocity+{4 * k}'], v[f'pawn.VelocityDir+{4 * k}'], v[f'pawn.DirectionOfMovement+{4 * k}'] = bits(f(a) * s), bits(f(a)), bits(f(b))
        for f in ('Velocity', 'VelocityDir', 'DirectionOfMovement'):
            v[f'pawn.{f}+8'] = 0


case('bot_stop_tick', 0x11FDFD0, 0x11FE0C5, 'src/core/me_path.cpp me_tick_bot_gait', {'self': 'TdMove_BotStop', 'pawn': 'TdBotPawn', 'bot': 'TdAIController'},
     [F('dt', 'f', .005, .1, far=False), F('pawn.ThisTick', 'f', .005, .1, far=False), F('pawn.MovementState', 'y', choices=[41]), F('self.bStopAnimationStarted', 'b'), F('self.bUseLegRotation', 'b'), F('self.bUsePawnRotation', 'b'),
      F('self.TimeIntoRotation', 'f', 0, 1, far=False), F('self.RotationTime', 'f', .1, 1, far=False), *[F(f'self.{k}', 'i', -40000, 40000) for k in ('DeltaLegRotationYaw', 'InitialLegRotationYaw', 'DeltaPawnRotationYaw', 'InitialPawnRotationYaw')],
      *[F(f'pawn.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)], F('pawn.LegRotation', 'i', -70000, 70000), *[x for f, m in (('Velocity', 600), ('VelocityDir', 1), ('DirectionOfMovement', 1)) for x in axes(f'pawn.{f}', -m, m, far=False)],
      F('pawn.bIsSlowWalking', 'b'), F('pawn.bIsWalking', 'b'), F('pawn.DeltaRotation', 'i', -1400, 1400, edges=[200, -200]), F('pawn.AnimationWalkSpeed', 'f', 100, 200, far=False), F('pawn.AnimationRunSpeed', 'f', 350, 600, far=False),
      *[F(f'pawn.{k}', 'f', .1, 1, far=False) for k in ('StandToWalk', 'WalkToRun', 'RunToWalk')], F('bot.bUseMomentum', 'b')],
     [('self.TimeIntoRotation', 'f'), *[(f'pawn.Rotation+{4 * k}', 'i') for k in range(3)], ('pawn.LegRotation', 'i'), *[(f'pawn.Acceleration+{4 * k}', 'f') for k in range(3)]],
     title='UTdMove_BotStop::PrePerformPhysics', args=['dt'], host='bot_gait', shape=stopping, refs={'self.PawnOwner': 'pawn', 'pawn.myController': 'bot'}, code=[(0x1235300, 0x12355D4)],
     stubs={**IS_POLICEMAN, 0x11FCE10: Stub('the parent', 1, zero), 0xEEF970: Stub('SetRotation', 3, set_rotation)}, globals={0x1F75D44: 200}, near={f'pawn.Acceleration+{4 * k}': .02 for k in range(3)},
     note='with the acceleration of the step, 01235300; the parent function is answered')


def neighbours(v, r):
    for n in range(2):
        a, d = r.uniform(-math.pi, math.pi), r.choice((20., 49.99, 50., 50.01, r.uniform(0, 120)))
        for k, f in enumerate((math.cos, math.sin)):
            v[f'pawn{n}.Location+{4 * k}'] = bits(real(v[f'point+{4 * k}']) + f(a) * d)
        if r.random() < .6:
            v[f'pawn{n}.VelocityMagnitude2D'] = 0


case('colleague_stands', 0x1247790, 0x124783B, 'src/core/me_navigation.cpp me_colleague_stands_at',
     {'manager': 'TdAIManager', 'self': 'TdAIController', **{f'bot{n}': 'TdAIController' for n in range(2)}, **{f'pawn{n}': 'TdBotPawn' for n in range(2)}},
     [*axes('point', -5000, 5000), *[F(f'bot{n}.bIsImmobile', 'b') for n in range(2)], *[F(f'pawn{n}.VelocityMagnitude2D', 'f', 0, 500) for n in range(2)], *[x for n in range(2) for x in axes(f'pawn{n}.Location', -5000, 5000)]],
     [('ret', 'b')], title='ATdAIManager::IsPointOccupied (our name), a colleague stands there', this='manager', args=['&point', '&self'], host_args=[], ret='b', shape=neighbours, arrays={'manager.AIControllers': 3},
     refs={'manager.AIControllers[0]': 'bot0', 'manager.AIControllers[1]': 'self', 'manager.AIControllers[2]': 'bot1', 'self.AIManager': 'manager',
           **{f'bot{n}.{k}': f'pawn{n}' for n in range(2) for k in ('Pawn', 'myPawn')}}, blocks={'point': 12})
