"""Which actor stops which. Addresses, field names and thresholds only."""
import struct
from bench import Case, F, bits, real
from pcfn import Stub
from cases_anim import fmod

ACTORS = {'door': 'InterpActor', 'crate': 'KAsset', 'she': 'TdPlayerPawn', 'wall': 'BlockingVolume', 'air': 'PhysicsVolume', 'mind': 'TdPlayerController',
          'shot': 'Projectile', 'fence': 'TdAIBlockingVolume', 'gate': 'TdAIPawnBlockingVolume', 'car': 'Vehicle'}
NAMES = list(ACTORS)
FLAGS = {'bWorldGeometry': [0, 0, 0, 1], 'bIgnoreEncroachers': [0, 0, 1], 'bIgnoreRigidBodyPawns': [0, 1], 'bCollideActors': [1, 1, 0], 'bCollideWorld': [1, 1, 0], 'bBlockActors': [1, 1, 1, 0]}


def choose(m):
    m.objects['chosen'] = m.objects[NAMES[m.log['values']['one']]]


CASES = [Case('blocked_by', 0xB91DB0, 0xB91E6B, 'src/core/actor_collision.cpp:749', {**ACTORS, 'part': 'CylinderComponent'},
              [F('one', 'i', choices=list(range(len(NAMES)))), F('two', 'i', choices=list(range(len(NAMES)))), F('solid', 'b', choices=[1, 1, 1, 0]), F('part.BlockActors', 'b', choices=[1, 1, 1, 1, 0]),
               F('shot.bBlockedByInstigator', 'b'), F('shot.Instigator', 'r:she'),
               *[f for n in NAMES for f in (*[F(f'{n}.{k}', 'b', choices=v) for k, v in FLAGS.items()], F(f'{n}.Physics', 'y', choices=[0, 1, 2, 7, 10, 10]))]],
              [('ret', 'b')], title='AActor::IsBlockedBy and the seven IgnoreBlockingBy', ret='i', this='chosen', setup=choose, rows=8000, edges=False,
              args=[lambda m: m.objects[NAMES[m.log['values']['two']]], ('solid', 'part')], classes={n: 0x1FFBE5C if n == 'car' else 0 for n in NAMES},
              code=[(0xB91E70, 0xB91E9E), (0xB91EA0, 0xB91EDD), (0xB91EE0, 0xB91F1F), (0xB8E730, 0xB8E747), (0xBA46E0, 0xBA4764), (0x122D290, 0x122D298), (0x122CD00, 0x122CD05), (0xB900B0, 0xB900CD),
                    (0xB5F760, 0xB5F763), (0xB5F7F0, 0xB5F7F3), (0xB96C90, 0xB96C96), (0xB99B20, 0xB99B23)])]

# A clip of a scene. The scene writes the place of the clip at each step (0x00e50e20), the node calls what lies between (0x00d04500).
NOTES = [f'note{n}' for n in range(5)]


def placed(m, this, args):
    at = struct.unpack('<8I', m.uc.mem_read(args[1], 32))
    m.log.setdefault('calls', []).append(at[5:8])


def noted(m, this, args):
    n = m.log['values'], NOTES.index(next(k for k in NOTES if m.objects[k] == this))
    m.log['event.trail'] = (m.log.get('event.trail', 0) * 7 + n[1] + 1) & 0xFFFFFFFF
    m.log['event.count'] = m.log.get('event.count', 0) + 1


def write_notes(m):
    at = m.spans_by_label['notes']
    for n, name in enumerate(NOTES):
        m.uc.mem_write(at + 16 * n, struct.pack('<II', m.log['values'][f'times+{4 * n}'], m.objects[name]))


def second_step(m):
    """The first step of the scene brought the clip to `from`. This one goes on to `to`, and only its events count."""
    flags = m.objects['node'] + 0xC8

    def play():
        for place, fire, loops in m.log.pop('calls', []):
            m.uc.mem_write(flags, struct.pack('<I', 2 * (loops & 1)))
            m.run(m.objects['node'], [place, fire], None, 0xD04500)
    play()
    m.log['event.trail'] = m.log['event.count'] = 0
    m.run(m.objects['self'], [m.log['values']['to'], m.objects['inst'], 0], None, 0xE50E20)
    play()


def own_state(m):
    m.allow(m.objects['self'] + 0x78, 8)
    for at in (0x60, 0xC8):  # the tag of the tick and the flags
        m.compare(m.objects['node'] + at, 4), m.allow(m.objects['node'] + at, 4)


def in_order(v, r):
    length = real(v['clip.SequenceLength'])
    times = sorted(r.choice([r.uniform(0, length), r.uniform(0, length), 0., length]) for _ in NOTES)
    v.update({f'times+{4 * n}': bits(t) for n, t in enumerate(times)})
    start = real(v['keys+0'])
    first = r.choice([0., 0., r.uniform(0, length / 2)])
    v['keys+12'], v['keys+16'] = bits(first), bits(r.choice([0., 0., r.uniform(0, length / 3)]))
    since = r.uniform(-.2, 2.5 * length)
    if r.random() < .3:  # a step that begins or ends at an event
        since = (r.choice(times) - first) / real(v['keys+20'])
    v['from'] = bits(start + since)
    v['to'] = bits(real(v['from']) + r.choice([1 / 60, 1 / 30, r.uniform(.001, .2), r.uniform(0, length)]))
    v['inst.LastUpdatePosition'] = bits(min(start, real(v['from'])) - 1)


CASES.append(Case('scene_clip', 0xE50E20, 0xE516D2, 'src/core/me_matinee.cpp:413', {'self': 'InterpTrackAnimControl', 'inst': 'InterpTrackInstAnimControl', 'group': 'InterpGroupInst', 'actor': 'SkeletalMeshActor', 'node': 'AnimNodeSequence', 'clip': 'AnimSequence',
                                                                                 **{n: 'AnimNotify' for n in NOTES}},
    [F('from', 'f', 0, 1), F('to', 'f', 0, 1), F('inst.LastUpdatePosition', 'f', 0, 1), F('keys+0', 'f', choices=[bits(a) for a in (0., 1.5, 20.25, 113.4)]), F('keys+4', 'i', choices=[5]), F('keys+8', 'i', choices=[0]), F('keys+12', 'f', 0, 1), F('keys+16', 'f', 0, 1),
     F('keys+20', 'f', choices=[bits(a) for a in (1., 1., .8, 1.25)]), F('keys+24', 'i', choices=[0, 0, 0, 1, 1, 2]), F('clip.SequenceLength', 'f', .5, 12, far=False), *[F(f'times+{4 * n}', 'f', 0, 1) for n in range(5)],
     F('node.NodeTotalWeight', 'f', choices=[bits(1.)]), F('node.NotifyWeightThreshold', 'f', choices=[0]), F('node.CurrentTime', 'f', choices=[0]), F('actor.bDeleteMe', 'b', choices=[0])],
    [('event.trail', 'i'), ('event.count', 'i')], title='UInterpTrackAnimControl::UpdateTrack and UAnimNodeSequence::SetPosition', args=['from', '&inst', 0], host_args=[], shape=in_order, edges=False, setup=write_notes, after=second_step,
    outer={'inst': 'group'}, refs={'group.GroupActor': 'actor', 'node.AnimSeq': 'clip'}, blocks={'keys': 28, 'notes': 80, 'times': 20}, lists={'self.AnimSeqs': ('keys', 1), 'clip.Notifies': ('notes', 5)}, readable=['notes'],
    code=[(0xD04500, 0xD045C4), (0xD02990, 0xD02C03)], ignored={k: 'the state of the PC between two steps' for k in ('inst.LastUpdatePosition', 'node.CurrentTime', 'node.PreviousTime')},
    globals={0x1FF9190: 0x7600, 0x1FF9194: 0}, once=own_state, stubs={0x1311738: Stub('fmod', 0, fmod, '2'), 0xE505D0: Stub('the channel', 0, lambda *a: 0), 0xE3D060: Stub('the clip of the name', 2, lambda m, t, a: m.objects['clip']), 0x11090D0: Stub('find the event', 3, lambda m, t, a: 0x7600),
                                              'SkeletalMeshActor+0xf4': Stub('SetAnimPosition', 3, placed), 'AnimNotify+0x114': Stub('Notify', 1, noted)},
    note='one key at a time; a jump of the scene and a step back call nothing'))


# What goes with a thing that moves: the red help of the runner, and the smoke of a shot.
for name, pc, end, cls in (('help_of_a_crate', 0xEA0C10, 0xEA0C54, 'KActor'), ('help_of_a_person', 0xD255D0, 0xD25614, 'SkeletalMeshActor')):
    CASES.append(Case(name, pc, end, 'src/core/me_runner_vision.cpp:runner_vision_follow', {'self': cls, 'help': 'TdLOIAddOnObject'},
                      [F('self.bLOIObject', 'b', choices=[1, 1, 0]), F('self.TdLOIAddOn', 'r:help', choices=[1, 1, 1, 0]), *[F(f'self.Location+{4 * k}', 'f', -30000, 30000) for k in range(3)]],
                      [(f'help.CachedLocation+{4 * k}', 'f') for k in range(3)], args=[0], host_args=[], code=[(0xB51800, 0xB51803)], title=f'A{cls}::TickSpecial'))

SMOKES = 3


def take_out(m, this, args):
    """Takes rows out of a list."""
    data, num, _ = struct.unpack('<Iii', m.uc.mem_read(this, 12))
    at, count, size = args[:3]
    m.uc.mem_write(data + at * size, bytes(m.uc.mem_read(data + (at + count) * size, (num - at - count) * size)))
    m.uc.mem_write(this + 4, struct.pack('<i', num - count))


def full_list(m):
    m.uc.mem_write(m.objects['self'] + 0x1E8, struct.pack('<i', SMOKES))


def kept(m):
    data, num = struct.unpack('<Ii', m.uc.mem_read(m.objects['self'] + 0x1E4, 8))
    smokes, m.log['event.kept'] = [m.objects[f'smoke{k}'] for k in range(SMOKES)], 0
    for n in range(num):
        m.log['event.kept'] = 4 * m.log['event.kept'] + smokes.index(struct.unpack('<I', m.uc.mem_read(data + 32 * n, 4))[0]) + 1


CASES.append(Case('smoke_follows', 0xB542B0, 0xB544F0, 'src/core/particle_life.cpp:pool_follow_bases', {'self': 'EmitterPool', 'thing': 'InterpActor', 'man': 'TdBotPawn', **{f'smoke{n}': 'ParticleSystemComponent' for n in range(SMOKES)}},
    [f for n in range(SMOKES) for f in (F(f'self.RelativePSCs[{n}].PSC', f'r:smoke{n}', choices=[1, 1, 1, 1, 0]), F(f'self.RelativePSCs[{n}].Base', 'r:man' if n == 1 else 'r:thing', choices=[1, 1, 1, 1, 0]),
                                        *[F(f'self.RelativePSCs[{n}].RelativeLocation+{4 * k}', 'f', -300, 300) for k in range(3)], *[F(f'self.RelativePSCs[{n}].RelativeRotation+{4 * k}', 'i', -70000, 70000) for k in range(3)],
                                        *[F(f'smoke{n}.Translation+{4 * k}', 'f', -30000, 30000) for k in range(3)], *[F(f'smoke{n}.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)])] +
    [f for n in ('thing', 'man') for f in (F(f'{n}.bDeleteMe', 'b', choices=[0, 0, 0, 1]), *[F(f'{n}.Location+{4 * k}', 'f', -30000, 30000) for k in range(3)], *[F(f'{n}.Rotation+{4 * k}', 'i', -70000, 70000) for k in range(3)])] +
    [F('self.IdealStaticMeshComponents', 'i', choices=[0]), F('self.IdealMaterialInstanceConstants', 'i', choices=[0])],
    [(f'smoke{n}.{k}+{4 * a}', t) for n in range(SMOKES) for k, t in (('Translation', 'f'), ('Rotation', 'i')) for a in range(3)] + [('event.kept', 'i')], args=[0], host_args=[], title='UEmitterPool::TickSpecial',
    arrays={'self.RelativePSCs': (SMOKES, 'Engine.EmitterPool.EmitterBaseInfo')}, setup=full_list, after=kept, stubs={0xC16A00: Stub('the component has moved', 0, lambda *a: 0), 0x10DE6C0: Stub('take rows out', 4, take_out)},
    note='the count of spare meshes and materials of the pool is not compared, ours keeps none'))
