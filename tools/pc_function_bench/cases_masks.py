"""Which bones a mask takes, the rotations in a clip, and other functions of the animation that had only been read."""
import struct
from bench import Case, F, bits
from pcfn import Stub

CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


def stack(m, n=0):
    from unicorn import x86_const as ux
    return struct.unpack('<I', m.uc.mem_read(m.uc.reg_read(ux.UC_X86_REG_ESP) + 4 * n, 4))[0]


# A mask is made from the names of its first bones. The names are answered with bones, the skeleton is drawn at random.
BONES, FIRST = 14, 3
NEW_LIST, FREE = 0xCF59CD, 0xCF4F77  # places without code: the allocator


def a_skeleton(v, r):
    for b in range(1, BONES):
        v[f'bones+{72 * b + 56}'] = r.randrange(max(0, b - r.choice([1, 1, 2, 5])), b)
    for k in range(FIRST):
        v[f'first+{4 * k}'] = r.choice([r.randrange(BONES), r.randrange(BONES), 0xFFFFFFFF])


def mask_room(m, this, args):
    ours = this == m.objects['self'] + 0xE8
    label = 'weights' if ours else 'starts'
    at = m.spans_by_label[label]
    m.uc.mem_write(this, struct.pack('<Iii', at, args[0], args[0]))
    m.allow(at, 4 * args[0])
    return 0


def mask_name(m, this, args):
    n = m.log['names'] = m.log.get('names', -1) + 1
    return m.log['values'][f'first+{4 * n}']


def mask_zero(m, this, args):
    m.uc.mem_write(stack(m), bytes(stack(m, 2)))
    return 0


def mask_insert(m, this, args):
    data, count = struct.unpack('<Ii', m.uc.mem_read(this, 8))
    at = data + args[0]
    m.uc.mem_write(at + 1, bytes(m.uc.mem_read(at, count - args[0])))
    m.uc.mem_write(this + 4, struct.pack('<i', count + 1))
    return 0


def mask_start(m):
    s = m.objects['self']
    m.uc.mem_write(s + 0xF4, struct.pack('<Iii', 0, 0, 0))
    m.allow(s + 0xE8, 24)
    m.compare(m.spans_by_label['weights'], 4 * BONES), m.allow(m.spans_by_label['edges'], 64)


def mask_edges(m):
    data, count = struct.unpack('<Ii', m.uc.mem_read(m.objects['self'] + 0xF4, 8))
    listed = bytes(m.uc.mem_read(data, count)) if count else b''
    assert len(set(listed)) == len(listed)
    m.log['edge'] = sum(1 << b for b in listed)


case('mask_branches', 0xCF56F0, 0xCF59C4, 'src/core/pose_plan.cpp:BoneMask::set_branches', {'self': 'AnimNodeBlendPerBone', 'mesh': 'TdSkeletalMeshComponent', 'skin': 'SkeletalMesh'},
     [F(f'bones+{72 * b + 56}', 'i', choices=[0]) for b in range(BONES)] + [F(f'first+{4 * k}', 'i', choices=[0]) for k in range(FIRST)] + [F('self.bOnlyJointsBelowParent', 'b')],
     [(f'weights+{4 * b}', 'f') for b in range(BONES)] + [('edge', 'i')], args=[], host_args=[], refs={'self.SkelComponent': 'mesh', 'mesh.SkeletalMesh': 'skin', 'allocator+0': 'table'}, arrays={'self.BranchStartBoneName': FIRST},
     blocks={'bones': 72 * BONES, 'first': 4 * FIRST, 'weights': 4 * BONES, 'starts': 4 * FIRST, 'edges': 64, 'allocator': 4, 'table': 16}, lists={'skin.RefSkeleton': ('bones', BONES)}, readable=['allocator', 'table'],
     words={'table+8': NEW_LIST, 'table+12': FREE}, shape=a_skeleton, edges=False, setup=mask_start, after=mask_edges, globals={0x1F78AA0: 0x1234, 0x2018708: 0}, code=[(0xCF4F00, 0xCF4F76)],
     stubs={0x40ADC0: Stub('make room', 3, mask_room), 0xD19D90: Stub('the bone of a name', 2, mask_name), 0x1311002: Stub('memset', 0, mask_zero), 0x10DC290: Stub('room for more', 1, lambda *a: 64),
            0x40AD30: Stub('insert', 4, mask_insert), NEW_LIST: Stub('new list', 3, lambda m, t, a: m.spans_by_label['edges']), FREE: Stub('free', 1, lambda *a: 0),
            0x404320: Stub('the allocator', 0, lambda m, t, a: m.set_global(0x2018708, m.spans_by_label['allocator']))},
     title='UAnimNodeBlendPerBone, the weights of a mask and its edge')


# The five ways a rotation is packed in a clip. The key is as it stands in the memory of the PC.
KEYS = {'fixed48': (0xD06E10, 0xD06EAB, 2), 'fixed32': (0xD06EB0, 0xD06F5C, 1), 'float96': (0xD06F60, 0xD06FD9, 3), 'interval': (0xD06FE0, 0xD070B2, 1), 'float32': (0xD070C0, 0xD071E4, 1)}


def a_key(way):
    def shape(v, r):
        """A turn of any size, written the way a clip has it: the vector part is never longer than 1."""
        q = [r.gauss(0, 1) * r.choice([1, 1, .01]) for _ in range(3)] + [abs(r.gauss(0, 1))]
        size = sum(a * a for a in q) ** .5 or 1.
        x, y, z = (a / size for a in q[:3])
        if way == 'fixed48':
            a, b, c = (int(k * 32767 + 32767.5) & 0xFFFF for k in (x, y, z))
            v['key+0'], v['key+4'] = a | b << 16, c
        elif way in ('fixed32', 'interval'):
            v['key+0'] = int(x * 1023 + 1023.5) << 21 | int(y * 1023 + 1023.5) << 10 | int(z * 511 + 511.5)
        elif way == 'float96':
            v['key+0'], v['key+4'], v['key+8'] = bits(x), bits(y), bits(z)
        else:
            v['key+0'] = r.getrandbits(32)
        for k in range(3):
            v[f'low+{4 * k}'], v[f'range+{4 * k}'] = bits(r.uniform(-.5, 0)), bits(r.uniform(0, .5))
    return shape


for _n, (_a, _z, _w) in KEYS.items():
    case('key_' + _n, _a, _z, 'src/core/anim.cpp:decode_quat', {}, [F(f'key+{4 * k}', 'i', choices=[0]) for k in range(3)] + [F(f'{b}+{4 * k}', 'f', choices=[0]) for b in ('low', 'range') for k in range(3)],
         [(f'out+{4 * k}', 'f') for k in range(4)], args=['&out'] + (['&low', '&range'] if _n == 'interval' else []), host_args=[], this='key', edges=False,
         blocks={'key': 12, 'out': 16, 'low': 12, 'range': 12}, shape=a_key(_n), near={f'out+{4 * k}': 1e-4 for k in range(4)}, title='FQuat' + _n + 'NoW::ToQuat',
         note='ours makes the turn a unit, the PC leaves the rounding of the key in it')
