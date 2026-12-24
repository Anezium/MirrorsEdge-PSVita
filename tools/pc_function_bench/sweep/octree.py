"""The order in which UWorld::MultiLineCheck gets the contacts of the octree, for a box: a model of the PC's functions.

0x0102e700 add, 0x0102a9d0 to every node that is touched, 0x0102e5b0 to one node (what can move), 0x0102e360 keep in a node
and split it at the tenth, 0x0102b3a0 the walk of a box, 0x00ec1470 which children. The order of equal times comes from it."""
import numpy as np

F = np.float32
WORLD, MOST, SMALLEST, MANY_NODES = F(262144), 10, F(100), 1000


class Node:
    __slots__ = ('middle', 'half', 'held', 'children')

    def __init__(self, middle, half):
        self.middle, self.half, self.held, self.children = middle, half, [], None

    def child(self, k):
        half = self.half * F(.5)
        return Node(tuple(m + half * F(1 if k & bit else -1) for m, bit in zip(self.middle, (4, 2, 1))), half)


def touched(node, low, high):
    """0x00ec1470: the children that a box touches, from the last to the first."""
    return [k for k in range(7, -1, -1)
            if all(high[a] > node.middle[a] if k & bit else low[a] <= node.middle[a] for a, bit in enumerate((4, 2, 1)))]


class Octree:
    def __init__(self):
        self.root, self.low, self.high, self.nodes, self.alone = Node((F(0),) * 3, WORLD), {}, {}, {}, set()

    def add(self, n, middle, half, moves):
        self.low[n], self.high[n], self.nodes[n] = middle - half, middle + half, 0
        if moves:
            self.alone.add(n)
        self.put(self.root, n)

    def put(self, node, n):
        low, high = self.low[n], self.high[n]
        if n in self.alone:
            while node.children:
                k = 0
                for a, bit in enumerate((4, 2, 1)):
                    if low[a] > node.middle[a]:
                        k |= bit
                    elif high[a] > node.middle[a]:
                        return self.keep(node, n)
                node = node.children[k]
            return self.keep(node, n)
        whole = all(low[a] <= node.middle[a] - node.half and node.middle[a] + node.half <= high[a] for a in range(3))
        if not node.children or whole:
            if self.nodes[n] >= MANY_NODES:
                raise SystemExit('a thing in a thousand nodes')
            return self.keep(node, n)
        for k in touched(node, low, high):
            self.put(node.children[k], n)

    def keep(self, node, n):
        if len(node.held) < MOST or node.children or not node.half * F(.5) > SMALLEST:
            node.held.append(n)
            self.nodes[n] += 1
            return
        held, node.held = node.held + [n], []
        node.children = [node.child(k) for k in range(8)]
        for m in held:
            if m != n:
                self.nodes[m] -= 1
            self.put(node, m)

    def order(self, low, high, reach):
        """The things in reach as the walk of the box from `low` to `high` meets them. `reach(low, high)` is the test of the
        line against a box that is grown already."""
        out, seen = [], set()

        def walk(node):
            for n in node.held:
                if n not in seen:
                    seen.add(n)
                    out.append(n)
            if node.children:
                for k in touched(node, low, high):
                    child = node.children[k]
                    if reach([m - child.half for m in child.middle], [m + child.half for m in child.middle]):
                        walk(child)
        walk(self.root)
        return out


def crosses(start, end, extent):
    """0x0102a760 as far as it matters here: does the line touch the box, grown by the extent."""
    def test(low, high):
        near, far = 0., 1.
        for a in range(3):
            lo, hi, d = float(low[a]) - extent[a], float(high[a]) + extent[a], float(end[a]) - float(start[a])
            if abs(d) < 1e-9:
                if start[a] < lo or start[a] > hi:
                    return False
                continue
            t, u = sorted(((lo - start[a]) / d, (hi - start[a]) / d))
            near, far = max(near, t), min(far, u)
        return near <= far
    return test


def sort(rows, time):
    """qsort of the C library of the PC, for up to eight rows, where it looks for the latest and puts it at the end. Equal
    rows change places, always in the same way. More rows are cut in parts first, which is not modelled: None."""
    if len(rows) > 8:
        return None
    rows = list(rows)
    for last in range(len(rows) - 1, 0, -1):
        top = 0
        for p in range(1, last + 1):
            if time(rows[p]) > time(rows[top]):
                top = p
        rows[top], rows[last] = rows[last], rows[top]
    return rows
