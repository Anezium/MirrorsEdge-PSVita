"""Which actor stops which. Addresses, field names and thresholds only."""
from bench import Case, F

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
