"""What the interface asks about the game around it: the PC program against ours.

    amr_me_ui <dir> game <seed> <count> > file ; python game.py file [...]

The tick of the load indicator 0x0129f3c0, which gives the player back when no level is on its way (0x011c32e0), the
player's controller for a scene 0x0129ee40 and for a widget 0x0129d590, the level for both, 0x00c55890 and 0x0129d1b0,
whether the player is signed in, 0x011cdb10, the wish of a widget to have its text laid out again 0x00c55ee0, and what a
scene says of its own places, 0x00c7c250 and 0x00c7c270.

    me_menus_play title <data> <save> <folders> 150 cross 90 events:<seed>:<count> > file

The events of a level that the interface calls, in the running main menu: by a scene 0x0129ed00 and by an action
0x00e6e900. The search for the events in the sequences 0x00e348b0 is the one of the engine: here it gives them all.
The step that all scenes share has a bench of its own (stack.py).
"""
import pathlib, sys

from bench import ENGINE, PROCESS_EVENT, Tree

TICK, STEP = 0x129F3C0, 0x129EAE0
PLAYER_OF_SCENE, PLAYER_OF_WIDGET, LEVEL_OF_SCENE, LEVEL_OF_WIDGET = 0x129EE40, 0x129D590, 0xC55890, 0x129D1B0
WORLD, SIGNED_IN = 0x1FFBCA4, 0x11CDB10
EVENT_OF_SCENE, EVENT_OF_ACTION, OWNER_OF_ACTION = 0x129ED00, 0xE6E900, 0xE6CE00
GAME_SEQUENCE, ROOT, FIND_EVENTS = 0xEEDB40, 0xE331D0, 0xE348B0
CHECK_ACTIVATE, LINK = 0x180, 0x2C  # a slot, and the size of a link
CONTROLLER, SCENE = 'ATdPlayerController', 'UTdUIScene_LoadIndicator'
FORMATTING, FACES_DONE, FACE_DONE = 0x194, 0x1C4, 0x1C8  # slots
FLAGS = ('bShouldBeLoaded', 'bHasLoadRequestPending', 'bHasUnloadRequestPending', 'bIsVisible')


def compare(path):
    rows = [line.split('\t') for line in pathlib.Path(path).read_text(encoding='utf-8').splitlines()]
    pc = Tree()
    pc.answer(STEP, 1, lambda a: 0, 4)
    scene, widget, controller, hud = pc.object(SCENE), pc.object('UTdUIObject'), pc.object(CONTROLLER), pc.object('ATdHUD')
    info, level = pc.object('AWorldInfo'), pc.object('ULevelStreamingKismet')
    heard = []

    def notify(a):
        if pc.this() == hud:
            access, kind = pc.read(a[1], '<IB')
            heard.append(['heard', str(access & 1), str(kind)])
        return 0
    table = pc.new('<220I', *pc.read(pc.read(hud, '<I'), '<220I'))
    pc.write(table + PROCESS_EVENT, '<I', pc.thunk(3, notify, 12))
    pc.write(hud, '<I', table)
    pc.put(controller, CONTROLLER, 'myHUD', '<I', hud)
    pc.array(info, 'AWorldInfo', 'StreamingLevels', [level])
    world = pc.alloc(0x100)
    pc.write(world + 0x50, '<I', pc.alloc(0x100))
    pc.write(pc.read(world + 0x50, '<I') + 0x3C, '<I', pc.new('<I', info))
    engine = pc.read(ENGINE, '<I')
    names = {0: 'none', controller: 'controller', info: 'info'}

    def flag(at, kind, field, on):
        for f in kind_fields(pc, kind):
            for part in f[4].split():
                if part.split(':')[0] == field:
                    now, bit = pc.read(at + f[0], '<I'), 1 << int(part.split(':')[1])
                    pc.write(at + f[0], '<I', now | bit if on else now & ~bit)
                    return
        raise KeyError(field)

    asked, checked, wrong, order = {}, 0, 0, None
    for line, row in enumerate(rows):
        if row[0] == 'round':
            order, v = row[1:], [int(x) for x in row[1:]]
            pc.write(WORLD, '<I', world if v[0] else 0)
            for name, on in zip(FLAGS, v[1:5]):
                flag(level, 'ULevelStreamingKismet', name, on)
            flag(scene, SCENE, 'bIsLoadingLevel', v[5])
            pc.put(scene, SCENE, 'PlayerController', '<I', controller if v[6] else 0)
            pc.put(pc.player, 'UPlayer', 'Actor', '<I', controller if v[7] else 0)
            pc.put(scene, 'UUIScene', 'PlayerOwner', '<I', pc.player if v[8] else 0)
            pc.write(engine + 0x2C0, '<I', v[8])
            heard.clear()
            if v[0] or not (v[5] and v[6]):  # no level: a player cannot be there
                pc.call(TICK, scene, 0.03)
            index = v[9]
            asked = {'scene player': (PLAYER_OF_SCENE, scene, index), 'widget player': (PLAYER_OF_WIDGET, widget, min(index, 0)),
                     'scene level': (LEVEL_OF_SCENE, scene), 'widget level': (LEVEL_OF_WIDGET, widget)}
            ours = []
        elif row[0] == 'heard':
            ours.append(row)
        elif row[0] == 'ticked':
            if v[0] or not (v[5] and v[6]):
                checked += 1
                if ours != heard:
                    wrong += 1
                    if wrong < 9:
                        print('  line', line + 1, order, 'ours', ours, 'PC', heard)
        elif row[0] == 'marks':
            flag(scene, 'UUIScene', 'bUpdateScenePositions', int(row[1]))
            flag(scene, 'UUIScene', 'bRefreshStringFormatting', 0)
            pc.put(widget, 'UUIObject', 'OwnerScene', '<I', scene if int(row[2]) else 0)
            slot = lambda at, n: pc.read(pc.read(at, '<I') + n, '<I')
            pc.call(slot(widget, FORMATTING), widget)
            done, count = pc.call(slot(scene, FACE_DONE), scene, 0), pc.call(slot(scene, FACES_DONE), scene)
            told = pc.read(scene + pc.offset('UUIScene', 'bUpdateDockingStack'), '<I') >> 5 & 1
            checked += 1
            if [str(done), str(told)] != row[3:] or count != 4 * done:
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, row, 'PC', done, count, told)
        elif row[0] == 'answer':
            if row[1] == 'scene level' and not v[0]:
                continue  # the PC reads through nothing there
            checked += 1
            answer = names.get(pc.call(*asked[row[1]]), 'other')
            if answer != row[2]:
                wrong += 1
                if wrong < 9:
                    print('  line', line + 1, order, row[1], 'ours', row[2], 'PC', answer)
    more = events(pc, [row for row in rows if row[0] in ('events', 'raise', 'raised')])
    checked, wrong = checked + more[0], wrong + more[1]
    signed = [pc.call(SIGNED_IN, 0, pad) for pad in range(4)]
    checked, wrong = checked + 4, wrong + sum(s != 1 for s in signed)
    print(pathlib.Path(path).name, checked, 'values,', wrong, 'different,', sum(r[0] == 'heard' for r in rows), 'told the player')
    return wrong or not checked


def events(pc, rows):
    if not rows:
        return 0, 0
    scene, action, info, player = pc.object('UTdUIScene'), pc.object('UUIAction_ActivateLevelEvent'), pc.object('AWorldInfo'), pc.object(CONTROLLER)
    world = pc.alloc(0x100)
    pc.write(world + 0x50, '<I', pc.alloc(0x100))
    pc.write(pc.read(world + 0x50, '<I') + 0x3C, '<I', pc.new('<I', info))
    pc.write(WORLD, '<I', world)
    pc.put(scene, 'UUIScene', 'PlayerOwner', '<I', pc.player)
    pc.put(pc.player, 'UPlayer', 'Actor', '<I', player)
    pc.answer(OWNER_OF_ACTION, 1, lambda a: scene, 0)
    pc.answer(GAME_SEQUENCE, 1, lambda a: 1, 0)
    pc.answer(ROOT, 1, lambda a: 1, 0)
    links = pc.alloc(2 * LINK)
    pc.write(action + pc.offset('USequenceOp', 'OutputLinks'), '<III', links, 2, 2)
    told, listed = [], []

    def find(a):
        pc.write(a[1], '<III', pc.new('<%dI' % len(listed), *listed), len(listed), len(listed))
        return 0
    pc.answer(FIND_EVENTS, 3, find, 12)

    def tell(a):
        told.append('%d %s' % (listed.index(pc.this()), 'player' if a[0] == info and a[1] == player else 'nobody'))
        return 1
    table = pc.new('<220I', *pc.read(pc.table('USeqEvent_RemoteEvent'), '<220I'))
    pc.write(table + CHECK_ACTIVATE, '<I', pc.thunk(5, tell, 20))
    pc.mark()
    checked = wrong = 0
    for row in rows:
        if row[0] == 'events':
            pc.reset()
            listed.clear()
            for one in row[1:]:
                name, on = one.rsplit(' ', 1)
                at = pc.object('USeqEvent_RemoteEvent')
                pc.write(at, '<I', table)
                pc.put(at, 'USeqEvent_RemoteEvent', 'EventName', '<II', pc.name(name.lower()), 0)
                pc.write(at + 0xDC, '<I', int(on))
                listed.append(at)
        elif row[0] == 'raise':
            told.clear()
            name = pc.name(row[2].lower())
            if row[1] == 'scene':
                answer = pc.call(EVENT_OF_SCENE, scene, name, 0)
            else:
                pc.put(action, 'UUIAction_ActivateLevelEvent', 'EventName', '<II', name, 0)
                for i in range(2):
                    pc.write(links + i * LINK + 0x18, '<I', 0)
                pc.call(EVENT_OF_ACTION, action)
                answer = sum((pc.read(links + i * LINK + 0x18, '<I') & 1) << i for i in range(2))
        else:
            checked += 1
            if [str(answer), *told] != row[1:]:
                wrong += 1
                if wrong < 9:
                    print('  events ours', row[1:], 'PC', answer, told)
    return checked, wrong


def kind_fields(pc, kind):
    while kind in pc.native:
        yield from pc.native[kind]['fields']
        kind = pc.native[kind].get('super')


if __name__ == '__main__':
    sys.exit(1 if sum(compare(p) for p in sys.argv[1:]) else 0)
