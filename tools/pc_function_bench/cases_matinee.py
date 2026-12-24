"""The inputs, the clock and the events of a SeqAct_Interp. Addresses and field names only."""
import struct
from bench import Case, F, bits
from pcfn import Stub

PLACES = 6  # changes of position that a row can keep


def moved(m, this, args):
    """UInterpGroup::UpdateGroup (00e50c10): where the tracks go, and whether it is a jump."""
    at, _, _, jump = args
    n = m.log.get('event.moves', 0)
    m.log['event.moves'] = n + 1
    if n < PLACES:
        m.log[f'event.to{n}'], m.log[f'event.how{n}'] = at, 1 + int(jump != 0)
    return 0


def rebase(m, this, args):
    n = m.log.get('event.moves', 0)
    m.log['event.moves'] = n + 1
    if n < PLACES:
        m.log[f'event.how{n}'] = 3
    return 0


FLAGS = ['bIsPlaying', 'bPaused', 'bReversePlayback', 'bLooping', 'bRewindOnPlay', 'bNoResetOnRewind', 'bRewindIfAlreadyPlaying', 'bForceStartPos']
STATE = [('self.Position', 'f'), ('self.bIsPlaying', 'b'), ('self.bPaused', 'b'), ('self.bReversePlayback', 'b')]
PULSES = [f'in+{32 * n + 12}' for n in range(5)]
INPUTS = ([F(f'self.{k}', 'b') for k in FLAGS] + [F(k, 'i', choices=[0, 0, 1]) for k in PULSES] +
          [F('self.Position', 'f', 0, 5, edges=[0, 1e-4, 5], far=False), F('self.ForceStartPosition', 'f', -1, 8, edges=[0], far=False),
           F('self.PlayRate', 'f', choices=[bits(1.), bits(1.), bits(.5), bits(2.5), bits(0.)]), F('data.InterpLength', 'f', .5, 5, far=False),
           F('dt', 'f', 0, .5, edges=[0, 1 / 60], far=False), F('out+24', 'i', choices=[0, 0, 2]), F('out+68', 'i', choices=[0, 0, 2])] +
          [F(f'self.{k}', 'b', choices=[0]) for k in ('bClientSideOnly', 'bSkipUpdateIfNotVisible', 'bInterpForPathBuilding')] + [F(f'self.{k}', 'r:data', choices=[0]) for k in ('ReplicatedActor', 'ReplicatedActorClass')])


def places(v, r):
    if r.random() < .3:  # at an end
        v['self.Position'] = r.choice([0, v['data.InterpLength']])


def case(name, pc, end, title, outputs, **k):
    return Case(name, pc, end, 'src/core/matinee.h:MatineeClock', {'self': 'SeqAct_Interp', 'data': 'InterpData', 'group': 'InterpGroup', 'inst': 'InterpGroupInst'},
                INPUTS, outputs, title=title, shape=places, refs={'self.InterpData': 'data', 'inst.Group': 'group', 'insts+0': 'inst'},
                lists={'self.InputLinks': ('in', 5), 'self.OutputLinks': ('out', 2), 'self.GroupInst': ('insts', 1), 'self.LatentActors': ('none', 0)}, blocks={'in': 160, 'out': 88, 'insts': 4, 'none': 4},
                readable=['in', 'out', 'insts'], scratch={'in': 160},
                stubs={0xE50C10: Stub('the tracks', 4, moved), 0xE51CA0: Stub('the relative moves start again', 0, rebase), 0xE3C2A0: Stub('tells the actors', 0, lambda *a: 0),
                       0xE066C0: Stub('USequenceOp::Activated', 0, lambda *a: 0), 0xE4F380: Stub('binds the tracks', 0, lambda *a: 0),
                       0xE25E30: Stub('USequenceOp::GetObjectVars', 2, lambda *a: 0), 0xE3FB20: Stub('lets the tracks go', 0, lambda *a: 0), 0xB82C30: Stub('a client of a network game', 0, lambda *a: 3)},
                globals={0x1FFBCA4: 0x3000, 0x1F78AA0: 0}, **k)


MOVES = [('event.moves', 'i')] + [(f'event.how{n}', 'i') for n in range(PLACES)] + [(f'event.to{n}', 'f') for n in range(PLACES)]
CODE = [(0xE51D70, 0xE51DCD), (0xE39C90, 0xE39CD1), (0xE3C340, 0xE3C483), (0xE51DD0, 0xE5206A)]
CASES = [
    case('matinee_start', 0xE52070, 0xE522D8, 'USeqAct_Interp::Activated', STATE + MOVES, code=CODE),
    case('matinee_update', 0xE522E0, 0xE523B5, 'USeqAct_Interp::UpdateOp', STATE + MOVES + [('ret', 'i')], args=['dt'], ret='i', code=CODE),
    case('matinee_end', 0xE44F80, 0xE450D1, 'USeqAct_Interp::DeActivated', [('out+24', 'i'), ('out+68', 'i')],
         ignored={f'self.LatentActors+{n}': 'the list of actors is emptied' for n in (0, 4, 8)}),
]


def name_of(m, this, args):
    """FName::ToString (01113310): the number of the name says which key fires."""
    m.log['event.fired'] = m.log.get('event.fired', 0) | 1 << struct.unpack('<I', m.uc.mem_read(this, 4))[0]
    m.uc.mem_write(args[0], bytes(12))
    return args[0]


def on_a_key(v, r):
    v['data.InterpLength'] = v['time'] if r.random() < .15 else v['data.InterpLength']
    for a, b in (('time', 'at.LastUpdatePosition'), ('keys+0', 'time'), ('keys+12', 'at.LastUpdatePosition'), ('keys+24', 'data.InterpLength')):
        if r.random() < .25:
            v[a] = v[b]


CASES.append(Case('matinee_events', 0xE41F70, 0xE42199, 'src/core/matinee.cpp:matinee_event_due',
    {'self': 'InterpTrackEvent', 'at': 'InterpTrackInstEvent', 'inst': 'InterpGroupInst', 'op': 'SeqAct_Interp', 'group': 'InterpGroup', 'data': 'InterpData'},
    [F('time', 'f', 0, 3, edges=[0], far=False), F('jump', 'i', choices=[0, 0, 1]), F('at.LastUpdatePosition', 'f', 0, 3, edges=[0], far=False), F('data.InterpLength', 'f', .5, 3, far=False),
     F('op.bReversePlayback', 'b'), *[F(f'self.bFireEventsWhen{k}', 'b') for k in ('Forwards', 'Backwards', 'JumpingForwards')],
     *[F(f'keys+{12 * n}', 'f', 0, 3, edges=[0], far=False) for n in range(3)], *[F(f'keys+{12 * n + 4}', 'i', choices=[n]) for n in range(3)], *[F(f'keys+{12 * n + 8}', 'i', choices=[0]) for n in range(3)],
     F('out+24', 'i', choices=[0])],
    [('event.fired', 'i')], args=['time', '&at', 'jump'], host_args=[], title='UInterpTrackEvent::UpdateTrack', shape=on_a_key, outer={'at': 'inst', 'inst': 'op', 'self': 'group', 'group': 'data'},
    lists={'self.EventTrack': ('keys', 3), 'op.OutputLinks': ('out', 1)}, blocks={'keys': 36, 'out': 44}, readable=['keys', 'out'],
    ignored={'at.LastUpdatePosition': 'ours is the position of the action', 'out+24': 'counted by key'}, globals={0x1F78AA0: 0},
    stubs={0x1113310: Stub('FName::ToString', 1, name_of), 0xE07FC0: Stub('the output of that name', 2, lambda *a: 0)}))
