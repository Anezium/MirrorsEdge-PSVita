"""Faith's own body in a scene: the slots of her animation tree."""
from bench import Case, F

CHILD = 'Engine.AnimNodeBlendBase.AnimBlendChild'
CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


# One row of weights, for the slots that have its name. A slot has four children here and two in her tree.
SLOTS = {'slot1': 4, 'slot2': 2}
case('scene_weights', 0x12B9FD0, 0x12BA050, 'src/core/animtree.cpp:6867', {'self': 'TdPlayerPawn', **{s: 'TdAnimNodeSlot' for s in SLOTS}},
     [*[F(f'channels+{4 * k}', 'f', -.5, 1.5, edges=[0, 1]) for k in range(3)], F('rows+0', 'i', choices=[7]), F('rows+4', 'i', choices=[0, 1]),
      *[f for s in SLOTS for f in (F(f'{s}.NodeName+0', 'i', choices=[7, 7, 7, 8]), F(f'{s}.NodeName+4', 'i', choices=[0, 1]))],
      *[F(f'{s}.Children[{k}].Weight', 'f', 0, 1) for s, n in SLOTS.items() for k in range(n)]],
     [(f'{s}.Children[{k}].Weight', 'f') for s, n in SLOTS.items() for k in range(n)],
     title='ATdPlayerPawn::MAT_SetAnimWeights, with UAnimNodeSlot::MAT_SetAnimWeights', args=['&infos'], blocks={'infos': 12, 'rows': 0x14, 'channels': 12},
     lists={'infos': ('rows', 1), 'rows+8': ('channels', 3)}, refs={'self.SlotNodes[0]': 'slot1', 'self.SlotNodes[1]': 'slot2'},
     arrays={'self.SlotNodes': 2, **{f'{s}.Children': n for s, n in SLOTS.items()}}, elements={f'{s}.Children': CHILD for s in SLOTS}, code=[(0xCEFC10, 0xCEFE6B)],
     note='the names are compared by the host program here, and by MeMatineeCast::pose_player in the game')
