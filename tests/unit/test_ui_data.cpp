// The data behind the menus: texts, stores, lists, profile.
#include "core/config.h"
#include "test.h"
using namespace amr;
using namespace amrtest;

TEST(ui_data_localized_text) {
    // Each answer is the one of 0113ab20, run beside it.
    CHECK(localized_text("plain") == "plain");
    CHECK(localized_text("\"quoted\"") == "quoted");
    CHECK(localized_text("\"open") == "open");
    CHECK(localized_text("a \"b\"") == "a \"b\"");
    CHECK(localized_text("\"a\\\\b\\\"c\"") == "a\\b\"c");
    CHECK(localized_text("\"a\\41b\"") == "aAb");
    CHECK(localized_text("\"a\\nxb\"") == "ab");
    CHECK(localized_text("\"a\\n\xe8\xa7\x92\xe5\xba\xa6\"") == "a\xe5\xba\xa6");  // a letter is one step
    CHECK(localized_text("a\\nb\\tc\\rd\\N\\\"") == "a\nb\tc\rd\\N\\\"");
    CHECK(localized_text("%GAME%Font") == "TdFont");
    CHECK(localized_text("%game%Font") == "%game%Font");
}

TEST(ui_data_localize_order) {
    ConfigDb db; std::string err;
    CHECK(merge_pc_config("Test.int", "[Menu]\r\nOne=\"English\"\r\nTwo=\"Kept ### note\"\r\n", &db, &err));
    CHECK(merge_pc_config("Test.deu", "[Menu]\r\nOne=Erste\r\nOne=Letzte\r\n", &db, &err));
    CHECK(localize(db, "menu", "ONE", "test") == "Letzte");
    CHECK(localize(db, "Menu", "Two", "Test") == "Kept ");
    CHECK(localize(db, "Menu", "Three", "Test").empty());
    CHECK(localize(db, "Menu", "One", "Other").empty());
}
