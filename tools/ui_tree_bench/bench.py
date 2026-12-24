"""States, focus and navigation of the widgets: the PC program against ours, on the scenes of the player.

`amr_me_ui <dir> drive <scene> <seed> <orders>` writes a tree of widgets, random orders to them, and what our
functions did. Here the same tree is built in the memory of the emulated PC program, with the vtables of its own
classes, and its own functions get the same orders. Every state stack, priority, player mask, focus entry, tab index
and neighbour must be the same after each order, and so must the order of the calls to script.

Scripts do not run on either side: both get the same answers, one in eleven of them a no.

    python bench.py <file written by drive> [...]
"""
import json, pathlib, struct, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / 'ui_text_bench'))
from pc import Pc, f32  # noqa: E402
from unicorn import x86_const as ux  # noqa: E402

TABLE = 'E:/PSVita/UE3-RE/out/mirrorsedge.json'
FIND_FUNCTION, ACTIVATE_EVENT, RESTYLE = 0x11090D0, 0xC634B0, 0xC81910
PROCESS_EVENT, PROCESS_DELEGATE = 0xF4, 0xF8  # slots
ACTIVATE, DEACTIVATE, FIRST_STATE = 0xC59A40, 0xC59D10, 0xC5EDA0
CLASS_DEFAULT, CONSTRUCT, HELP_BINDINGS = 0x10FC960, 0x1110DD0, 0xC74950
MAKE, REBUILD, ENABLE, SET_FOCUS, FOCUS_CHILD, KILL_FOCUS = 0x1B4, 0x128, 0x12C, 0x160, 0x164, 0x168
IS_GAME, ENGINE, IDENTITY = 0x2027FD8, 0x1FF8B20, 0x1F734E0
ONES = [float(i % 5 == 0) for i in range(16)]  # the matrix that turns nothing
ANSWER_AT = {'IsStateAllowed': 12, 'ActivateState': 8, 'DeactivateState': 8}


class Tree(Pc):
    def __init__(self):
        super().__init__()
        data = json.loads(pathlib.Path(TABLE).read_text(encoding='utf-8'))
        self.native, self.types, self.kinds, self.at, self.models = data['classes'], {}, {}, {}, {}
        self.names, self.calls, self.answers, self.ids = {}, [], 0, {}
        for address, name in data['globals'].items():
            if name.startswith('FName_'):
                self.names[len(self.names) + 1000] = name[6:]
                self.write(int(address, 16), '<II', len(self.names) + 999, 0)
            elif name.endswith('::PrivateStaticClass') and name[:-20] in self.native:
                self.write(int(address, 16), '<I', self.type(name[:-20]))
        self.write(IS_GAME, '<I', 1)
        self.write(IDENTITY, '<16f', *ONES)
        engine, self.player = self.alloc(0x400), self.alloc(0x100)
        self.write(engine + 0x2BC, '<III', self.new('<I', self.player), 1, 1)
        self.interaction, view = self.object('UTdUIInteraction'), self.alloc(0x100)
        self.write(engine + 0x2C8, '<I', view)
        self.write(view + 0x5C, '<I', self.interaction)
        self.write(ENGINE, '<I', engine)
        self.answer(CLASS_DEFAULT, 1, lambda a: self.model(self.kinds[self.this()]), 4)
        self.answer(CONSTRUCT, 10, lambda a: self.state(a[1], self.kinds[a[0]]), 0)
        self.answer(HELP_BINDINGS, 1, lambda a: 0, 4)  # the keys of tool tips and context menus are left out of ours
        table = self.native['UUIScreenObject']['vtable']
        self.answer(FIND_FUNCTION, 3, lambda a: a[0], 12)
        self.answer(ACTIVATE_EVENT, 6, self.event, 24)
        self.answer(RESTYLE, 4, lambda a: self.tell('restyle'), 16)
        self.answer(self.read(table + PROCESS_EVENT, '<I'), 3, self.script, 12)
        self.answer(self.read(table + PROCESS_DELEGATE, '<I'), 5, self.delegate, 20)

    def type(self, name):
        """A class as the program sees it: the link to its super class."""
        if name not in self.types:
            self.types[name] = at = self.alloc(0x200)
            self.kinds[at] = name
            above = self.native[name].get('super')
            if above in self.native:
                self.write(at + 0x3C, '<I', self.type(above))
        return self.types[name]

    def offset(self, kind, field):
        if (kind, field) not in self.at:
            name = kind
            while not (hit := [f[0] for f in self.native[name]['fields'] if f[4].split(':')[0] == field]):
                name = self.native[name]['super']
            self.at[kind, field] = hit[0]
        return self.at[kind, field]

    def object(self, kind):
        at = self.alloc(self.native[kind]['size'] + 16)
        self.write(at, '<I', self.native[kind]['vtable'])
        self.write(at + 0x34, '<I', self.type(kind))
        return at

    def put(self, at, kind, field, form, *v):
        self.write(at + self.offset(kind, field), form, *v)

    def array(self, at, kind, field, values, stride=4):
        data = self.new('<%dI' % len(values), *values) if values else 0
        self.put(at, kind, field, '<III', data, len(values) * 4 // stride, len(values) * 4 // stride)

    def items(self, at, field):
        data, count = self.read(at + self.offset('UUIScreenObject', field), '<II')
        return [self.read(data + 4 * i, '<I') for i in range(count)]

    # ---- what the program calls ----
    def this(self):
        return self.uc.reg_read(ux.UC_X86_REG_ECX)

    def tell(self, what):
        self.calls.append((self.ids.get(self.this(), '?'), what))
        return 1

    def event(self, a):
        return self.tell(self.kinds[a[1]][1:])

    def script(self, a):
        name = self.names.get(a[0], '?%x' % a[0])
        if name in ANSWER_AT:
            self.answers += 1
            self.write(a[1] + ANSWER_AT[name], '<I', int((self.answers * 2654435761 & 0xFFFFFFFF) % 11 != 0))
        if name != 'CanShowToolTips':  # tool tips are left out of ours: the question changes nothing
            self.tell(name)
        return 0

    def delegate(self, a):
        target, function = self.read(a[2], '<II')
        if function:
            self.calls.append((self.ids.get(target or self.this(), '?'), self.names[function]))
        return 0

    # ---- the tree ----
    def build(self, rows):
        self.nodes = []
        client = self.object('UTdGameUISceneClient')
        self.put(self.interaction, 'UUIInteraction', 'SceneClient', '<I', client)
        for row in rows:
            number, chain, parent = int(row[0]), row[1].split('<'), int(row[2])
            kind = next('U' + c for c in chain if 'U' + c in self.native)
            at = self.object(kind)
            self.nodes.append(at)
            self.ids[at] = str(number)
            hidden, never, mask, private, tab = (int(v) for v in row[3:8])
            self.put(at, kind, 'bHidden', '<I', hidden | 2 | never << 2)
            self.put(at, kind, 'PlayerInputMask', '<B', mask)
            self.put(at, kind, 'ZDepth', '<f', float(row[8]))
            self.array(at, kind, 'FocusControls', [0, 0], 8)
            self.array(at, kind, 'FocusPropagation', [0] * 5, 20)
            if number:
                scene, owner = self.nodes[0], self.nodes[parent] if parent else 0
                self.put(at, kind, 'Owner', '<II', owner, scene)
                self.put(at, kind, 'PrivateFlags', '<I', private)
                self.put(at, kind, 'TabIndex', '<i', tab)
                self.put(at, kind, 'DockTargets', '<I', at)
                self.write(at + self.offset(kind, 'DockTargets') + 0x2C, '<4B', 4, 4, 4, 4)  # tied to nothing
                self.put(at, kind, 'RenderBounds', '<4f', *map(float, row[9:13]))
                self.write(at + self.offset(kind, 'Rotation') + 16, '<16f', *ONES)
                self.put(at, kind, 'Position', '<4f4B4B', *map(float, row[9:13]), 1, 1, 1, 1, 0, 0, 0, 0)
            else:
                self.put(at, kind, 'SceneClient', '<I', client)
                self.put(at, kind, 'PlayerOwner', '<I', self.player)
            states = [self.state(at, 'U' + name) for name in row[13:]]
            self.array(at, kind, 'InactiveStates', states)
        for i, at in enumerate(self.nodes):
            kids = [self.nodes[int(r[0])] for r in rows if int(r[2]) == i]
            self.array(at, 'UUIScreenObject', 'Children', kids)

    def model(self, kind):
        """The default object of a class of states."""
        if kind not in self.models:
            self.models[kind] = at = self.object(kind)
            self.put(at, 'UUIState', 'StackPriority', '<B', self.priority[kind[1:]])
        return self.models[kind]

    def state(self, widget, kind):
        at = self.object(kind)
        self.write(at + 0x28, '<I', widget)
        self.write(at + 0x38, '<I', self.model(kind))  # the archetype
        self.put(at, 'UUIState', 'StackPriority', '<B', self.priority[kind[1:]])
        self.ids[at] = '%s.%s' % (self.ids[widget], kind[1:])
        return at

    def defaults(self, widget, first, *states):
        at = self.nodes[widget]
        self.put(at, 'UUIScreenObject', 'InitialState', '<I', 0 if first == '-' else self.type('U' + first))
        self.array(at, 'UUIScreenObject', 'DefaultStates', [0 if s == '-' else self.type('U' + s) for s in states])

    def bind(self, widget, target, function):
        number = next((k for k, v in self.names.items() if v == function), len(self.names) + 1000)
        self.names[number] = function
        self.put(self.nodes[widget], 'UUIScreenObject', '__NotifyActiveStateChanged__Delegate', '<III',
                 self.nodes[target], number, 0)

    def id(self, at):
        return int(self.ids[at]) if at else -1

    def state_line(self, i):
        at, out = self.nodes[i], ['is', str(i)]
        for state in self.items(at, 'StateStack'):
            mask, priority = self.read(state + self.offset('UUIState', 'PlayerIndexMask'), '<BB')
            out.append('%s:%d:%d' % (self.ids[state].split('.')[1], priority, mask))
        data = self.read(at + self.offset('UUIScreenObject', 'FocusControls'), '<I')
        return out + ['focus:%d:%d' % tuple(map(self.id, self.read(data, '<II')))]

    def link_line(self, i):
        at = self.nodes[i]
        data = self.read(at + self.offset('UUIScreenObject', 'FocusPropagation'), '<I')
        near, tab = (0, 0, 0, 0), 0
        if i:
            near = self.read(at + self.offset('UUIObject', 'NavigationTargets'), '<4I')
            tab = self.read(at + self.offset('UUIObject', 'TabIndex'), '<i')
        return ['links', str(i), str(tab), ' '.join(str(self.id(v)) for v in self.read(data, '<4I')),
                ' '.join(str(self.id(v)) for v in near)]

    def order(self, row):
        at = self.nodes[int(row[1])]
        slot = lambda n: self.read(self.read(at, '<I') + n, '<I')
        if row[0] in ('activate', 'deactivate'):
            return self.call(ACTIVATE if row[0] == 'activate' else DEACTIVATE, at, self.type('U' + row[2]), 0, 0)
        if row[0] == 'first':
            return self.call(FIRST_STATE, at, 0)
        if row[0] == 'make':
            return self.call(slot(MAKE), at)
        if row[0] == 'focus':
            return self.call(slot(SET_FOCUS), at, 0, 0)
        if row[0] == 'focus_child':
            return self.call(slot(FOCUS_CHILD), at, self.nodes[int(row[2])] if int(row[2]) >= 0 else 0, 0)
        if row[0] == 'kill_focus':
            return self.call(slot(KILL_FOCUS), at, 0, 0)
        if row[0] == 'enable':
            return self.call(slot(ENABLE), at, int(row[2]), 0)
        return self.call(slot(REBUILD), at)


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    # The class defaults of the player's package, as our side printed them.
    states = [r[1:] for r in rows if r[0] == 'state']
    pc.priority = {name: int(priority) for name, _, priority in states}
    for name, above, _ in states:  # a class of script alone runs the functions of the one above it
        if 'U' + name not in pc.native:
            pc.native['U' + name] = {**pc.native['U' + above], 'fields': [], 'super': 'U' + above}
    pc.build([r[1:] for r in rows if r[0] == 'node'])
    for row in rows:
        if row[0] == 'default':
            pc.defaults(int(row[1]), *row[2:])
        elif row[0] == 'bound':
            pc.bind(int(row[1]), int(row[2]), row[3])
    checked, wrong, order = {}, 0, None
    for row in rows:
        kind = row[0]
        if kind == 'do':
            if pc.calls:
                wrong += 1
                print('  the PC calls more:', order, pc.calls[:3])
            order, pc.calls = row[1:], []
            answer = pc.order(order)
            continue
        if kind == 'call':
            mine = ['call', *(pc.calls.pop(0) if pc.calls else ('-', 'nothing'))]
        elif kind == 'answer':
            mine = ['answer', str(int(answer != 0))]
        elif kind == 'made':
            mine = [kind, row[1], *(pc.kinds[pc.read(at + 0x34, '<I')][1:] for at in pc.items(pc.nodes[int(row[1])], 'InactiveStates'))]
        elif kind in ('is', 'links'):
            mine = pc.state_line(int(row[1])) if kind == 'is' else pc.link_line(int(row[1]))
        else:
            continue
        checked[kind] = checked.get(kind, 0) + 1
        if mine != row:
            wrong += 1
            if wrong < 9:
                print('  after', order, '\n    ours', row[1:], '\n    PC  ', mine[1:])
            if wrong > 40:
                break
    print(pathlib.Path(path).name, checked, '%d different' % wrong)
    return wrong


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
