"""Everything that the program of this commit can show is in the package, or the release stops.

    python3 complete.py SRC OUT GAME LANGUAGE...

The game goes on without its films, its menus or its pedestrians and leaves one line in a log, so a package without
them looks well on the host. This asks SRC what its cooks can make, GAME (the PC game) which films it plays, and OUT for
the files. LANGUAGE: the languages with voices on the card. Exit code 1 names each thing that is missing.
"""
import csv
import hashlib
import sys
from pathlib import Path

BANKS = ("audio", "sp01_z0/audio", "sp01_z2/audio", "sp01b/audio")
CROWDS = ("sp01b/characters", "sp01_z0/scene/characters")
MARKS = ("sp00/characters", *CROWDS)


def filled(path):
    return path.is_file() and path.stat().st_size > 0


def films_of_the_game(game):
    """The films that the settings of the game name: before a chapter, while it loads, at the start and at the title."""
    text = next(p for p in (game / "TdGame/Config").iterdir() if p.name.lower() == "defaultengine.ini").read_text(encoding="cp1252")
    story, others = set(), {"attract_movie"}
    section = ""
    for line in text.splitlines():
        line = line.split(";")[0].strip()
        if line.startswith("["):
            section = line.strip("[]").lower()
        elif "=" in line:
            key, value = (part.strip().lower() for part in line.lstrip("+").split("=", 1))
            if section == "loadmovies":
                story.add(value)
            elif section == "tdgame.tdgameengine" and key in ("defaultloadgamemovie", "startupmovies"):
                others.add(value)
    return story, others


def films(out, game, languages):
    story, others = films_of_the_game(game)
    if not story:
        yield "films: the settings of the game name none before a chapter"
    table = out / "films/films.tsv"
    if not filled(table):
        yield "films: films/films.tsv is not there"
        return
    with open(table, encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f, delimiter="\t"))
    spoken = {}
    for r in rows:
        if filled(out / "films" / r["file"]):
            spoken.setdefault(r["name"], set()).add(r["language"])
        else:
            yield f"films: {r['file']} is not there"
    for name in sorted(story | others):
        if name not in spoken:
            yield f"films: {name} is not there"
        elif "-" not in spoken[name]:
            for language in languages:
                if language not in spoken[name]:
                    yield f"films: {name} has no voices in {language}"


def voices(out, languages):
    if not languages:
        yield "voices: no language"
    for bank in BANKS:
        sounds = {}
        for language in languages:
            missing = [n for n in ("audio.vap", "audio.vst") if not filled(out / bank / language / n)]
            for name in missing:
                yield f"voices: {bank}/{language}/{name} is not there"
            if not missing:
                with open(out / bank / language / "audio.vap", "rb") as f:
                    sounds.setdefault(hashlib.file_digest(f, "sha256").hexdigest(), []).append(language)
        for same in sounds.values():
            if len(same) > 1:
                yield f"voices: {bank} speaks the same in {' and '.join(same)}"


def menus(out):
    for name in ("menus.meup", "languages.txt", "menus/TdMainMenu.upk", "menus/alc3.sources", "menus/city/TdMainMenu.vsc"):
        if not filled(out / name):
            yield f"menus: {name} is not there"


def settings(out, game, languages):
    """No chapter and no menu starts without the settings of the PC game, and the texts stand beside them."""
    for part, start in (("Engine", "base"), ("TdGame", "default")):
        names = [p for p in (game / part / "Config").glob("*") if p.name.lower().startswith(start) and p.suffix.lower() == ".ini"]
        if not names:
            yield f"settings: the PC game has none in {part}/Config"
        for name in sorted(names):
            copy = out / "game" / part / "Config" / name.name
            if not copy.is_file() or copy.read_bytes() != name.read_bytes():
                yield f"settings: game/{part}/Config/{name.name} is not the one of the PC game"
    for language in dict.fromkeys(["INT", *languages]):
        if not any((out / "game/TdGame/Localization" / language).glob("*.*")):
            yield f"settings: no texts in {language}"


def reach(out):
    """The draw distances of the level pack. The game draws everything without them, or with those of other scenes, and only the log says so."""
    path = out / "sp01b/levels.reach"
    data = path.read_bytes() if path.is_file() else b""
    if data[:4] != b"VDR1" or len(data) < 12:
        yield "draw distances: sp01b/levels.reach is not there"
        return
    count = int.from_bytes(data[4:8], "little")
    named = {data[12 + 32 * i:44 + 32 * i] for i in range(count)}
    scenes = {hashlib.sha256(p.read_bytes()).digest() for p in out.glob("sp01b/E*/scene/*.vsc")}
    if not named or named != scenes:
        yield "draw distances: sp01b/levels.reach is of other scenes"


def screens(out):
    """The films of televisions and computers. Without its file a screen shows one still picture, or nothing at all."""
    for table in sorted(out.glob("sp*/E*/scene/materials.tsv")):
        where = table.relative_to(out).as_posix().split("/scene/")[0]
        for row in table.read_text(encoding="utf-8").splitlines():
            name, *_, rule = row.split("\t")
            if "=non-2D texture" in rule:
                yield f"screens: {where} {name} has a film that the cook did not get"
            for word in rule.split():
                if word.startswith("film=") and not filled(table.parents[2] / "screens" / f"{word[5:]}.film"):
                    yield f"screens: {where} {name}: {word[5:]}.film is not there"
                elif word.startswith("diagnostic=film-"):
                    yield f"screens: {where} {name}: {word}"


def crowd(out):
    for folder in CROWDS:
        rows = out / folder / "crowd.list"
        meshes = [r.split("\t") for r in rows.read_text(encoding="utf-8").splitlines() if r.startswith("mesh\t")] if filled(rows) else []
        if not meshes:
            yield f"crowd: {folder}/crowd.list names no body"
        for row in meshes:
            if len(row) < 3 or not filled(out / folder / row[2]):
                yield f"crowd: {folder}/{row[2] if len(row) > 2 else '?'} is not there"


def marks(out):
    """The pictures of the bullet marks: a sheet for each chapter, and a table that gives at least one cell."""
    for folder in MARKS:
        table = out / folder / "marks.tsv"
        rows = [r.split("\t") for r in table.read_text(encoding="utf-8").splitlines()] if filled(table) else []
        if not any(len(r) == 2 and r[1].isdigit() for r in rows):
            yield f"marks: {folder}/marks.tsv names no picture"
        for row, sheet in (("sheet", "marks.vtex"), ("shines", "shines.vtex")):
            if (row == "sheet" or any(r[0] == row for r in rows)) and not filled(out / folder / sheet):
                yield f"marks: {folder}/{sheet} is not there"


def check(src, out, game, languages):
    missing = list(voices(out, languages))
    if (src / "tools/me_cook_films.py").is_file():
        missing += films(out, game, languages)
    if (src / "tools/me_cook_menus.cpp").is_file():
        missing += [*menus(out), *settings(out, game, languages)]
    if (src / "src/vita/draw_reach.h").is_file():
        missing += reach(out)
    if (src / "tools/me_screens.h").is_file():
        missing += screens(out)
    if '"--crowd"' in (src / "tools/me_cook_characters.cpp").read_text(encoding="utf-8"):
        missing += crowd(out)
    if '"--marks"' in (src / "tools/me_cook_characters.cpp").read_text(encoding="utf-8"):
        missing += marks(out)
    return missing


def main(argv):
    if len(argv) < 5:
        print(__doc__, file=sys.stderr)
        return 2
    missing = check(*map(Path, argv[1:4]), argv[4:])
    for line in missing:
        print("RED    ", line)
    print(f"package: {len(missing)} things missing, languages {' '.join(argv[4:])}")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
