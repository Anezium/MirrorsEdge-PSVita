"""Nodes of the animation trees, controls of the bones, sequence actions, sounds and HUD effects. Addresses, field names and
thresholds only."""
import struct
import cases_anim as anim
from bench import Case, F, bits, real
from cases_anim import CHILD, IS_CLIP, RAND, RAND_IMPORT, cast
from pcfn import BenchFailure, Stub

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


# The breath and the clothes of a clip. The controller of the player is asked for a component: which cue, and at a place or on her.
def component(m, this, args):
    m.log['cue'] = next((n + 1 for n in range(6) if m.objects[f'cue{n}'] == args[0]), 0)
    m.log['placed'] = args[3]
    if m.log['cue'] and args[1] != m.objects['pawn']:
        raise BenchFailure('the sound is not of the pawn')
    return 0


def pawn_of_mesh(m):
    m.uc.mem_write(m.objects['mesh'] + 0x4C, struct.pack('<I', m.objects['pawn'] if m.log['values']['owned'] else 0))
    m.allow(m.objects['mesh'] + 0x4C, 4)
    return 1


def bone_place(m, this, args):
    m.allow(m.spans_by_label['place'], 12)
    return m.spans_by_label['place']


case('character_sound', 0x12126C0, 0x1212851, 'src/core/audio_runtime.cpp:me_character_cue',
     {'self': 'TdAnimNotify_CharacterSound', 'node': 'TdAnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdPlayerPawn', 'player': 'TdPlayerController', **{f'cue{n}': 'SoundCue' for n in range(6)}},
     [F('owned', 'i', choices=[1, 1, 1, 0]), F('pawn.Controller', 'r:player'), F('self.TriggerType', 'y', 0, 8), F('pawn.NoOfBreathingSounds', 'y', 0, 4), F('pawn.bDisableCharacterSounds', 'b', choices=[0, 0, 0, 1]),
      F('pawn.bCharacterInhaling', 'b'), F('pawn.bDeleteMe', 'b', choices=[0]), F('self.BoneName+0', 'i', choices=[0, 0, 5]), F('self.BoneName+4', 'i', choices=[0]), F('self.bFollowActor', 'b'),
      *[F(f'mesh.LocalToWorld+{n}', 'f', choices=[0]) for n in (48, 52, 56)]],
     [('cue', 'i'), ('placed', 'i'), ('pawn.bCharacterInhaling', 'b')], args=['&node'], host_args=[], refs={'node.SkelComponent': 'mesh', **{f'pawn.CharacterSoundCues[{n}]': f'cue{n}' for n in range(6)}},
     arrays={'pawn.CharacterSoundCues': 6}, blocks={'place': 12}, code=[(0x12B5E30, 0x12B5EA5), (0xB99630, 0xB99640), (0x41E0B0, 0x41E0CF)],
     stubs={0x11C3390: cast(), 0x5D95A0: cast(), 0xD1A9D0: Stub('the place of a bone', 4, bone_place), 0xEF68F0: Stub('a component of the player', 7, component)},
     globals={0x2027FD8: pawn_of_mesh}, readable=['place'], title='UTdAnimNotify_CharacterSound::Notify', note='the place itself is not compared')


# The node of the weapon's grip hands on the pose of its child, or the pose of the skeleton when it has none.
def every_bone(m):
    m.uc.mem_write(m.spans_by_label['order'], bytes(range(6)))
    m.allow(0x1F659E4, 32)
    return 0


def through_shape(v, r):
    v['self.Children[0].Anim'] = v['fed']
    anim.rest_shape(v, r)
    for n in range(5):
        v.pop(f'rest+{4 * n}')


case('pose_through', 0x1210460, 0x12104DD, 'src/core/animtree.cpp:PlanWriter', {'self': 'TdAnimNodeWeaponPoseOffset', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'clip': 'TdAnimNodeSequence', 'pawn': 'TdBotPawn'},
     [F(f'{name}+{at + 4 * k}', 'f', choices=[0]) for n in range(6) for name, at in (('pose', 32 * n), ('bones', 0x48 * n + 0xC)) for k in range(7)] +
     [F('fed', 'i', choices=[1, 1, 1, 0]), F('self.Children[0].Anim', 'r:clip'), F('has', 'i', choices=[0])], [(k, 'f') for k in anim.REST_OUT], args=['&atoms', '&wanted', '&motion', '&flag'], host_args=[], host='rest_bones',
     refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin'}, arrays={'self.Children': 1}, elements={'self.Children': CHILD},
     blocks={'atoms': 12, 'out': 192, 'bones': 6 * 0x48, 'wanted': 12, 'order': 8, 'motion': 32, 'flag': 4}, readable=['order'],
     lists={'atoms': ('out', 6), 'skin.RefSkeleton': ('bones', 6), 'wanted': ('order', 6)}, shape=through_shape, scratch={'motion': 32, 'flag': 4}, code=[(0xCEDCB0, 0xCEDD21)],
     globals={0x1F659E4: every_bone}, stubs={0xCF7DF0: Stub('the pose kept from before', 3, lambda *a: 0), 0x1212590: Stub('the pose of the clip', 4, anim.child_atoms)}, near={k: 2e-7 for k in anim.REST_OUT},
     note='ours makes each rotation a unit again', title='UTdAnimNodePoseOffset::GetBoneAtoms')


# The names of the bones that keep their rest become numbers, in order. Names 100 to 105 are bones, others are not.
def sort_numbers(m, this, args):
    raw = m.uc.mem_read(args[0], 4 * args[1])
    m.uc.mem_write(args[0], struct.pack(f'<{args[1]}i', *sorted(struct.unpack(f'<{args[1]}i', raw))))


def found_bones(m):
    data, count, _ = struct.unpack('<3i', m.uc.mem_read(m.objects['self'] + 0xDC, 12))
    m.log['count'] = count
    m.log.update({f'bone{n}': 0 for n in range(3)})
    m.log.update({f'bone{n}': v for n, v in enumerate(struct.unpack(f'<{count}i', m.uc.mem_read(data, 4 * count)) if count else ())})


def other_names(v, r):
    v.update({f'names+{8 * n}': k for n, k in enumerate(r.sample(range(100, 109), 3))})


case('rest_names', 0x12178E0, 0x1217917, 'src/core/animtree.cpp:bind_ignored_transforms', {'self': 'TdAnimNodeIgnoreTransforms', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh', 'pawn': 'TdBotPawn'},
     [F(f'names+{8 * n}', 'i', choices=[100 + n]) for n in range(3)] + [F(f'names+{8 * n + 4}', 'i', choices=[0]) for n in range(3)] + [F('self.bHierarchicalInclusion', 'b', choices=[0]), F('zero', 'i', choices=[0])],
     [('count', 'i')] + [(f'bone{n}', 'i') for n in range(3)], args=['&mesh', 'zero'], host_args=[], refs={'mesh.SkeletalMesh': 'skin'}, blocks={'names': 24, 'numbers': 64}, lists={'self.BoneNames': ('names', 3), 'self.BoneIndices': ('numbers', 0)},
     shape=other_names, scratch={'numbers': 64}, code=[(0x1214CC0, 0x1214E0F)], after=found_bones, tables=ALLOCATOR['tables'], globals=ALLOCATOR['globals'], ignored={f'self.BoneIndices+{n}': 'compared as numbers in order' for n in (0, 4, 8)},
     stubs={0xCF51A0: Stub('InitAnim of the base class', 2, lambda *a: 0), 0xD2D970: Stub('the bone of a name', 2, lambda m, this, args: args[0] - 100 if args[0] < 106 else 0xFFFFFFFF), 0x10DC290: Stub('room for an array', 1, lambda *a: 8),
            0x404330: Stub('more room', 3, lambda m, *a: m.spans_by_label['numbers']), 0x10F2DA0: Stub('sort', 0, lambda m, this, args: sort_numbers(m, this, [anim.stack(m, n) for n in range(2)]))},
     title='UTdAnimNodeIgnoreTransforms::InitAnim', note='bHierarchicalInclusion is false in every object of the packages')
CASES += [c for c in anim.CASES if c.name == 'lean_tick']
