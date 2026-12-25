#include "core/me_menus.h"
#include "test.h"

using namespace amr;
using Go = MeMenuOrder::Go;

// The four commands that the scripts of the PC game build (UIDataStore_TdGameData.StartGame, the way back to the menu
// and the end of the game).
TEST(me_menu_order_reads_the_commands_of_the_scripts) {
    const auto play = me_menu_order("start Edge_p?LoadCheckpoint=Edge_Start?AllowCPSaving=TRUE?AllowLevelAchievements=TRUE");
    CHECK(play.go == Go::Play && play.chapter == MeChapter::SP01);
    CHECK(play.checkpoint == "Edge_Start" && !play.opening_film);
    CHECK(play.options == "?LoadCheckpoint=Edge_Start?AllowCPSaving=TRUE?AllowLevelAchievements=TRUE");
    const auto tutorial = me_menu_order("start tutorial_p?AllowCPSaving=TRUE?PlayCutSceneMovie");
    CHECK(tutorial.go == Go::Play && tutorial.chapter == MeChapter::SP00 && tutorial.opening_film);
    CHECK(tutorial.checkpoint.empty());
    CHECK(me_menu_order("start TdMainMenu?Game=TdGame.TdMenuGameInfo").go == Go::MainMenu);
    CHECK(me_menu_order("disconnect").go == Go::MainMenu);
    CHECK(me_menu_order("quit").go == Go::Quit);
}

TEST(me_menu_order_refuses_what_it_does_not_know) {
    CHECK(!me_menu_order(""));
    CHECK(me_menu_order("start").go == Go::Unknown);
    const auto absent = me_menu_order("start No_Such_Map?LoadCheckpoint=x");
    CHECK(absent.go == Go::Absent && absent.map == "no_such_map");
    CHECK(me_menu_order("say hello").go == Go::Unknown);
}
