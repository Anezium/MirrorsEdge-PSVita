#!/usr/bin/env python3
"""The start of the program in the language of the console, on a card that this script makes, up to the main menu.

    me_language_check.py <me_menus_play> <PC game> <packages> <packages of the title> <fonts> <voices> <pictures.meup> <work folder>

<fonts> holds UI_Fonts_Final_<CODE>.upk expanded, <voices> v-<CODE>/<CODE>/audio.vap of me_cook_audio --sample. The
captions come from me_cook_captions beside the program. Needs the packages of the player: a private test.
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import me_languages

VOICES = "INT FRA DEU ESN ITA POL RUS".split()
ALL = "INT FRA DEU ESN ITA POL RUS CZE HUN POR".split()
CONSOLE = {1: "INT", 18: "INT", 2: "FRA", 3: "ESN", 4: "DEU", 5: "ITA", 7: "POR", 17: "POR", 8: "RUS", 16: "POL"}


def make_card(card, languages, game, packages, fonts, voices, captions):
    if card.exists():
        shutil.rmtree(card)
    (card / "audio").mkdir(parents=True)
    (card / "plain").symlink_to(packages)
    for code in VOICES:
        shutil.copytree(voices / f"v-{code}" / code, card / "audio" / code)
    me_languages.card(game, card, languages, fonts, captions, [card / "audio"])
    for part in ("Engine", "TdGame"):
        (card / "game" / part / "Config").symlink_to(game / part / "Config")


def main(arguments):
    program, game, packages, title, fonts, voices, pictures, work = (Path(a) for a in arguments)
    card, bad = work / "card", 0

    def start(name, console, language, speaker, captions=None):
        nonlocal bad
        save = work / "save"
        shutil.rmtree(save, ignore_errors=True)
        save.mkdir()
        try:
            done = subprocess.run([program, "start", card, save, f"{packages}:{title}", str(console), "150", "memory"],
                                  capture_output=True, timeout=110, stdin=subprocess.DEVNULL,
                                  env=dict(os.environ, ME_PICTURES=str(pictures)))
        except subprocess.TimeoutExpired:
            bad += 1
            return print(name, "BAD: hangs")
        out = done.stdout.decode("utf-8", "replace")
        rows = {line.split("\t")[0]: line.split("\t")[1:] for line in out.splitlines()}
        said = rows.get("voices", ["", "", "", "", ""])
        menu = "TdMainMenu" in "".join(rows.get("150", []))
        letters = rows.get("memory", [""])[-2:] == ["without picture 0", "of another package 0"]
        good = (done.returncode == 0 and rows.get("language", [""])[0] == language and said[0] == speaker and
                (said[1] == "ready") == (speaker != "none") and (said[3] == (captions or language) or speaker == "none") and menu and letters)
        bad += not good
        print(f"{name}\tconsole {console}\t{rows.get('language', ['?'])[0]}\tvoices {said[0]}\tcaptions {said[3]}\t{said[4]}\t"
              + ("good" if good else f"BAD: exit {done.returncode} menu {menu} letters {letters} "
                 + done.stderr.decode("utf-8", "replace")[-300:]), flush=True)

    def make(languages):
        make_card(card, languages, game, packages, fonts, voices, program.parent / "me_cook_captions")

    make(ALL)
    for console in [-1, *range(20), 99]:
        language = CONSOLE.get(console, "INT")
        start("all ten", console, language, language if language in VOICES else "INT")
    shutil.rmtree(card / "audio/POL")
    shutil.rmtree(card / "audio/FRA")
    # The captions go with the folder: English ones then.
    for console, language in ((16, "POL"), (2, "FRA")):
        start("no voices of its own", console, language, "INT", captions="INT")
    shutil.rmtree(card / "menus/RUS")
    start("no letters", 8, "INT", "INT")
    shutil.rmtree(card / "game/TdGame/Localization/DEU")
    start("no texts", 4, "INT", "INT")
    (card / "languages.txt").write_text("")
    start("empty list", 5, "INT", "INT")
    for first in ("CZE", "HUN"):
        make([first, "FRA"])
        start("first of the list", 1, first, "INT")
        start("other of the list", 2, "FRA", "FRA")
    shutil.rmtree(card / "audio")
    start("no voices at all", 2, "FRA", "none")
    print("all good" if not bad else f"{bad} bad")
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
