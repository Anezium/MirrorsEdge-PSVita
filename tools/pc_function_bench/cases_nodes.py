"""Nodes of the animation trees, controls of the bones, sequence actions, sounds and HUD effects. Addresses, field names and
thresholds only."""
import struct
import cases_anim as anim
from bench import Case, F, bits, real
from cases_anim import CHILD, IS_CLIP, RAND, RAND_IMPORT, cast
from pcfn import Stub

CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


# The memory manager of the PC: an object whose table holds "give back". An array that grows takes a place in the block `room`.
MANAGER = 0x0F000300
ALLOCATOR = {'tables': {MANAGER: struct.pack('<5I', MANAGER + 4, 0, 0, 0x404330, 0x404320)}, 'globals': {0x2018708: MANAGER, 0x1F78AA0: 0}}


def grow(m, this, args):
    data, num, _ = struct.unpack('<3i', m.uc.mem_read(this, 12))
    if not data:
        at = m.log['room'] = m.log.get('room', m.spans_by_label['room'] - 64) + 64
        data = at
    m.uc.mem_write(this, struct.pack('<3i', data, num + args[0], 16))
    return num


ROOM = {0x40ADC0: Stub('grow an array', 3, grow), 0x404320: Stub('give memory back', 1, lambda *a: 0)}


def rand(m, this, args):
    seed = m.log['seed'] = (m.log.get('seed', m.log['values']['seed']) * 214013 + 2531011) & 0xFFFFFFFF
    return seed >> 16 & 32767


CHANCE = {'stubs': {RAND: Stub('rand', 0, rand)}, 'globals': {RAND_IMPORT: RAND}}
NAMES = range(3)
STARTED = [('CurrentTime', 'f'), ('PreviousTime', 'f'), ('Rate', 'f'), ('bPlaying', 'b'), ('bLooping', 'b')]
RANDOM = [F('seed', 'i', 0, 2000000000, far=False), F('self.ActiveChildIndex', 'i', 0, 2, far=False), F('self.bCallPlayOnChild', 'b', choices=[1, 1, 0]), F('self.bRunOnce', 'b', choices=[0, 0, 0, 1]),
          F('self.BlendTimeToGo', 'f', 0, .2, far=False), F('self.bPlayActiveChild', 'b', choices=[0])]
for n in NAMES:
    RANDOM += [F(f'self.RandomInfo[{n}].Chance', 'f', 0, 1, far=False)] + [F(f'self.RandomInfo[{n}].LoopCount{k}', 'y', 0, 3) for k in ('Min', 'Max', '')]
    RANDOM += [F(f'self.Children[{n}].Weight', 'f', 0, 1, far=False), F(f'self.TargetWeight[{n}]', 'f', 0, 1, far=False)]
    RANDOM += [F(f'clip{n}.{k}', 'b', choices=[0]) for k in ('bLoopingWithNotify', 'bForceRefposeWhenNotPlaying', 'bCauseActorAnimPlay')]
PICKED = [('self.ActiveChildIndex', 'i'), ('self.BlendTimeToGo', 'f')] + [
    x for n in NAMES for x in [(f'self.RandomInfo[{n}].LoopCount', 'y'), (f'self.Children[{n}].Weight', 'f'), (f'self.TargetWeight[{n}]', 'f')] + [(f'clip{n}.{k}', t) for k, t in STARTED]]
RANDOMS = dict(refs={'self.SkelComponent': 'mesh', 'mesh.Owner': 'pawn', **{f'self.Children[{n}].Anim': f'clip{n}' for n in NAMES}}, blocks={'room': 256}, readable=['room'], scratch={'room': 256},
               arrays={'self.Children': 3, 'self.TargetWeight': 3, 'self.RandomInfo': 3, 'self.BlendWeight': 0, 'self.BlendOutWeight': 0},
               elements={'self.Children': CHILD, 'self.RandomInfo': 'TdGame.TdAnimNodeRandom.TdRandomAnimInfo'}, host='random_clip', host_args=[],
               globals={**ALLOCATOR['globals'], **CHANCE['globals']}, tables=ALLOCATOR['tables'])
RANDOM_CODE = [(0x1210020, 0x12100AA), (0xCF13A0, 0xCF147E), (0x120DFD0, 0x120E016), (0xD02C10, 0xD02C8C)]
KIND = {'self': 'TdAnimNodeRandom', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', **{f'clip{n}': 'TdAnimNodeSequence' for n in NAMES}}
def one_child(v, r):
    for n in NAMES:
        v[f'self.TargetWeight[{n}]'] = bits(float(n == v['self.ActiveChildIndex']))


case('random_clip', 0x12122A0, 0x1212533, 'src/core/animtree.cpp:choose_next_clip', KIND, RANDOM + [F('ended', 'i', choices=[0xFFFFFFFF])], PICKED, code=RANDOM_CODE,
     stubs={**IS_CLIP, **ROOM, **CHANCE['stubs']}, title='UTdAnimNodeRandom::ChooseNextAnimation', shape=one_child, **RANDOMS)


def ended_clip(v, r):
    one_child(v, r)
    v['ended'] = v['self.ActiveChildIndex'] if r.random() < .8 else r.randrange(3)


case('random_clip_over', 0x1212210, 0x121229A, 'src/core/animtree.cpp:end_random_clip', KIND, RANDOM + [F('ended', 'i', 0, 2, far=False)], PICKED,
     code=[(0x12122A0, 0x1212533), *RANDOM_CODE], stubs={**IS_CLIP, **ROOM, **CHANCE['stubs'], 0xCEDFE0: Stub('tell the parents', 3, lambda *a: 0)},
     title='UTdAnimNodeRandom::OnChildAnimEnd', shape=ended_clip, args=[lambda m: m.objects[f'clip{m.log["values"]["ended"]}'], 0, 0], **RANDOMS)
case('random_start', 0x1214370, 0x1214394, 'src/core/animtree.cpp:choose_next_clip', KIND, RANDOM + [F('ended', 'i', choices=[0xFFFFFFFF])], PICKED,
     code=[(0x12122A0, 0x1212533), *RANDOM_CODE], stubs={**IS_CLIP, **ROOM, **CHANCE['stubs'], 0x12142C0: Stub('InitAnim of the base class', 2, lambda *a: 0)}, args=['&mesh', 0],
     title='UTdAnimNodeRandom::InitAnim', shape=one_child, **RANDOMS)

# The nodes of a hang, a ledge and a swing, for one whole tick.
TURN = dict(edges=[0, 16384, -16384, 32768, -32768])
SET_MOVE = (0x1210020, 0x12100AA)
OURS = 'src/core/animtree.cpp:me_tick_anim_nodes'


def hang(name, pc, end, cls, move, at, inputs, children, caster, title, code=(), objects=None, stubs=None, **k):
    anim.whole(name, pc, end, cls, [SET_MOVE, *code], {**({'move': move} if move else {}), **(objects or {})}, inputs, {f'pawn.Moves[{at}]': 'move'} if move else {}, children=children,
               stubs={**({caster: cast()} if caster else {}), **(stubs or {})}, title=title, ignored={}, arrays={'pawn.Moves': at + 1} if move else {}, enums=False, ours=OURS, **k)


hang('ledge_walk', 0x1213350, 0x12133CF, 'TdAnimNodeLedgeWalk', 'TdMove_LedgeWalk', 30, [F('move.StrafeFactor', 'f', -1, 1)], 2, 0x120E870, 'UTdAnimNodeLedgeWalk::TickAnim')
hang('grab_transfer', 0x1211B60, 0x1211BDD, 'TdAnimNodeGrabTransfer', 'TdMove_GrabTransfer', 31, [F('move.TransferHint', 'y', 0, 3)], 3, 0x120E750, 'UTdAnimNodeGrabTransfer::TickAnim')
hang('swing', 0x1213950, 0x1213A43, 'TdAnimNodeSwing', 'TdMove_Swing', 60, [F('move.SwingAngle', 'f', -2, 2)], 3, 0x120E8D0, 'UTdAnimNodeSwing::TickAnim')
SIDES = [x for k in ('MoveNormal', 'MoveLedgeNormal') for x in [F(f'pawn.{k}+{4 * n}', 'f', -1, 1, far=False) for n in range(3)]]


def unit(v, r):
    for k in ('MoveNormal', 'MoveLedgeNormal'):
        way = [r.gauss(0, 1), r.gauss(0, 1), 0. if k == 'MoveNormal' else r.gauss(0, 1)]
        size = sum(x * x for x in way) ** .5
        v.update({f'pawn.{k}+{4 * n}': bits(x / size) for n, x in enumerate(way)})


def asin(m, this, args):
    import math
    x = m.x87(0)
    return math.asin(x) if abs(x) <= 1 else math.nan


hang('grab_slope', 0x1213EA0, 0x1213ECA, 'TdAnimNodeGrabSlope', None, 0, SIDES, 3, None, 'UTdAnimNodeGrabSlope::TickAnim with UpdateWeights', code=[(0x1213ED0, 0x1214085)],
     stubs={0x13118EA: Stub('asin', 0, asin, '1')}, extra=unit)
hang('grabbing', 0x12118A0, 0x1211B44, 'TdAnimNodeGrabbing', 'TdMove_Grab', 3,
     [F('pawn.Controller', 'r:pc'), F('pc.Rotation+4', 'i', -40000, 40000, **TURN), F('pawn.Rotation+4', 'i', -40000, 40000, **TURN), F('pawn.RemoteViewYaw', 'i', -40000, 40000, **TURN),
      F('pawn.CurrentGrabTurnType', 'y', 0, 4), F('move.GrabType', 'y', 0, 2), F('move.PreviousGrabType', 'y', 0, 2), F('move.bSlopedLedge', 'b'), F('move.StartTurningAngle', 'f', 0, 16384, far=False)],
     6, 0x1206A90, 'UTdAnimNodeGrabbing::TickAnim', code=[(0x11F2E90, 0x11F2EA9)], objects={'pc': 'TdPlayerController'},
     more_outputs=[('self.CurrentDeltaYaw', 'i')] + [(f'self.BlendWeight[{n}]', 'f') for n in range(2)])


def activated(v, r):
    """Its Activate gives any weights to reach."""
    if real(v['self.BlendTimeToGo']) > 0:
        for n in range(3):
            v[f'self.TargetWeight[{n}]'] = bits(r.random())


hang('custom_blend', 0x1214090, 0x12140F4, 'TdAnimNodeCustomBlend', None, 0, [F('self.Duration', 'f', 0, .3), F('self.BlendOutTime', 'f', 0, .5)], 3, None, 'UTdAnimNodeCustomBlend::TickAnim',
     extra=activated, more_outputs=[('self.Duration', 'f')])
case('slot_blend_out', 0x120DEB0, 0x120DEC1, 'src/core/me_parkour.cpp:set_slot_blend_out_time', {'self': 'TdAnimNodeSlot'}, [F('seconds', 'f', 0, 2)], [('self.PendingBlendOutTime', 'f')],
     args=['seconds'], host='native:SetBlendOutTime', title='UTdAnimNodeSlot::SetBlendOutTime')
CASES += [c for c in anim.CASES if c.name in ('ledge_walk', 'grab_transfer', 'swing', 'grab_slope', 'grabbing', 'custom_blend')]


# The direction of the legs, and what the node gives to the bones after it: turned over when bInvertXAxis says so.
anim.aim_case('dir_bone_turned', *anim.DIR, 'TdAnimNodeDirBone', anim.LOOK + anim.LEGS + [F('self.bUsePitch', 'b'), F('self.bInvertXAxis', 'b')], anim.AIM,
              'UTdAnimNodeDirBone::TickAnim, then GetAim', objects={'ai': 'TdAIController'}, stubs=anim.CONTROLLED, code=[(0x120E130, 0x120E16B)], then=[(0x120E130, ('&self.Aim+0',))])


def controller(m):
    v = m.log['values']
    m.uc.mem_write(m.objects['pawn'] + 0x1CC, struct.pack('<I', m.objects['ai'] if v['mind'] else 0))
    m.uc.mem_write(m.objects['ai'] + 0x34, struct.pack('<I', m.spans_by_label['class']))
    m.uc.mem_write(m.spans_by_label['class'], struct.pack('<ii', 0, 1) + bytes(0x24) + struct.pack('<ii', 1 if v['is_celeste'] else 2, 0))
    for at, size in ((m.objects['pawn'] + 0x1CC, 4), (m.objects['ai'] + 0x34, 4), (m.spans_by_label['class'], 0x34)):
        m.allow(at, size)
    return 1


def taser_test(m, this, args):
    """CruddyCelesteTaserTest: neither in the state Taser nor in Immobile."""
    m.uc.mem_write(args[1] + 4, struct.pack('<I', m.log['values']['state'] not in (1, 2)))


anim.switch('fists', 'TdAnimNodeIdleAnimationSwitch', [(0x120E500, 0x120E566), (0x120D7B0, 0x120D7FD)], {'ai': 'TdAIController:TdAi_Celeste', 'other': 'TdAIController'},
            [F('mind', 'i', choices=[1, 1, 1, 0]), F('is_celeste', 'i', choices=[1, 1, 0]), F('state', 'i', 0, 3, far=False)], 'UTdAnimNodeIdleAnimationSwitch::GetState',
            blocks={'class': 0x40}, stubs_too={0x11090D0: Stub('find a script function', 3, lambda m, this, args: 1), 0x114AB80: Stub('run the test of the state', 3, taser_test)},
            globals={0x205627C: controller, 0x2056280: 0, 0x2055810: 1, 0x2055814: 0}, host='fists')


def mesh_owner(m):
    who = m.log['values']['who']
    m.uc.mem_write(m.objects['mesh'] + 0x4C, struct.pack('<I', [0, m.objects['pawn'], m.objects['weapon']][who]))
    m.allow(m.objects['mesh'] + 0x4C, 4)
    return 0


def pawn_found(m):
    m.log['found'] = int(struct.unpack('<I', m.uc.mem_read(m.objects['self'] + 0x164, 4))[0] == m.objects['pawn'])


def node_pawn_found(m):
    m.log['found'] = int(struct.unpack('<I', m.uc.mem_read(m.objects['self'] + 0x104, 4))[0] == m.objects['pawn'])


# A weapon on a socket has the owner of the mesh that carries it (00D24E40), so for the PC it is the pawn like her own mesh.
OWNERS = {0x11C3390: cast(lambda m: anim.stack(m) == m.objects['pawn']), 0x120E6F0: cast(lambda m: anim.stack(m) == m.objects['weapon'])}
case('state_owner', 0x12142C0, 0x1214318, 'src/core/animtree.cpp:state_pawn',
     {'self': 'TdAnimNodeWalkingState', 'mesh': 'TdSkeletalMeshComponent', 'body': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'weapon': 'TdWeapon'},
     [F('who', 'i', 0, 2, far=False), F('on_socket', 'i', choices=[0, 1]), F('weapon.Owner', 'r:pawn'), F('body.Owner', 'r:pawn', choices=[1]), F('self.TdPawnOwner', 'r:pawn', choices=[0]),
      F('zero', 'i', choices=[0])], [('found', 'i')], args=['&mesh', 'zero'], stubs={**OWNERS, 0xCF59F0: Stub('InitAnim of the base class', 2, lambda *a: 0)}, globals={0x2020740: mesh_owner},
     after=node_pawn_found, ignored={'self.TdPawnOwner': 'compared as `found`'}, title='UTdAnimNodeBlendList::InitAnim')
case('clip_owner', 0x12143A0, 0x1214404, 'src/core/animtree.cpp:me_resolve_td_pawn_owner', {'self': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'weapon': 'TdWeapon'},
     [F('who', 'i', 0, 2, far=False), F('weapon.Owner', 'r:pawn'), F('self.TdPawnOwner', 'r:pawn', choices=[0]), F('self.bCached', 'b', choices=[0]), F('zero', 'i', choices=[0])], [('found', 'i'), ('self.bCached', 'b')], args=['&mesh', 'zero'],
     stubs={**OWNERS, 0xD02350: Stub('InitAnim of the base class', 2, lambda *a: 0)},
     globals={0x2020740: mesh_owner}, after=pawn_found, ignored={'self.TdPawnOwner': 'compared as `found`'}, title='UTdAnimNodeSequence::InitAnim')
CASES += [c for c in anim.CASES if c.name in ('dir_bone_turned', 'fists')]
