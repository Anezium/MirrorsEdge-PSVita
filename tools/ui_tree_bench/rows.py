"""The rows of the stores, UIResourceDataProvider: which properties are fields, and what each shows. PC program against ours.

`amr_me_ui <dir> rows <seed> <count>` fills the properties of each class of rows of the game with random values and writes
what our functions list and answer. Here the same properties are built with the program's own classes of properties, which
turn their values into text themselves.

    python rows.py <file written by rows> [...]
"""
import pathlib, re, struct, sys

from bench import Tree

KIND, FIELDS, GET, EXPORT = 'UUIResourceDataProvider', 0xCCDDE0, 0xCB36B0, 0x140
FROM_SCRIPT, FROM_SET = 0xCB11D0, 0x1286060
OWNER = 0x120  # slot: the class that has a property
OBJECT_FLAG, STRUCT_FLAG, CELLS = 0x10000, 0x100000, 0x64


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()

    def find_name(a):
        text = pc.text(a[0])
        pc.write(pc.this(), '<II', 0 if text in ('', 'None') else pc.name(text), 0)
        return pc.this()
    pc.answer(0x1117920, 3, find_name, 12)

    def give(at, text):
        pc.write(at, '<III', *(pc.string(text) if text else (0, 0, 0)))
        return at
    pc.answer(0x1113310, 1, lambda a: give(a[0], pc.names.get(pc.read(pc.this(), '<I'), 'None')), 4)

    def printf(a):
        form = pc.text(a[1])
        return give(a[0], pc.text(a[2]) if form == '%s' else str(a[2] - (a[2] >> 31 << 32)))
    pc.answer(0x462400, 3, lambda a: give(a[0], '%f' % struct.unpack('<f', struct.pack('<I', a[2]))), 0)  # of a float
    for function in (0x43FC60, 0x56F480, 0x10E2E80):

        pc.answer(function, 4, (lambda a: give(a[0], str(a[1]))) if function == 0x10E2E80 else printf, 0)
    pc.answer(0xCBE650, 2, lambda a: 0, 8)  # GetCustomPropertyValue: no script of the game has one
    resource, surface, ranged = pc.type(KIND), pc.alloc(0x100), pc.alloc(0x100)
    pc.write(0x1FFCA4C, '<I', resource), pc.write(0x1FFC9E8, '<I', surface), pc.write(0x1FFCAE4, '<II', ranged, 1)
    types, tables, cells = {}, {}, pc.new('<5I', 0, 0, 0, 0, 0xCCD9B0)  # the third table of the class, for cells
    owner = pc.thunk(0, lambda a: resource, 0)
    for r in rows:
        if r[0] != 'property' or r[3] in types:
            continue
        kind = types[r[3]] = pc.alloc(0x200)
        pc.uc.mem_write(kind, bytes(0x200))
        pc.write(kind + 0xE4, '<I', {'ObjectProperty': OBJECT_FLAG, 'ClassProperty': OBJECT_FLAG, 'ComponentProperty': OBJECT_FLAG,
                                     'StructProperty': STRUCT_FLAG}.get(r[3], 0))
        table = tables[r[3]] = pc.new('<120I', *pc.read(pc.native['U' + r[3]]['vtable'], '<120I'))
        pc.write(table + OWNER, '<I', owner)
    for name in ('StructProperty', 'MapProperty', 'ArrayProperty', 'DelegateProperty'):
        types.setdefault(name, pc.alloc(0x200))
    # The store of the scripts: the search of a row is the one of rows_of, compared elsewhere; here it is answered.
    there = [0]
    search = pc.thunk(4, lambda a: pc.write(a[0], '<II', there[0], there[0] + CELLS if there[0] else 0) or a[0], 16)
    store = pc.alloc(0x200)
    pc.write(store + 0x78, '<I', pc.new('<9I', *[0] * 8, search))
    refused = pc.new('<4I', *(types[n] for n in ('StructProperty', 'MapProperty', 'ArrayProperty', 'DelegateProperty')))
    for r in rows:
        if r[0] == 'property':
            pc.name(r[1]), [pc.name(n) for n in r[5].split(',') if n], pc.name(r[6][1:]) if r[3] == 'NameProperty' else 0
    pc.mark()

    checked, wrong, kinds, o, last, place, link = 0, 0, {}, 0, 0, 0, 0
    for line, row in enumerate(rows):
        if row[0] == 'row':
            pc.reset()
            o = pc.alloc(0x2000)
            pc.uc.mem_write(o, bytes(0x2000))
            pc.write(o, '<I', pc.table(KIND))
            kind = pc.alloc(0x200)
            pc.uc.mem_write(kind, bytes(0x200))
            pc.write(o + 0x34, '<I', kind)
            pc.write(o + 0x58, '<III', refused, 4, 4)
            pc.write(o + CELLS, '<I', cells)
            link, place = kind + 0x70, 0x200
            continue
        if row[0] == 'property':
            _, name, _, sort, picture, listed, value = row
            value, at = value[1:], o + place
            p = pc.alloc(0x100)
            pc.uc.mem_write(p, bytes(0x100))
            pc.write(p, '<II', tables[sort], 0)
            pc.write(p + 0x2C, '<II', pc.name(name), 0)
            pc.write(p + 0x34, '<I', types[sort])
            pc.write(p + 0x48, '<I', 4)
            pc.write(p + 0x64, '<I', place)
            pc.write(link, '<I', p)
            link, place = p + 0x68, place + 16
            kinds[sort] = kinds.get(sort, 0) + 1
            if sort in ('IntProperty', 'FloatProperty'):
                pc.write(at, '<I', int(value) & 0xFFFFFFFF)
            elif sort == 'BoolProperty':
                pc.write(p + 0x84, '<I', 4), pc.write(at, '<I', 4 * int(value))
            elif sort == 'ByteProperty':
                pc.write(at, '<B', int(value))
                if listed:
                    names = [x for n in listed.split(',') for x in (pc.name(n), 0)]
                    held = pc.alloc(0x80)
                    pc.write(held + 0x44, '<III', pc.new('<%dI' % len(names), *names), len(names) // 2, len(names) // 2)
                    pc.write(p + 0x84, '<I', held)
            elif sort == 'StrProperty':
                pc.write(at, '<III', *(pc.string(value) if value else (0, 0, 0)))
            elif sort == 'NameProperty':
                pc.write(at, '<II', 0 if value == 'None' else pc.name(value), 0)
            elif picture == '1':
                pc.write(p + 0x84, '<I', surface), pc.write(at, '<I', surface if value == '1' else 0)
            continue
        if row[0] == 'fields':
            at = pc.new('<III', 0, 0, 0)
            pc.call(FIELDS, o, at)
            data, count = pc.read(at, '<II')
            mine = ['%s:%d' % (pc.names[pc.read(data + 24 * i, '<I')], pc.read(data + 24 * i + 8, '<B')) for i in range(count)]
            theirs = row[1:]
        elif row[0] == 'cell':
            value = pc.alloc(0x40)
            pc.uc.mem_write(value, bytes(0x40))
            answer = pc.call(GET, o, pc.new('<III', *pc.string(row[1])), value, -1)
            data, size = pc.read(value + 0xC, '<II')
            mine = [str(int(answer != 0)), str(pc.read(value + 8, '<B')), str(int(pc.read(value + 0x18, '<I') != 0)),
                    "'" + (pc.text(data) if size else '')]
            theirs = row[2:]
        elif row[0] in ('asked', 'held'):
            value = pc.alloc(0x40)
            pc.uc.mem_write(value, bytes(0x40))
            tag = 0 if row[1] in ('', 'None') else pc.name(row[1])
            if row[0] == 'asked':
                answer = pc.call(FROM_SCRIPT, o, pc.new('<III', *pc.string(row[1])), value, -1)
            else:
                there[0] = o if row[2] == '1' else 0
                answer = pc.call(FROM_SET, store, pc.name('AnyList'), 0, tag, 0, 0, value)
            data, size, _, image, _, rows_held = pc.read(value + 0xC, '<6I')
            mine = [str(int(answer != 0)), pc.names.get(pc.read(value, '<I'), 'None'), str(pc.read(value + 8, '<B')), str(int(image != 0)),
                    str(rows_held), "'" + (pc.text(data) if size else '')]
            theirs = row[2 if row[0] == 'asked' else 3:]
        else:
            continue
        checked += 1
        if [m.lower() for m in mine] != [t.lower() for t in theirs]:
            wrong += 1
            if wrong < 9:
                print('  line', line + 1, row, '\n    PC  ', mine)
    print(pathlib.Path(path).name, checked, 'answers,', wrong, 'different,', kinds)
    return wrong or not checked


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
