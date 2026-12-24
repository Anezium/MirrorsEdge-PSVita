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
