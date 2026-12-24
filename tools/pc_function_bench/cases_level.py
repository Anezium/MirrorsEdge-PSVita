"""Natives that a level or a thing in it asks for. Addresses and field names only."""
import struct
from bench import Case, F, bits, real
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
