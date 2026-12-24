"""The nodes of the animation trees. Addresses, field names and thresholds only."""
import math
import struct
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub

CASES = []
CHILD = 'Engine.AnimNodeBlendBase.AnimBlendChild'
KINDS = {0x11F3660: 'TdBotPawn', 0x11C3390: 'TdPawn', 0x1211470: 'TdPawn', 0x410D50: 'PlayerController'}


def case(*a, **k):
    CASES.append(Case(*a, **k))


def stack(m, n=0):
    from unicorn import x86_const as ux
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4 + 4 * n, 4))[0]


def cast(yes=lambda m: 1):
    """Cast<T>(object): the object or nothing. The caller takes the argument from the stack."""
    return Stub('cast', 0, lambda m, this, args: stack(m) if stack(m) and yes(m) else 0)


BOT, PAWN, PLAYER = cast(), cast(), cast()
CASTS = {0x11F3660: BOT, 0x11C3390: PAWN}


def choice(name, pc, end, cls, objects, inputs, refs, code=(), stubs=None, title='', children=5, mapping=4, states=6,
           arrays_too=None, **k):
    """A node that chooses its child by a state of the pawn: UTdAnimNodeState::GetActiveState with the GetState of the class."""
    arrays = {'self.Children': children, **(arrays_too or {})}
    if mapping:
        arrays['self.StateMapping'] = mapping
        inputs = inputs + [F(f'self.StateMapping[{n}]', 'i', 0, states, far=False) for n in range(mapping)]
        k.setdefault('ignored', {'self.SavedEnum': 'ours passes the state on in the same call'})
    case(name, pc, end, 'src/core/animtree.cpp:2797', {'self': cls, 'pawn': 'TdBotPawn', **objects}, inputs, [('ret', 'i')],
         host='child', title=title, ret='i', refs={'self.TdPawnOwner': 'pawn', **refs}, arrays=arrays, elements={'self.Children': CHILD},
         code=list(code), stubs=stubs or {}, **k)


ACTIVE = (0x1210960, 0x12109C5)  # UTdAnimNodeState::GetActiveState


def state(name, cls, code, objects=None, inputs=(), refs=None, stubs=None, title='', **k):
    choice(name, *ACTIVE, cls, objects or {}, list(inputs), refs or {}, code, stubs, f'UTdAnimNodeState::GetActiveState with {title}', **k)


state('wall_state', 'TdAnimNodeAgainstWallState', [(0x120E450, 0x120E465)], inputs=[F('pawn.AgainstWallState', 'y', 0, 7)],
      title='UTdAnimNodeAgainstWallState::GetState')
state('walking_state', 'TdAnimNodeWalkingState', [(0x120E470, 0x120E485)], inputs=[F('pawn.CurrentWalkingState', 'y', 0, 7)],
      title='UTdAnimNodeWalkingState::GetState')
state('weapon_state', 'TdAnimNodeWeaponState', [(0x120E490, 0x120E4A5)], inputs=[F('pawn.WeaponAnimState', 'y', 0, 7)],
      title='UTdAnimNodeWeaponState::GetState')
state('weapon_type', 'TdAnimNodeWeaponTypeState', [(0x120E4B0, 0x120E4C6), (0x12B0900, 0x12B0914)], {'weapon': 'TdWeapon'},
      [F('pawn.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 7)], title='UTdAnimNodeWeaponTypeState::GetState')
MIND = {'anim': 'TdAIAnimationController'}
state('ai_animation', 'TdAnimNodeAiAnimationState', [(0x1210E50, 0x1210E80), (0x120CF60, 0x120CF70)], MIND,
      [F('pawn.myAnimationController', 'r:anim'), F('anim.AnimationState', 'y', 0, 7)], stubs=CASTS, title='UTdAnimNodeAiAnimationState::GetState')
state('cover_direction', 'TdAnimNodeCoverDirection', [(0x1210ED0, 0x1210F00), (0x120CFE0, 0x120CFF0)], MIND,
      [F('pawn.myAnimationController', 'r:anim'), F('anim.CoverDirection', 'y', 0, 7)], stubs=CASTS, title='UTdAnimNodeCoverDirection::GetState')
state('cover_state', 'TdAnimNodeCoverState', [(0x1210F00, 0x1210F46), (0x120CFD0, 0x120CFE0)], {**MIND, 'ai': 'TdAIController'},
      [F('pawn.myAnimationController', 'r:anim'), F('pawn.myController', 'r:ai'), F('ai.IsInCover', 'b'), F('anim.CoverState', 'y', 0, 7)],
      stubs=CASTS, title='UTdAnimNodeCoverState::GetState')
state('cover_type', 'TdAnimNodeCoverType', [(0x1210F50, 0x1210F82)], {'ai': 'TdAIController', 'cover': 'TdCover'},
      [F('pawn.myController', 'r:ai'), F('ai.CurrentCover', 'r:cover'), F('cover.CoverType', 'y', 0, 7)],
      stubs=CASTS, title='UTdAnimNodeCoverType::GetState')
choice('movement_state', 0x1210D40, 0x1210DC5, 'TdAnimNodeMovementState', {}, [
    F('self.bUseOldState', 'b'), F('pawn.OldMovementState', 'y', 0, 7), F('pawn.AnimationMovementState', 'y', 0, 7), F('pawn.MovementState', 'y', 0, 7)],
    {}, title='UTdAnimNodeMovementState::GetActiveState')
choice('aim_node_state', 0x1211110, 0x1211188, 'TdAnimNodeAimNodeState', MIND,
       [F('pawn.myAnimationController', 'r:anim'), F('anim.AimState', 'y', 0, 7)], {}, [(0x120CF70, 0x120CF80)], CASTS,
       title='UTdAnimNodeAimNodeState::GetActiveState', ignored={})

# UTdPawn::GetAimMode without a view, or the mode of the move alone. A weapon of type 1 is heavy.
MODES = {f'move{n}': 'TdMove:TdMove_Walking' for n in range(3)}
state('aim_mode', 'TdAnimNodeAimState', [(0x1210E80, 0x1210EC1), (0x12BA920, 0x12BAA50), (0x11F2D70, 0x11F2D76)], {'weapon': 'TdWeapon', **MODES},
      [F('self.bOnlyMoveMode', 'b'), F('pawn.MovementState', 'y', 0, 2), F('pawn.AgainstWallState', 'y', 0, 4), F('pawn.WeaponAnimState', 'y', 0, 4),
       F('pawn.MyWeapon', 'r:weapon'), F('weapon.WeaponType', 'y', 0, 2)] + [F(f'{m}.AimMode', 'y', 0, 4) for m in MODES],
      {f'pawn.Moves[{n}]': f'move{n}' for n in range(3)}, title='UTdAnimNodeAimState::GetState', arrays_too={'pawn.Moves': 3})

# The switches of two children: the first when the state is true.
SWITCH = (0x120E270, 0x120E282)


def switch(name, cls, code, objects=None, inputs=(), title='', **k):
    choice(name, *SWITCH, cls, objects or {}, list(inputs), {}, code, {**CASTS, 0x1211470: PAWN, 0x410D50: PLAYER},
           f'UTdAnimNodeSwitch::GetActiveState with {title}', children=2, mapping=0, ignored={}, **k)


switch('in_cover', 'TdAnimNodeIsInCoverSwitch', [(0x12111D0, 0x1211212), (0x120CFF0, 0x120CFFC)], MIND,
       [F('pawn.myAnimationController', 'r:anim'), F('anim.bIsInCover', 'b'), F('pawn.bDyingFromCover', 'b')], 'UTdAnimNodeIsInCoverSwitch::GetState')
switch('cinematic', 'TdAnimNodeCinematicSwitch', [(0x1214100, 0x1214136)], {'pc': 'TdPlayerController'},
       [F('pawn.Controller', 'r:pc'), F('pc.bCinematicMode', 'b')], 'UTdAnimNodeCinematicSwitch::GetState')


# The nodes that ask for a child in their tick. SetActiveMove(child, force) is answered, and the tick of the base class too.
def set_child(m, this, args):
    m.log['child'] = args[0]
    m.log['force'] = args[1]


TICK = {0x1210020: Stub('SetActiveMove', 2, set_child), 0x12117E0: Stub('tick of the base class', 2, lambda m, this, args: 0)}


def ticked(name, pc, end, cls, objects, inputs, refs, children, title, stubs=None, arrays=None, outputs=(('child', 'i'),), **k):
    case(name, pc, end, k.pop('ours', 'src/core/animtree.cpp:2797'), {'self': cls, 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', **objects},
         [F('dt', 'f', .001, .1)] + inputs, list(outputs), host=k.pop('host', 'child'), title=title, args=['dt', 'dt'], host_args=[],
         refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **refs}, arrays={'self.Children': children, **(arrays or {})},
         elements={'self.Children': CHILD}, stubs={**CASTS, 0x410D50: PLAYER, **TICK, **(stubs or {})}, **k)


ticked('forward_switch', 0x1212DA0, 0x1212DFF, 'TdAnimNodeDirSwitch', {}, [F('pawn.bGoingForward', 'b'), F('self.ActiveChildIndex', 'i', choices=[5]),
        # Only ours looks at the speed. Standing still must not hold back the flag.
        F('pawn.Velocity+0', 'f', choices=[0, bits(-310.5), bits(700.)]), F('pawn.Velocity+4', 'f', choices=[0, bits(12.25)])], {}, 2,
       'UTdAnimNodeDirSwitch::TickAnim with IsGoingForward', code=[(0x1212E00, 0x1212E26)])
BALANCE = {f'pawn.Moves[29]': 'balance'}
ticked('balance_walk', 0x12132B0, 0x1213346, 'TdAnimNodeBalanceWalk', {'balance': 'TdMove_Balance'},
       [F('balance.bIsInDangerMode', 'b'), F('balance.BalanceFactor', 'f', -1, 1)], BALANCE, 4, 'UTdAnimNodeBalanceWalk::TickAnim',
       {0x120E810: cast()}, {'pawn.Moves': 30})
YAWS = dict(edges=[0, 16384, -16384, 32768, -32768])
ticked('climb', 0x1213850, 0x1213943, 'TdAnimNodeClimb', {'climb': 'TdMove_Climb', 'pc': 'TdPlayerController'},
       [F('pawn.Controller', 'r:pc'), F('pc.Rotation+4', 'i', -40000, 40000, **YAWS), F('pawn.Rotation+4', 'i', -40000, 40000, **YAWS),
        F('pawn.RemoteViewYaw', 'i', -40000, 40000, **YAWS), F('climb.StartTurningAngle', 'i', 0, 20000), F('pawn.LadderType', 'y', 0, 2),
        F('pawn.bClimbDownFast', 'b'), F('pawn.bClimbLeftHand', 'b')], {'pawn.Moves[21]': 'climb'}, 8, 'UTdAnimNodeClimb::TickAnim',
       {0x1206AF0: cast()}, {'pawn.Moves': 22})


# One whole tick of a node that has weight: choose the child, start the blend, move it on. The script event of a node that
# gains weight is not part of the function.
BLEND = [(0x1210870, 0x121095B), (0x12117E0, 0x121189E), (0xCEE970, 0xCEEA4D), (0xCEDEF0, 0xCEDF3E), (0xCF13A0, 0xCF147E)]


def blend_shape(states, children, extra=None):
    def shape(v, r):
        n = v['self.ActiveChildIndex'] = r.randrange(children)
        for c in range(children):
            v[f'self.TargetWeight[{c}]'] = bits(float(c == n))
        if not real(v['self.BlendTimeToGo']) > 0:  # a blend that is over has its child at 1
            v['self.BlendTimeToGo'] = 0
            for c in range(children):
                v[f'self.Children[{c}].Weight'] = v[f'self.TargetWeight[{c}]']
        if states:
            v.update(zip([f'self.StateMapping[{c}]' for c in range(children - 1)], r.sample(range(states), children - 1)))
        if extra:
            extra(v, r)
    return shape


def whole(name, pc, end, cls, code, objects, inputs, refs=None, children=4, states=6, stubs=None, title='', ignored=None, arrays=None,
          enums=True, extra=None, times=('BlendWeight', 'BlendOutWeight'), **k):
    kids = range(children)
    blend = [F('self.BlendTimeToGo', 'f', 0, .8), F('self.ActiveChildIndex', 'i', 0, children - 1, far=False)]
    blend += [F(f'self.Children[{c}].Weight', 'f', 0, 1, far=False) for c in kids]
    fixed = [F(f'self.TargetWeight[{c}]', 'f', choices=[0]) for c in kids] + [F(f'self.Children[{c}].Anim', 'r:self', choices=[0]) for c in kids]
    fixed += [F('self.bPlayActiveChild', 'b', choices=[0]), F('self.bRelevant', 'b', choices=[1])]
    enum = [F('self.CurrentUsedEnum', 'i', 0, states - 1, far=False), F('self.PreviousUsedEnum', 'i', 0, states - 1, far=False)] if enums else []
    maps = [F(f'self.StateMapping[{c}]', 'i', 0, states - 1, far=False) for c in range(children - 1)] if enums else []
    lengths = [F(f'self.{t}[{c}]', 'f', 0, .8, far=False) for t in times for c in range(children - 1)]
    speed = [F('pawn.Velocity+0', 'f', -700, 700), F('pawn.Velocity+4', 'f', -700, 700)]
    tables, owner = ('BlendWeight', 'BlendOutWeight'), {}
    if k.pop('scaled', True):  # a class of Td, with its own times and the pawn
        speed.append(F('self.bScaleBlendTimeBySpeed', 'b'))
        owner = {'self.TdPawnOwner': 'pawn'}
    else:
        tables = ()
    outputs = [('self.BlendTimeToGo', 'f'), ('self.ActiveChildIndex', 'i')] + [(f'self.Children[{c}].Weight', 'f') for c in kids]
    outputs += [(f'self.TargetWeight[{c}]', 'f') for c in kids] + ([('self.CurrentUsedEnum', 'i'), ('self.PreviousUsedEnum', 'i')] if enums and not ignored else [])
    outputs += k.pop('more_outputs', [])
    sizes = {'self.Children': children, 'self.TargetWeight': children, **{f'self.{t}': children - 1 for t in tables}}
    if enums:
        sizes['self.StateMapping'] = children - 1
    case(name, pc, end, k.pop('ours', 'src/core/animtree.cpp:3099'), {'self': cls, 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', **objects},
         [F('dt', 'f', .001, .1, far=False)] + blend + fixed + enum + maps + lengths + speed + list(inputs), outputs, host='tick_node', title=title,
         args=['dt', 'dt'], host_args=['dt'], refs={**owner, 'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **(refs or {})},
         arrays={**sizes, **(arrays or {})}, elements={'self.Children': CHILD}, code=[*BLEND, *code], stubs={**CASTS, 0x1211470: PAWN, **(stubs or {})},
         globals={0x2020740: 0, **k.pop('more_globals', {})}, ignored=ignored if ignored is not None else {'self.SavedEnum': 'only the choice of the same tick reads it'},
         shape=blend_shape(states if enums else 0, children, extra), **k)


STATE = (0x12130E0, 0x1213142)
whole('walking_tick', *STATE, 'TdAnimNodeWalkingState', [ACTIVE, (0x120E470, 0x120E485), (0x120E240, 0x120E249)], {},
      [F('pawn.CurrentWalkingState', 'y', 0, 6), F('self.bUseCustomBlend', 'b', choices=[0])], title='UTdAnimNodeState::TickAnim')
whole('wall_tick', *STATE, 'TdAnimNodeAgainstWallState', [ACTIVE, (0x120E450, 0x120E465), (0x120E400, 0x120E435)], {},
      [F('pawn.AgainstWallState', 'y', 0, 6), F('self.bUseCustomBlend', 'b'), F('pawn.MovementState', 'y', 0, 12)],
      title='UTdAnimNodeState::TickAnim with UTdAnimNodeAgainstWallState::GetBlendValue')
MOVES = {f'move{n}': 'TdMove:TdMove_Walking' for n in range(6)}
whole('movement_tick', *STATE, 'TdAnimNodeMovementState', [(0x1210D40, 0x1210DC5), (0x1210DD0, 0x1210E42)], MOVES,
      [F('self.bUseCustomBlend', 'b'), F('self.bUseOldState', 'b'), F('pawn.OldMovementState', 'y', 0, 6), F('pawn.AnimationMovementState', 'y', 0, 6),
       F('pawn.MovementState', 'y', 0, 6)] + [F(f'{m}.AnimBlendTime', 'f', 0, .5, far=False) for m in MOVES],
      {f'pawn.Moves[{n}]': f'move{n}' for n in range(6)}, title='UTdAnimNodeState::TickAnim with UTdAnimNodeMovementState::GetBlendValue',
      arrays={'pawn.Moves': 6})
whole('aim_node_tick', *STATE, 'TdAnimNodeAimNodeState', [(0x1211110, 0x1211188), (0x1211190, 0x12111C5), (0x120CF70, 0x120CF90)], MIND,
      [F('self.bUseCustomBlend', 'b'), F('pawn.myAnimationController', 'r:anim'), F('anim.AimState', 'y', 0, 6), F('anim.AimStateBlendValue', 'f', 0, .5, far=False),
       F('self.SavedEnum', 'i', choices=[0])],
      title='UTdAnimNodeState::TickAnim with UTdAnimNodeAimNodeState::GetBlendValue',
      ignored={f'self.{n}UsedEnum': 'nothing reads it in this class' for n in ('Current', 'Previous')})
whole('switch_tick', 0x1213210, 0x12132A8, 'TdAnimNodeIsInCoverSwitch', [SWITCH, (0x12111D0, 0x1211212), (0x120CFF0, 0x120CFFC), (0x1210020, 0x12100AA)], MIND,
      [F('pawn.myAnimationController', 'r:anim'), F('anim.bIsInCover', 'b'), F('pawn.bDyingFromCover', 'b')], children=2, enums=False,
      stubs={0x11090D0: Stub('find the event StateSwitched', 3, lambda m, this, args: 0), 0x114AB80: Stub('run it', 3, lambda m, this, args: 0)},
      title='UTdAnimNodeSwitch::TickAnim', ignored={}, more_globals={0x2055850: 0, 0x2055854: 0},
      note='the script event StateSwitched is not sent by ours; only TdAnimNodeIsReloadingSwitch gives it a body, and no tree of chapters 0 and 1 has that node')


# The sequences.
SPEEDS = [F('self.ScalePlayRateBySpeed', 'b'), F('self.InversePlayRate', 'b'), F('self.ScalePlayRateType', 'y', 0, 5), F('self.BaseSpeed', 'f', 0, 700),
          F('self.ScaleByValue', 'f', .5, 2), F('self.RateMin', 'f', 0, 1), F('self.RateMax', 'f', .5, 4), F('pawn.bGoingForward', 'b'),
          F('pawn.Velocity+0', 'f', -700, 700), F('pawn.Velocity+4', 'f', -700, 700), F('pawn.Velocity+8', 'f', -1000, 500), F('pawn.AverageSpeed', 'f', 0, 700)]
RATE = [(0x1210200, 0x121038A)]
case('scale_play_rate', *RATE[0], 'src/core/animtree.cpp:3824', {'self': 'TdAnimNodeSequence', 'pawn': 'TdBotPawn'},
     [F('self.TdPawnOwner', 'r:pawn')] + SPEEDS, [('ret', 'f')], ret='f', title='UTdAnimNodeSequence::ScalePlayRate')


def fmod(m, this, args):
    y, x = m.x87(0), m.x87(1)
    return math.fmod(x, y) if y and math.isfinite(x) and y == y else math.nan


def floor(m, this, args):
    return math.floor(struct.unpack('<d', struct.pack('<II', stack(m), stack(m, 1)))[0])


def sequence_shape(v, r):
    length = max(real(v['clip.SequenceLength']), .1)
    v['clip.SequenceLength'] = bits(length)
    if r.random() < .5:  # near an end, or at the marks of a full playback
        v['self.CurrentTime'] = bits(r.choice([0., length, .04, .049, .94, .949]) + r.choice([0., .001, -.001]))
        v['self.bPlaying'] = 1


case('sequence_tick', 0x1220550, 0x122069F, 'src/core/animtree.cpp:3959',
     {'self': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', 'clip': 'AnimSequence'},
     [F('dt', 'f', .001, .1, far=False), F('weight', 'f', 0, 1), F('self.NodeTotalWeight', 'f', 0, 1), F('self.CurrentTime', 'f', 0, 3), F('self.AccualCurrentTime', 'f', 0, 3),
      F('self.Rate', 'f', -2, 2), F('clip.SequenceLength', 'f', .1, 3, far=False), F('clip.RateScale', 'f', .5, 2), F('mesh.GlobalAnimRateScale', 'f', .5, 2),
      F('self.bPlaying', 'b'), F('self.bLooping', 'b'), F('self.bForceFullPlayback', 'b'), F('self.bSnapToKeyFrames', 'b'), F('self.bLoopingWithNotify', 'b'),
      F('self.bHasLockedAnimation', 'b'), F('pawn.AnimLockRefCount', 'y', 0, 3), F('self.bCached', 'b', choices=[1]), F('self.bNoNotifies', 'b'), F('self.bRelevant', 'b'),
      F('self.NotifyWeightThreshold', 'f', 0, 1), F('self.SynchGroupName+0', 'i', choices=[0]), F('self.SynchGroupName+4', 'i', choices=[0]),
      F('self.bCauseActorAnimEnd', 'b', choices=[0]), F('self.bForceRefposeWhenNotPlaying', 'b', choices=[0]), F('mesh.bUseRawData', 'b'), F('pawn.Mesh', 'r:mesh')] + SPEEDS,
     [('self.CurrentTime', 'f'), ('self.PreviousTime', 'f'), ('self.AccualCurrentTime', 'f'), ('self.Rate', 'f'), ('self.bPlaying', 'b'), ('self.bHasLockedAnimation', 'b'),
      ('pawn.AnimLockRefCount', 'y')], host='tick_sequence', args=['dt', 'weight'],
     refs={'self.TdPawnOwner': 'pawn', 'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', 'self.AnimSeq': 'clip'}, arrays={'self.ParentNodes': 0, 'clip.Notifies': 0},
     code=[*RATE, (0xD02850, 0xD028CF), (0x12101B0, 0x12101F8), (0xD02FB0, 0xD031FB), (0xD02990, 0xD02C03), (0x41E0B0, 0x41E0CF), (0x120E040, 0x120E07C), (0xD028D0, 0xD0298D)],
     stubs={0x1311738: Stub('fmod', 0, fmod, '2'), 0x131172C: Stub('floor', 0, floor, 'd')}, globals={0x1F75D30: 0x3D088889}, shape=sequence_shape,
     title='UTdAnimNodeSequence::TickAnim with AdvanceBy, ScalePlayRate and OnAnimEnd', ignored={'self.CachedBoneAtoms+4': 'the pose of the last frame, ours keeps none in the node'})


# Blends that write the weights themselves.
def rand(m, this, args):
    seed = (m.log['values']['seed'] * 214013 + 2531011) & 0xFFFFFFFF
    return seed >> 16 & 32767


RAND, RAND_IMPORT = 0x131173E, 0x1A8B7C8  # the import of rand() leads to a jump of another import, answered here
whole('balance_tick', 0x12135C0, 0x121374E, 'TdAnimNodeBalanceBlend', [], {'balance': 'TdMove_Balance'},
      [F('seed', 'i', 0, 2000000000), F('self.RandomLeanTarget', 'f', -1, 1), F('self.RandomLean', 'f', -.5, .5), F('self.BalanceFactor', 'f', -1, 1),
       F('balance.BalanceFactor', 'f', -1, 1)], {'pawn.Moves[29]': 'balance'}, children=3, enums=False, arrays={'pawn.Moves': 30},
      stubs={0x120E810: cast(), RAND: Stub('rand', 0, rand)}, more_globals={RAND_IMPORT: RAND}, ignored={}, ours='src/core/animtree.cpp:2952',
      extra=lambda v, r: v.update({'self.BlendTimeToGo': 0}), more_outputs=[(f'self.{k}', 'f') for k in ('RandomLeanTarget', 'RandomLean', 'BalanceFactor')],
      title='UTdAnimNodeBalanceBlend::TickAnim')


def speed_shape(v, r):
    v['self.LastChannel'] = v['self.ActiveChildIndex']
    for n, x in enumerate(sorted(r.uniform(0, 800) for _ in range(5))):
        v[f'self.Constraints[{n}]'] = bits(x)
    if r.random() < .3:
        v['pawn.AverageSpeed'] = v[f'self.Constraints[{r.randrange(5)}]']


whole('speed_tick', 0xCEEA50, 0xCEEB83, 'TdAnimNodeBlendBySpeed', [(0x1213CE0, 0x1213D24), (0xCEEB90, 0xCEEBF8)], {},
      [F('self.LastChannel', 'i', 0, 3, far=False), F('self.BlendUpTime', 'f', 0, .5, far=False), F('self.BlendDownTime', 'f', 0, .5, far=False),
       F('self.BlendDownPerc', 'f', 0, .5, far=False), F('self.bUseAverageSpeed', 'b'), F('self.bUseAcceleration', 'b', choices=[0]), F('pawn.AverageSpeed', 'f', 0, 800),
       F('pawn.Velocity+8', 'f', -900, 400)] + [F(f'self.Constraints[{n}]', 'f', 0, 800) for n in range(5)], enums=False, children=4, times=(), extra=speed_shape,
      arrays={'self.Constraints': 5}, ignored={'self.Speed': 'nothing else reads it', 'self.LastChannel': 'ours asks the active child'}, scaled=False,
      title='UAnimNodeBlendBySpeed::TickAnim with UTdAnimNodeBlendBySpeed::CalcSpeed')

case('lean_tick', 0x12100B0, 0x121014A, 'src/core/animtree.cpp:4301', {'self': 'TdAnimNodeLean', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn'},
     [F('dt', 'f', .001, .1), F('self.InterpolatedCurveSteepness', 'f', -1, 1), F('pawn.CurveSteepness', 'f', -1, 1), F('pawn.InterpolatedSlope', 'f', -45, 45),
      F('self.CurrentProfileIndex', 'i', choices=[0])], [('self.Aim+0', 'f'), ('self.Aim+4', 'f'), ('self.InterpolatedCurveSteepness', 'f')], host='tick_aim',
     args=['dt', 'dt'], host_args=['dt'], refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn'}, stubs={**CASTS, 0xCEDEF0: Stub('give weight to the children', 2, lambda *a: 0)},
     code=[(0x1171A70, 0x1171B07)], globals={0x1F75D2C: bits(7.)}, thresholds=(.01,), title='UTdAnimNodeLean::TickAnim')


def aim_case(name, pc, end, cls, inputs, outputs, title, code=(), refs=None, objects=None, stubs=None, **k):
    case(name, pc, end, k.pop('ours', 'src/core/animtree.cpp:4281'), {'self': cls, 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', **(objects or {})},
         [F('dt', 'f', .001, .1, far=False), F('self.CurrentProfileIndex', 'i', choices=[0])] + inputs, outputs, host='tick_aim', host_args=['dt'], args=k.pop('args', ['dt', 'dt']),
         refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **(refs or {})}, code=list(code), title=title,
         stubs={**CASTS, 0xCEDEF0: Stub('give weight to the children', 2, lambda *a: 0), **(stubs or {})}, **k)


AIM = [('self.Aim+0', 'f'), ('self.Aim+4', 'f')]
ANGLE = dict(edges=[0, 16384, -16384, 32768, -32768])


def controller(m, this, args):
    """Cast to a class of controller: the one of the policeman is of TdAIController, the one of the player is not."""
    return stack(m) if stack(m) == m.objects['ai'] else 0


CONTROLLED = {0x11F1CE0: Stub('cast', 0, controller), 0xE09AC0: cast()}
LOOK = [F('pawn.Controller', 'r:ai'), F('pawn.Rotation+0', 'i', -2000, 2000), F('pawn.Rotation+4', 'i', -70000, 70000, **ANGLE), F('pawn.RemoteViewPitch', 'y', 0, 255),
        F('ai.AimingRotation+0', 'i', -16384, 16384, **ANGLE), F('ai.AimingRotation+4', 'i', -70000, 70000, **ANGLE)]
LEGS = [F('pawn.LegRotation', 'i', -70000, 70000, **ANGLE), F('pawn.GoBackLegAngleLimitMin', 'i', -16384, 0), F('pawn.GoBackLegAngleLimitMax', 'i', 0, 16384),
        F('pawn.MovementState', 'y', 0, 20)]
DIR = (0x1212E30, 0x1212FAC)
aim_case('dir_bone', *DIR, 'TdAnimNodeDirBone', LOOK + LEGS + [F('self.bUsePitch', 'b'), F('self.bInvertXAxis', 'b', choices=[0])], AIM, 'UTdAnimNodeDirBone::TickAnim, a policeman',
         objects={'ai': 'TdAIController'}, stubs=CONTROLLED)
aim_case('dir_bone_player', *DIR, 'TdAnimNodeDirBone', [F('pawn.Controller', 'r:pc'), F('pc.Rotation+0', 'i', -16384, 16384, **ANGLE)] + LOOK[1:4] + LEGS + [
         F('self.bUsePitch', 'b'), F('self.bInvertXAxis', 'b', choices=[0])], AIM, 'UTdAnimNodeDirBone::TickAnim, the player',
         objects={'pc': 'TdPlayerController'}, stubs={0x11F1CE0: cast(lambda m: 0)})
ROLLS = [F('pawn.Rotation+8', 'i', choices=[0]), F('ai.AimingRotation+8', 'i', choices=[0])]
STATE_OF_AIM = [F('ai.Rotation+0', 'i', -16384, 16384), F('ai.Rotation+4', 'i', -70000, 70000), F('pawn.myAnimationController', 'r:anim'), F('anim.AimState', 'y', 0, 2), F('ai.CurrentCover', 'r:cover')] + [
    F(f'cover.Direction+{4 * n}', 'f', -1, 1) for n in range(3)]
ROTATIONS = [(0x116E670, 0x116E6CE), (0x5FC880, 0x5FC8A5), (0x120CF70, 0x120CF77)]
UNIT = {'near': {k: 7e-5 for k in ('self.Aim+0', 'self.Aim+4', 'self.InterpolationValue')},
        'note': 'the direction of the cover can differ by one unit of angle, see vector_to_rot'}
WHO = {'ai': 'TdAIController', 'anim': 'TdAIAnimationController', 'cover': 'TdCover'}
aim_case('aim_angles', 0x1211E50, 0x121203B, 'TdAnimNodeAimOffset', LOOK + STATE_OF_AIM + ROLLS + [
         F('self.bManualAim', 'b', choices=[0]), F('self.bInterpolateHorizontalAiming', 'b', choices=[0])],
         AIM, 'UTdAnimNodeAimOffset::GetAim, not smoothed', code=ROTATIONS, objects=WHO, stubs=CONTROLLED, args=['&ret'], blocks={'ret': 8},
         ignored={f'ret+{n}': 'the same two numbers' for n in (0, 4)}, ours='src/core/animtree.cpp:4375', **UNIT)
aim_case('aim_follow', 0x1212040, 0x12121ED, 'TdAnimNodeAimOffset', LOOK + STATE_OF_AIM + [F('self.bInterpolateHorizontalAiming', 'b', choices=[1]), F('self.bAimSourceIsLegRotation', 'b'),
         F('pawn.LegRotation', 'i', -70000, 70000, **ANGLE), F('self.bManualAim', 'b', choices=[0]), F('only_wanted', 'i', choices=[1])] + ROLLS,
         [('self.WantedAiming+0', 'f')], 'UTdAnimNodeAimOffset::TickAnim, the wanted angle', code=ROTATIONS, objects=WHO, stubs=CONTROLLED,
         ignored={'self.DeltaTime': 'ours moves the angle in the same call'}, ours='src/core/animtree.cpp:4348', near={'self.WantedAiming+0': 7e-5}, note=UNIT['note'])
LAND = [F('self.Landed', 'f', 0, 1, far=False), F('self.IsLanding', 'b'), F('self.LandTimer', 'f', 0, 1.3, far=False)] + [
    F(f'self.{k}', 'f', choices=[bits(a), bits(b)]) for k, a, b in (('LandInto', .1, .3), ('LandOut', .4, .5), ('LandOverlap', .6, .3), ('OverlapSize', .12, .2))]
aim_case('land', 0x1213A50, 0x1213BBF, 'TdAnimNodeLandOffset', LAND, [('self.Aim+4', 'f'), ('self.Landed', 'f'), ('self.IsLanding', 'b'), ('self.LandTimer', 'f')],
         'UTdAnimNodeLandOffset::TickAnim', near={'self.Aim+4': 3e-7}, note='ours takes the sine of a float', ours='src/core/animtree.cpp:4360')
