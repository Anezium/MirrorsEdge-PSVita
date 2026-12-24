"""The functions under the bench. Addresses, field names and thresholds only."""
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub
import struct


def vector(m, at):
    return struct.unpack('<3I', m.uc.mem_read(at, 12))


CASES = []
OWNER_OF_HIT = 0x12B0E90


def case(*a, **k):
    CASES.append(Case(*a, **k))


# The trace itself (0x00c10f70) is answered: what counts is what each side asks of the world, and what it does with a hit.
def blocking_trace(m, this, args):
    _, end, start, extent, flags, source, light = args
    given = m.log['values']
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(vector(m, at)):
            m.log[f'trace.{name}+{4 * k}'] = v
    m.log['trace.flags'] = flags
    # Whatever the direction, the PC gives no choice of contacts, and returns "blocked" for any hit it is handed.
    m.log['trace.any_contact'] = 1
    if source != m.objects['pawn'] or light:
        raise BenchFailure('the trace has another source')
    if given['new_chunk']:
        m.set_global(0x20186EC, 0x2010)
    if not given['hit']:
        return 0
    at = m.spans_by_label['record']
    m.uc.mem_write(at + 0x28, struct.pack('<I', m.objects['pawn'] if given['component'] else 0))
    return at


def rise(v, r):
    """Mostly straight up, as the check for free headroom asks it."""
    up, side = r.choice((57., 34., 92., -40., 0., r.uniform(1, 120))), r.choice((0., 0., r.uniform(-60, 60)))
    for k, d in enumerate((side, 0., up)):
        v[f'end+{4 * k}'] = bits(real(v[f'start+{4 * k}']) + d)


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


def movement_trace(name, note):
    """`name` is also the way our function is called: with the walking cap of our own, or without."""
    case(name, 0x11F97E0, 0x11F9857, 'src/core/me_player.cpp:1579',
         {'self': 'TdMove:TdMove_Walking', 'pawn': 'TdPlayerPawn'},
         [*axes('start', -5000, 5000), *axes('end', -5200, 5200),
          F('radius', 'f', 0, 60, edges=[30], far=False), F('height', 'f', 0, 100, edges=[92, 57.5], far=False),
          F('pawn.bCollideWorld', 'b'), F('hit', 'b'), F('component', 'b'), F('new_chunk', 'b')],
         [(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
         [('trace.flags', 'i'), ('trace.any_contact', 'b'), ('pawn.bCollideWorld', 'b'), ('ret', 'b')],
         title='UTdMove::MovementTraceForBlocking', ret='b', shape=rise, note=note, refs={'self.PawnOwner': 'pawn'},
         args=[f'{n}+{4 * k}' for n in ('end', 'start') for k in range(3)] + ['radius', 'radius', 'height'],
         code=[(0x11F3F40, 0x11F4047)], blocks={'record': 0x4C}, readable=['record'],
         stubs={0xC10F70: Stub('trace', 7, blocking_trace),
                0x11731B0: Stub('free the chunks', 1, lambda m, this, args: 0),
                # Slot 0x134 of the component in the hit gives the actor that owns it. Our pawn stands for the component,
                # so this is the function in that slot of a pawn.
                OWNER_OF_HIT: Stub('owner of the component', 1, lambda m, this, args: this)},
         # The temporary memory (its top and its chunk), the world, the class asked of the owner.
         globals={0x20186E0: 0x1000, 0x20186EC: 0x2000, 0x1FFBCA4: 0x3000, 0x1FFA334: 0x4000},
         scratch={0x20186E0: 4, 0x1F75CE0: 0x4C})


movement_trace('trace_for_blocking', 'known wrong rule (the 30-unit check), the red case of the bench')
movement_trace('trace_for_blocking_plain', 'the same function called with allow_walking_cap=false')

case('average_speed', 0x12BA620, 0x12BA829, 'src/core/me_parkour.cpp:774', {'self': 'TdPawn'},
     [F('duration', 'f', 0, 1.5, edges=[.15]), F('self.ASFilterTime', 'f', .5, 2, far=False),
      F('self.ASPollSlots', 'i', choices=[13]), F('self.ASSlotPointer', 'i', 0, 12, far=False)] +
     [F(f'self.ASTimeData[{n}]', 'f', .01, .2, far=False) for n in range(13)] +
     [F(f'self.ASDistanceData[{n}]', 'f', 0, 120) for n in range(13)],
     [('ret', 'f')], title='ATdPawn::GetAverageSpeed', args=['duration'], ret='f',
     arrays={'self.ASTimeData': 13, 'self.ASDistanceData': 13})
