"""The actions of the sequences. Addresses, field names and names of script functions only."""
import struct
from bench import Case, F, bits, real
from cases_nodes import ALLOCATOR
from pcfn import BenchFailure, Stub

CASES = []
LABELS = ['pawn', 'pc', 'bot', 'ctrl', 'other', 'heli', 'pilot']  # as in host_kismet.cpp: 0 no variable, 1 an empty one
CLASSES = {'pawn': 'TdPlayerPawn', 'pc': 'TdPlayerController', 'bot': 'TdBotPawn', 'ctrl': 'TdAIController', 'other': 'TdPickup',
           'heli': 'TdVehicle_Helicopter', 'pilot': 'TdAIController'}
OUT, IN = 'Engine.SequenceOp.SeqOpOutputLink', 'Engine.SequenceOp.SeqOpInputLink'


def text(m, at):
    out = ''
    while (c := struct.unpack('<H', m.uc.mem_read(at, 2))[0]):
        out, at = out + chr(c), at + 2
    return out


def target(m, v):
    return 0 if v < 2 else m.objects[LABELS[v - 2]]


def object_vars(m, this, args):
    """USequenceOp::GetObjectVars (00e25e30): the places of the values, in the order of the links."""
    out, desc = args[0], text(m, args[1])
    row = [m.log['values'].get(f'link.{desc}.{n}', 0) for n in range(3)]
    used, room = m.log.get('vars', 0), m.spans_by_label['vars']
    at, places = room + 64 * used, []
    m.log['vars'] = used + 1
    for n, v in enumerate(x for x in row if x):
        m.uc.mem_write(at + 32 + 4 * n, struct.pack('<I', target(m, v)))
        m.uc.mem_write(at + 4 * n, struct.pack('<I', at + 32 + 4 * n))
        places.append(v)
    m.uc.mem_write(out, struct.pack('<3i', at if places else 0, len(places), len(places)))
    return 0


def is_one_of(*labels):
    return Stub('cast', 0, lambda m, this, args: next((m.objects[x] for x in labels if x in m.objects and
                m.objects[x] == struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ESP) + 4, 4))[0]), 0))


from unicorn.x86_const import UC_X86_REG_ESP as ESP
TO_PLAYER, TO_PC, TO_BOT, TO_HELI, TO_AI = 0x1211470, 0x410D50, 0x11F3660, 0x1232210, 0x1255060
CASTS = {TO_PLAYER: is_one_of('pawn'), TO_PC: is_one_of('pc'), TO_BOT: is_one_of('bot'), TO_HELI: is_one_of('heli'), TO_AI: is_one_of('ctrl', 'pilot')}
FIND, RUN_ACTOR, RUN = 0x11090D0, 0xB8E5D0, 0x114AB80


def events(names):
    """`names`: address of the name of a script function: (the function, its arguments, what it gives back)."""
    known = {0x5000 + n: spec for n, spec in enumerate(names.values())}

    def find(m, this, args):
        if args[0] not in known:
            raise BenchFailure(f'looks for the script function {args[0]:x}')
        return args[0]

    def run(m, this, args):
        name, parms, answer = known[args[0]]
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        for n, p in enumerate(parms):
            m.log[f'event.{name}.{p}'] = struct.unpack('<I', m.uc.mem_read(args[1] + 4 * n, 4))[0]
        if answer:
            m.uc.mem_write(args[1] + 4 * len(parms), struct.pack('<I', m.log['values']['answer.' + name]))

    table = {}
    for n, at in enumerate(names):
        table[at], table[at + 4] = 0x5000 + n, 0
    out = []
    for name, parms, _ in names.values():
        out += [(f'event.{name}', 'i')] + [(f'event.{name}.{p}', 'i') for p in parms]
    return {FIND: Stub('find a script function', 3, find), RUN_ACTOR: Stub('run a script function', 3, run),
            RUN: Stub('run a script function', 3, run)}, table, out


FREE = {0x404320: Stub('give memory back', 1, lambda *a: 0), 0x4F5580: Stub('give an array back', 0, lambda *a: 0)}


def action(name, pc, end, cls, title, links, labels, inputs=(), outputs=(), names=None, refs=None, pins=2, outs=0, stubs=None, ours='src/core/kismet.cpp:run_native_activated',
           globals=None, blocks=None, arrays=None, elements=None, shape=None, only=(), **k):
    """`links`: name of a link and what it can hold."""
    answers, table, seen = events(names or {})
    fields = [F(f'link.{d}.{n}', 'i', choices=c) for d, choice in links.items() for n, c in enumerate(choice)]
    flags = [F(f'self.InputLinks[{n}].bHasImpulse', 'b') for n in range(pins)]

    def one_pin(v, r):
        if pins > 1:
            chosen = r.randrange(pins)
            for n in range(pins):
                v[f'self.InputLinks[{n}].bHasImpulse'] = int(n == chosen)
        if shape:
            shape(v, r)

    out = [F(f'self.OutputLinks[{n}].{b}', 'b', choices=[0, 0, 0, 1]) for n in range(outs) for b in ('bHasImpulse', 'bDisabled')]
    CASES.append(Case(name, pc, end, ours, {'self': cls, **{x: CLASSES[x] for x in labels}, **k.pop('more', {})}, [*fields, *flags, *out, *inputs],
                      [*outputs, *seen, *[(f'self.OutputLinks[{n}].bHasImpulse', 'b') for n in range(outs)]], title=title, refs=refs or {},
                      arrays={**({'self.InputLinks': pins} if pins else {}), **({'self.OutputLinks': outs} if outs else {}), **(arrays or {})},
                      elements={'self.InputLinks': IN, 'self.OutputLinks': OUT, **(elements or {})}, blocks={'vars': 256, **(blocks or {})}, readable=['vars'],
                      stubs={0xE25E30: Stub('USequenceOp::GetObjectVars', 2, object_vars), 0xE12820: Stub('USequenceAction::Activated', 0, lambda *a: 0),
                             **CASTS, **answers, **FREE, **(stubs or {})},
                      globals={**ALLOCATOR['globals'], 0x2020740: 0, **table, **(globals or {})}, tables=ALLOCATOR['tables'], shape=one_pin, host=k.pop('host', 'action'), **k))


PLAYER = [1, 2, 2, 2, 3, 3, 6]  # nothing, the pawn, the controller, something else
NONE = [0, 2, 2, 3, 6]
LIVE = F('pawn.bDeleteMe', 'b', choices=[0])  # an actor that is gone: ours asks, the PC never finds one

action('camera_fov', 0x125A100, 0x125A250, 'SeqAct_TdCameraFOV', 'USeqAct_TdCameraFOV::Activated', {'Target': [PLAYER, NONE]}, ['pawn', 'pc', 'other'],
       [F('self.NewFOV', 'f', 30, 120, edges=[90, 89.5, 90.5]), F('pc.myPawn', 'r:pawn', choices=[1, 1, 1, 0]), LIVE], [('self.PlayerPawn', 'r:pawn')],
       {0x20555C8: ('SetFOV', ['NewFOV', 'Rate'], 0)}, code=[(0x1255300, 0x1255352)], pins=1)
CONTROL = [f'{c}.{f}' for c in ('roll', 'pitch') for f in ('StrengthTarget', 'BlendTimeToGo', 'ControlStrength')]
action('camera_shake', 0x1259EE0, 0x125A0FE, 'SeqAct_TdCameraShake', 'USeqAct_TdCameraShake::Activated', {'Target': [PLAYER, NONE]}, ['pawn', 'pc', 'other'],
       [F('self.Amplitude', 'f', 0, 3000, far=False), F('self.Frequency', 'f', 0, 10), F('self.BlendIn', 'f', 0, 3), F('self.BlendOut', 'f', 0, 3),
        *[F(k, 'f', 0, 1) for k in CONTROL], F('pc.myPawn', 'r:pawn', choices=[1, 1, 1, 0]), F('pawn.CameraNoiseControlRoll1p', 'r:roll', choices=[1, 1, 1, 1, 0]),
        F('pawn.CameraNoiseControlPitch1p', 'r:pitch', choices=[1, 1, 1, 1, 0]), LIVE],
       [('self.PlayerPawn', 'r:pawn'), *[(k, 'f') for k in CONTROL], *[(f'{c}.{f}', k) for c in ('roll', 'pitch') for f, k in (('MinAngle', 'i'), ('MaxAngle', 'i'), ('Frequency', 'f'))]],
       code=[(0xD10650, 0xD106B5)], more={'roll': 'TdSkelControlRandom', 'pitch': 'TdSkelControlRandom'})
action('hair', 0x125AEF0, 0x125B002, 'SeqAct_TdHairPhysicsControl', 'USeqAct_TdHairPhysicsControl::Activated', {'Target': [PLAYER + [0], NONE]}, ['pawn', 'pc', 'other'],
       [F('pc.myPawn', 'r:pawn', choices=[1, 1, 1, 0])], [], {0x20554F8: ('EnableHairRagdoll', [], 0), 0x20554E0: ('DisableHairRagdoll', [], 0)},
       code=[(0x12552D0, 0x12552FE), (0x12552A0, 0x12552CE)])
action('ropeburn', 0x125B010, 0x125B108, 'SeqAct_TdDisarmRopeburn', 'USeqAct_TdDisarmRopeburn::DeActivated', {'PlayerPawn': [PLAYER + [0], NONE]}, ['pawn', 'pc', 'other'],
       [F('pawn.Controller', 'r:pc', choices=[1, 1, 1, 0]), F('pc.bRopeburnDisarmSucceeded', 'b'), F('self.bAutoActivateOutputLinks', 'b', choices=[1])], outs=2, pins=1, code=[(0xE053B0, 0xE053D3)])

# The guards.
ALIVE = F('bot.Health', 'i', choices=[100])
MIND = [F('bot.myController', 'r:ctrl', choices=[1, 1, 1, 0]), F('bot.bDeleteMe', 'b', choices=[0]), F('ctrl.bDeleteMe', 'b', choices=[0])]
action('mute', 0x12591F0, 0x1259356, 'SeqAct_TdMuteAI', 'USeqAct_TdMuteAI::Activated', {}, ['bot', 'ctrl', 'other', 'heli', 'pilot'],
       [*MIND, F('heli.Controller', 'r:pilot', choices=[1, 1, 0]), *[F(f'{x}.bDeleteMe', 'b', choices=[0]) for x in ('heli', 'pilot')], *[F(f'self.Targets[{n}]', k) for n, k in ((0, 'r:bot'), (1, 'r:heli'), (2, 'r:other'))]], [],
       {0x20559BC: ('OnMute', ['bMute'], 0)}, arrays={'self.Targets': 3}, host='action_targets')
# The class of the guard, for the code that walks the classes itself.
IS_BOT = {'blocks': {'class': 16}, 'lists': {'bot.Class': ('class', 0)}, 'globals': {0x205635C: lambda m: m.spans_by_label['class']}}


def no_start(v, r):
    if not v['self.bStartedAnimation']:
        v['self.InputLinks[0].bHasImpulse'] = 0  # the update starts it then: the case of Activated
    if not v['self.Targets[0]']:
        v['self.InputLinks[1].bHasImpulse'] = 0  # the PC ends the program


def controller_gone(v, r):
    if not v['bot.myController']:
        v['self.bAborted'] = 1  # 00e083c0, from the end of an actor


GRENADE = {0x205596C: ('IsThrowingKismetTriggeredGrenade', [], 1)}
action('grenade_wait', 0x1258C10, 0x1258C60, 'SeqAct_AIThrowGrenade', 'USeqAct_AIThrowGrenade::UpdateOp, then USeqAct_Latent::DeActivated', {}, ['bot', 'ctrl'],
       [*MIND, ALIVE, F('self.Targets[0]', 'r:bot', choices=[1]), F('self.bAborted', 'b'), F('answer.IsThrowingKismetTriggeredGrenade', 'i', choices=[0, 1])], [('ret', 'b'), ('self.bAborted', 'b')],
       GRENADE, arrays={'self.Targets': 1}, outs=2, pins=1, ret='i', args=[0], code=[(0x1254660, 0x12546A0), (0xE053B0, 0xE053D3), (0xE08420, 0xE0846E)], then=[0xE08420], host='update_targets', shape=controller_gone)
action('play_animation', 0x12596D0, 0x125990D, 'SeqAct_TdAIPlayAnimation', 'USeqAct_TdAIPlayAnimation::UpdateOp, then USeqAct_Latent::DeActivated', {}, ['bot', 'ctrl', 'other'],
       [*MIND, F('ctrl.myPawn', 'r:bot', choices=[1]), F('ctrl.bAnimationPlaybackInterrupted', 'b'), F('self.Targets[0]', 'r:bot', choices=[1, 1, 1, 0]), F('self.bAborted', 'b', choices=[0, 0, 0, 1]),
        F('self.bStartedAnimation', 'b', choices=[1]), F('self.bStoppedAnimation', 'b', choices=[0]), F('self.bDisableCollision', 'b', choices=[0]),
        F('answer.IsInAnimationPlaybackState', 'i', choices=[0, 1])], [('ret', 'b'), ('self.bAborted', 'b'), ('self.bStartedAnimation', 'b'), ('self.bStoppedAnimation', 'b')],
       {0x2055964: ('IsInAnimationPlaybackState', [], 1), 0x20559D4: ('OnStopCustomAnimation', [], 0)}, arrays={'self.Targets': 1}, outs=2, ret='i', args=[0],
       code=[(0x1258B80, 0x1258C0E), (0xE08420, 0xE0846E)], then=[0xE08420], host='update_targets', shape=no_start, **IS_BOT)


def place_of(label, near):
    return [F(f'{label}.Location+{4 * n}', 'f', -near, near) for n in range(3)]


def spoke(m):
    at, count = struct.unpack('<Ii', m.uc.mem_read(m.spans_by_label['list'], 8))
    who = struct.unpack('<I', m.uc.mem_read(at, 4))[0] if count else 0
    for label in ('guard1', 'guard2'):
        m.log[f'spoke.{label}'] = int(who == m.objects[label])


CASES.append(Case('speaker', 0x1259A60, 0x1259C53, 'src/core/audio_runtime.cpp:me_sound_speaker',
    {'self': 'SeqAct_TdPlaySoundOnRandomAI', 'info': 'WorldInfo', 'pc': 'TdPlayerController', 'ai1': 'TdAIController', 'ai2': 'TdAIController', 'faith': 'TdPlayerPawn', 'guard1': 'TdBotPawn', 'guard2': 'TdBotPawn'},
    [F('self.MinDistanceToPlayer', 'f', 0, 1000), F('self.MaxDistanceToPlayer', 'f', 500, 5000), *place_of('faith', 2000), *place_of('guard1', 3000), *place_of('guard2', 3000),
     F('info.ControllerList', 'r:ai1', choices=[1]), F('ai1.NextController', 'r:pc', choices=[1]), F('pc.NextController', 'r:ai2', choices=[1, 1, 0]), F('ai2.NextController', 'r:ai1', choices=[0]),
     F('pc.Pawn', 'r:faith', choices=[1]), F('ai1.Pawn', 'r:guard1', choices=[1]), F('ai2.Pawn', 'r:guard2', choices=[1])],
    [('spoke.guard1', 'i'), ('spoke.guard2', 'i')], title='USeqAct_TdPlaySoundOnRandomAI::vf_188, who speaks', args=[lambda m: 0, lambda m: m.spans_by_label['list']], host_args=[], after=spoke,
    blocks={'list': 12, 'room': 64, 'player class': 64, 'guard class': 64}, readable=['list', 'room', 'player class', 'guard class'], scratch={'list': 12, 'room': 64},
    lists={'pc.Class': ('player class', 0), 'ai1.Class': ('guard class', 0), 'ai2.Class': ('guard class', 0)},
    globals={**ALLOCATOR['globals'], 0x1FFBCA4: 0, 0x2055E30: lambda m: m.spans_by_label['player class'], 0x205605C: lambda m: m.spans_by_label['guard class']}, tables=ALLOCATOR['tables'],
    stubs={0xB822C0: Stub('GetWorldInfo', 0, lambda m, *a: m.objects['info']), 0xE06650: Stub('USequenceObject::GetWorldInfo', 0, lambda m, *a: m.objects['info']),
           0xBA4980: Stub('the player of a controller', 0, lambda m, this, args: this), 0xB5F780: Stub('the player of a guard', 0, lambda *a: 0), 0x10DC290: Stub('room for an array', 1, lambda *a: 8),
           0x404330: Stub('more room', 3, lambda m, *a: m.spans_by_label['room']), 0x404320: Stub('give memory back', 1, lambda *a: 0)}))
