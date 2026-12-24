"""The functions under the bench. Addresses, field names and thresholds only."""
from bench import Case, F, bits, real
from pcfn import BenchFailure, Stub
import struct


def vector(m, at):
    return struct.unpack('<3I', m.uc.mem_read(at, 12))


CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


# The known wrong rule. The trace itself (0x00c10f70) is answered: what counts is what each side asks of the world.
def blocking_trace(m, this, args):
    _, end, start, extent, flags, source, light = args
    for name, at in (('end', end), ('start', start), ('extent', extent)):
        for k, v in enumerate(vector(m, at)):
            m.log[f'trace.{name}+{4 * k}'] = v
    m.log['trace.flags'] = flags
    if source != m.objects['pawn'] or light:
        raise BenchFailure('the trace has another source')
    return 0


def rise(v, r):
    """Mostly straight up, as the check for free headroom asks it."""
    up, side = r.choice((57., 34., 92., -40., 0., r.uniform(1, 120))), r.choice((0., 0., r.uniform(-60, 60)))
    for k, d in enumerate((side, 0., up)):
        v[f'end+{4 * k}'] = bits(real(v[f'start+{4 * k}']) + d)


def axes(key, lo, hi, **k):
    return [F(f'{key}+{4 * n}', 'f', lo, hi, **k) for n in range(3)]


case('trace_for_blocking', 0x11F97E0, 0x11F9857, 'src/core/me_player.cpp:1579',
     {'self': 'TdMove:TdMove_Walking', 'pawn': 'TdPlayerPawn'},
     [*axes('start', -5000, 5000), *axes('end', -5200, 5200),
      F('radius', 'f', 0, 60, edges=[30], far=False), F('height', 'f', 0, 100, edges=[92, 57.5], far=False),
      F('pawn.bCollideWorld', 'b')],
     [(f'trace.{n}+{4 * k}', 'f') for n in ('start', 'end', 'extent') for k in range(3)] +
     [('trace.flags', 'i'), ('pawn.bCollideWorld', 'b'), ('ret', 'b')],
     title='UTdMove::MovementTraceForBlocking', ret='b', shape=rise,
     args=[f'{n}+{4 * k}' for n in ('end', 'start') for k in range(3)] + ['radius', 'radius', 'height'], refs={'self.PawnOwner': 'pawn'},
     code=[(0x11F3F40, 0x11F4047)], stubs={0xC10F70: Stub('trace', 7, blocking_trace)},
     # The temporary memory (its top and its chunk), the world, and the hit record that a miss clears.
     globals={0x20186E0: 0x1000, 0x20186EC: 0x2000, 0x1FFBCA4: 0x3000}, scratch={0x20186E0: 4, 0x1F75CE4: 4, 0x1F75D00: 4})

case('average_speed', 0x12BA620, 0x12BA829, 'src/core/me_parkour.cpp:774', {'self': 'TdPawn'},
     [F('duration', 'f', 0, 1.5, edges=[.15]), F('self.ASFilterTime', 'f', .5, 2, far=False),
      F('self.ASPollSlots', 'i', choices=[13]), F('self.ASSlotPointer', 'i', 0, 12, far=False)] +
     [F(f'self.ASTimeData[{n}]', 'f', .01, .2, far=False) for n in range(13)] +
     [F(f'self.ASDistanceData[{n}]', 'f', 0, 120) for n in range(13)],
     [('ret', 'f')], title='ATdPawn::GetAverageSpeed', args=['duration'], ret='f',
     arrays={'self.ASTimeData': 13, 'self.ASDistanceData': 13})
