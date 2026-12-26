#include "../../tools/me_cast_clip.h"
#include "test.h"
#include "temp_dir.h"
#include "vita/me_sp01_vita.h"
#include <algorithm>
#include <fstream>
using namespace amr;

TEST(me_cast_clip_with_a_number_at_its_end_is_found) {
    AnimSet set;
    for (const char* name : {"Windy", "Windy_9", "windy_90", "Still"}) {
        set.sequences.emplace_back();
        set.sequences.back().name = name;
    }
    const Name windy = names().make("Windy");
    const auto numbered = [&](int32_t number) { Name n = windy; n.number = number; return me_cast_clip(set, n); };
    CHECK(numbered(0) == &set.sequences[0]);
    CHECK(numbered(10) == &set.sequences[1]);
    CHECK(numbered(91) == &set.sequences[2]);  // "Windy_90"
    CHECK(numbered(90) == nullptr);
    CHECK(me_cast_clip(set, names().make("Still")) == &set.sequences[3]);
}

TEST(me_cast_uses_the_whole_chapter_and_cross_package_factories) {
    namespace fs = std::filesystem;
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!stage || !data) {
        amrtest::skip("needs ME_FLIGHT_STAGE and ME_SP01_DATA");
        return;
    }
    vita::Sp01VitaSession game;
    vita::Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!game.boot(opt, why) || !game.start(why)) throw std::runtime_error(why);
    const auto& spec = *campaign::chapter_for_id(opt.chapter);
    amrtest::TempDir dir("me-cast-chapter-XXXXXX");
    for (const auto& file : fs::directory_iterator(fs::absolute(stage) / "characters"))
        if (file.path().filename() != "cast.list")
            fs::create_symlink(file.path(), fs::path(dir.path) / file.path().filename());
    auto load = [&](const std::string& owner, const char* type) {
        std::ofstream(dir.path + "/cast.list") << owner << "\t1\tmissing.vsk\tTest.Mesh\t"
                                               << type << "\t\t1\t0 0 0\t0 0 0\n";
        vita::Sp01VitaCharacters cast;
        why.clear();
        return cast.load(game.story().scene.world, dir.path, why, &spec.zones.front());
    };
    CHECK(load("OtherWorld", "placed"));
    CHECK(!load("OtherWorld", "factory"));
    CHECK(why.find("missing.vsk") != std::string::npos);
    CHECK(!load(spec.persistent, "placed"));
    CHECK(why.find("missing.vsk") != std::string::npos);
    const auto& first = spec.zones.front();
    const auto later = std::find_if(spec.sublevels.begin(), spec.sublevels.end(), [&](const auto& level) {
        return std::find(first.begin(), first.end(), level) == first.end();
    });
    CHECK(later != spec.sublevels.end());
    if (later != spec.sublevels.end()) {
        CHECK(!load(*later, "matinee"));
        CHECK(why.find("missing.vsk") != std::string::npos);
    }
}
