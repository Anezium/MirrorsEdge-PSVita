"""Two actors that begin or cease to touch: who hears of it, and in which order. Addresses and field names only."""
import struct
from bench import Case, F
from pcfn import Stub

CASES = []
LISTS = ('self', 'other')


def note(m, what, who):
    m.log['event.trail'] = (m.log.get('event.trail', 0) * 8 + what * 2 + who) & 0xFFFFFFFF


def partner(m, name):
    return m.objects['other' if name == 'self' else 'self']


def ready(m):
    """What each of the two touches already, and the event of the level that hangs on it."""
    given, at = m.log['values'], m.spans_by_label
    for name in LISTS:
        m.uc.mem_write(at['list_' + name], struct.pack('<2I', partner(m, name), 0))
        m.uc.mem_write(m.objects[name] + 0xC4, struct.pack('<Iii', at['list_' + name], given['has_' + name], 2))
        m.uc.mem_write(at['events_' + name], struct.pack('<I', m.objects['sign_' + name]))
        m.uc.mem_write(m.objects[name] + 0x1A8, struct.pack('<Iii', at['events_' + name], 1, 1))


def one_more(m, this, args):
    count = struct.unpack('<i', m.uc.mem_read(this + 4, 4))[0]
    m.uc.mem_write(this + 4, struct.pack('<i', count + args[0]))
    return count


def one_less(m, this, args):
    count = struct.unpack('<i', m.uc.mem_read(this + 4, 4))[0]
    m.uc.mem_write(this + 4, struct.pack('<i', count - args[1]))
    return 0


def level(what):
    def told(m, this, args):
        note(m, what, int(this == m.objects['sign_other']))
        return 1
    return told


def script(what):
    def ran(m, this, args):
        note(m, what, int(this == m.objects['other']))
        if m.log['values']['leaves'] and what == 1:  # a script that ends the pair
            m.uc.mem_write(this + 0xC8, bytes(4))
        return 0
    return ran


def left(m):
    for name in LISTS:
        m.log['event.has.' + name] = struct.unpack('<i', m.uc.mem_read(m.objects[name] + 0xC8, 4))[0]


CODE = [(0xB966C0, 0xB967D8), (0xB8F0A0, 0xB8F0F5), (0x5EE270, 0x5EE2DA), (0xB927C0, 0xB927FC)]
for _name, _pc, _end, _what, _args in (('touch_pair', 0xB967E0, 0xB96821, 'AActor touches another', ['&other', 0, '&at', '&at']), ('touch_left', 0xB93F10, 0xB940C0, 'AActor::EndTouch', ['&other', 0])):
    for _with, _other in (('', 'Trigger'), ('_volume', 'TriggerVolume')):
        CASES.append(Case(_name + _with, _pc, _end, 'src/core/actor_collision.cpp:' + ('begin_pair' if _name == 'touch_pair' else 'end_pair'),
             {'self': 'TdPlayerPawn', 'other': _other, 'sign_self': 'SeqEvent_Touch', 'sign_other': 'SeqEvent_Touch'},
             [F('has_self', 'i', choices=[0, 0, 1] if _name == 'touch_pair' else [1, 1, 0]), F('has_other', 'i', choices=[0, 0, 1] if _name == 'touch_pair' else [1, 1, 0]), F('leaves', 'i', choices=[0, 0, 1] if _name == 'touch_pair' else [0])],
             [('event.trail', 'i'), ('event.has.self', 'i'), ('event.has.other', 'i')], title=_what, host=_name, args=_args, blocks={'list_self': 8, 'list_other': 8, 'events_self': 4, 'events_other': 4, 'at': 12}, readable=['list_self', 'list_other', 'events_self', 'events_other', 'at'],
             scratch={'list_self': 8, 'list_other': 8}, lists={f'{n}.{a}': (b + n, 1) for n in LISTS for a, b in (('Touching', 'list_'), ('GeneratedEvents', 'events_'))}, empty=['self.CollisionComponent', 'other.StateFrame'], setup=ready, after=left, globals={0x2027FD8: 1, 0x1FF9310: 0, 0x1FF9314: 0}, classes={'sign_self': 0x1FFD550, 'sign_other': 0x1FFD550}, code=CODE, rows=64,
             ignored={f'{n}.Touching+4': 'compared as event.has' for n in LISTS},
             stubs={0x40ADC0: Stub('one entry more', 3, one_more), 0x5AEBA0: Stub('entries less', 2, one_less), 0x10DE6C0: Stub('entries less', 4, one_less), 0xB8F5A0: Stub('Touch', 8, script(1)), 0xB8F550: Stub('UnTouch', 1, script(1)),
                    0x11090D0: Stub('find a script', 3, lambda m, this, args: 0), _other + '+0xf4': Stub('UnTouch', 3, script(1)), 'SeqEvent_Touch+0x190': Stub('the event of the level begins', 3, level(2)), 'SeqEvent_Touch+0x194': Stub('the event of the level ends', 3, level(2))},
             note='the mover is self. The place and the normal of the contact are other cases. Ours takes the partner off both lists before the first script'))
