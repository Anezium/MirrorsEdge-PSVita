"""Natives that a level or a thing in it asks for. Addresses and field names only."""
import struct
from bench import Case, F, bits, real
from cases_anim import cast
from pcfn import Stub

CASES = []
FLAG, PARENT, OWN = 'ReentrantFlag', 'Parent', 'PhysMaterial'

# Two instances and a material. The parents may turn in a circle: the PC then asks the default material of the engine,
# which has none here, as the one of the game.
MATS = {'self': 'MaterialInstanceConstant', 'up': 'MaterialInstanceConstant', 'root': 'Material', 'usual': 'Material',
        **{f'phys{n}': 'PhysicalMaterial' for n in range(3)}}


def engine(m):
    """GEngine and its DefaultMaterial (+0xe8)."""
    m.uc.mem_write(m.spans_by_label['engine'] + 0xE8, struct.pack('<I', m.objects['usual']))


for name, last, title in (('physical_material', 'root', ''), ('physical_material_circle', 'self', ', the parents turn in a circle')):
    CASES.append(Case(name, 0xE969E0, 0xE96A8E, 'src/core/natives_engine.cpp:5585', MATS,
        [F('self.PhysMaterial', 'r:phys0'), F('up.PhysMaterial', 'r:phys1'), F('root.PhysMaterial', 'r:phys2'), F('self.ReentrantFlag', 'b', choices=[0, 0, 0, 1]),
         F('up.ReentrantFlag', 'b', choices=[0, 0, 0, 1]), F('self.Parent', 'r:up', choices=[0, 1, 1, 1]), F('up.Parent', f'r:{last}', choices=[0, 1, 1, 1]),
         F('usual.PhysMaterial', 'r:phys0', choices=[0])],
        [('ret', 'b'), *[(f'ret=phys{n}', 'b') for n in range(3)], ('self.ReentrantFlag', 'b'), ('up.ReentrantFlag', 'b')], title='UMaterialInstance::GetPhysicalMaterial' + title, ret='b', host_args=[],
        host='native:GetPhysicalMaterial', blocks={'engine': 0x100}, pointers={0x1FF8B20: 'engine'}, globals={0x1F78AA0: 0}, readable=['engine'], setup=engine, code=[(0xE79DB0, 0xE79DB4)], scratch={0: 4},
        note='the default material of the engine has no PhysMaterial'))


def box(m, this, args):
    """AActor::GetComponentsBoundingBox (0x00b938b0): the cylinders that collide. The actor has two."""
    v, low, high = m.log['values'], None, None
    for n in ('own', 'other'):
        if v[f'{n}.CollideActors']:
            r, h = real(v[f'{n}.CollisionRadius']), real(v[f'{n}.CollisionHeight'])
            at = [real(v[f'{n}.Translation+{4 * k}']) for k in range(3)]
            a, b = [at[0] - r, at[1] - r, at[2] - h], [at[0] + r, at[1] + r, at[2] + h]
            low, high = (a, b) if low is None else ([min(x, y) for x, y in zip(low, a)], [max(x, y) for x, y in zip(high, b)])
    m.uc.mem_write(args[0], struct.pack('<6f', *low, *high))
    return args[0]


for name, pc, end, kind, title in (('size_of_a_node', 0xEAA0E0, 0xEAA115, 'NavigationPoint', 'ANavigationPoint::GetBoundingCylinder'),
                                   ('size_of_a_pawn', 0xF36D80, 0xF36DD8, 'TdBotPawn', 'APawn::GetBoundingCylinder'),
                                   ('size_of_an_actor', 0xB965E0, 0xB96655, 'KActor', 'AActor::GetBoundingCylinder')):
    CASES.append(Case(name, pc, end, 'src/core/me_training.cpp:46', {'self': kind, 'own': 'CylinderComponent', 'other': 'CylinderComponent'},
        [*[F(f'{n}.{k}', 'f', 1, 200, far=False) for n in ('own', 'other') for k in ('CollisionRadius', 'CollisionHeight')],
         *[F(f'{n}.Translation+{4 * k}', 'f', choices=[0, 0, bits(20.), bits(-35.)]) for n in ('own', 'other') for k in range(3)], F('own.CollideActors', 'b'), F('other.CollideActors', 'b', choices=[1]),
         *([F('self.CylinderComponent', 'r:own', choices=[0, 1, 1])] if kind != 'KActor' else []),
         *([F('self.CollisionComponent', 'r:own')] if kind == 'TdBotPawn' else [])],
        [('radius', 'f'), ('height', 'f')], title=title, blocks={'radius': 4, 'height': 4}, args=['&radius', '&height'], host_args=['radius', 'height'], host='native:GetBoundingCylinder',
        words={'self.ObjectFlags': 0, 'self.Outer': 0} if kind == 'TdBotPawn' else {}, arrays={'self.Components': 2}, refs={'self.Components[0]': 'own', 'self.Components[1]': 'other'}, code=[(0xB965E0, 0xB96655)], stubs={0xB938B0: Stub('the box of what collides', 2, box)}))


def rand(m, this, args):
    seed = m.log['rand'] = (m.log.get('rand', m.log['values']['seed']) * 214013 + 2531011) & 0xFFFFFFFF
    return seed >> 16 & 32767


def told(name, *fields):
    """A call of the native `name` on the tree of the agent: counted, with its arguments."""
    def call(m, this, args):
        m.log['event.' + name] = m.log.get('event.' + name, 0) + 1
        for n, f in enumerate(fields):
            m.log[f'event.{name}.{f}'] = args[n]
        return 0
    return call


DEATHS = {'SetAnim': ('Sequence', 'Sequence+4'), 'PlayAnim': ('bLoop', 'InRate', 'StartTime'), 'SetBlendTarget': ('BlendTarget', 'BlendTime')}
CASES.append(Case('crowd_death', 0xFBCA90, 0xFBCB55, 'src/core/me_training.cpp:play_crowd_death',
    {'self': 'CrowdAgent', 'spawner': 'SeqAct_CrowdSpawner', 'clip': 'AnimNodeSequence', 'mix': 'AnimNodeBlend'},
    [F('seed', 'i', 0, 2000000000), F('self.Spawner', 'r:spawner', choices=[1]), F('self.ActionSeqNode', 'r:clip', choices=[0, 1, 1, 1]), F('self.ActionBlendNode', 'r:mix', choices=[0, 1, 1, 1]),
     F('spawner.ActionBlendTime', 'f', 0, 2), F('self.AgentState', 'y', 0, 3), F('self.bRotateToTargetRot', 'b'), F('self.EndActionTime', 'f', 0, 100),
     *[F(f'spawner.DeathAnimNames[{n}]' + plus, 'i', choices=[k]) for n, x in enumerate((1, 2, 3)) for plus, k in (('', x), ('+4', 0))]],
    [('self.AgentState', 'y'), ('self.EndActionTime', 'f'), ('self.bRotateToTargetRot', 'b'),
     *[(f'event.{n}', 'i') for n in DEATHS], *[(f'event.{n}.{f}', 'f' if f in ('InRate', 'StartTime', 'BlendTarget', 'BlendTime') else 'i') for n, x in DEATHS.items() for f in x]],
    title='ACrowdAgent::PlayDeath', arrays={'spawner.DeathAnimNames': 3}, elements={'spawner.DeathAnimNames': 'Core.Object.Vector2D'}, host='native:PlayDeath', host_args=[], globals={0x1A8B7C8: 0x131173E},
    stubs={0x131173E: Stub('rand', 0, rand), 0xCEE1B0: Stub('UAnimNodeBlend::SetBlendTarget', 2, told('SetBlendTarget', *DEATHS['SetBlendTarget'])),
           0xD04450: Stub('UAnimNodeSequence::SetAnim', 2, told('SetAnim', *DEATHS['SetAnim'])), 0xD02C10: Stub('UAnimNodeSequence::PlayAnim', 3, told('PlayAnim', *DEATHS['PlayAnim']))}))

for name, pc, end, slots in (('Play', 0xF3E060, 0xF3E132, {0xF39950: 2}), ('Pause', 0xF3E140, 0xF3E1F2, {0xF39960: 1}), ('Stop', 0xF3E200, 0xF3E2C0, {0xF39970: 0, 0xF39920: 0})):
    CASES.append(Case('movie_' + name.lower(), pc, end, 'src/core/me_training.cpp:movie_' + name.lower(), {'self': 'TextureMovie', 'film': 'CodecMovie'},
        [F('self.Paused', 'b'), F('self.Stopped', 'b'), F('self.Looping', 'b')], [('self.Paused', 'b'), ('self.Stopped', 'b')], title='UTextureMovie::' + name, refs={'self.Decoder': 'film'},
        host='native:' + name, host_args=[], globals={0x1F78AA0: 0, 0x1FFA628: 0}, stubs={at: Stub('the decoder', n, lambda *a: 0) for at, n in slots.items()},
        note='the state only: ours has no decoder of films'))

CASES.append(Case('root_axis_option', 0xCF32A0, 0xCF32E4, 'src/core/natives_anim.cpp:n_SetRootBoneAxisOption', {'self': 'TdAnimNodeSlot', **{f'clip{n}': 'AnimNodeSequence' for n in range(3)}},
    [F('self.CustomChildIndex', 'i', choices=[0xFFFFFFFF, 0, 1, 1, 2, 2]), *[F(f'self.Children[{n}].Anim', f'r:clip{n}', choices=[0, 1, 1, 1]) for n in range(3)], *[F(a, 'i', 0, 2) for a in 'xyz'],
     *[F(f'clip{n}.RootBoneOption[{k}]', 'y', 0, 2) for n in range(3) for k in range(3)]],
    [(f'clip{n}.RootBoneOption[{k}]', 'y') for n in range(3) for k in range(3)], title='UAnimNodeSlot::SetRootBoneAxisOption', args=['x', 'y', 'z'],
    host='native:SetRootBoneAxisOption', arrays={'self.Children': 3}, elements={'self.Children': 'Engine.AnimNodeBlendBase.AnimBlendChild'}, stubs={0xCF0580: cast()}))
