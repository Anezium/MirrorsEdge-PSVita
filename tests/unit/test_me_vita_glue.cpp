#include <string>
#include <vector>

#include "test.h"
#include "vita/me_hud_gxm.h"

using namespace amr;
using namespace amr::vita;

TEST(me_vita_glue_hud_straight_alpha_clip_and_order) {
    MeHudGxm stream;
    const MeHudRect rects[] = {
        {-2, -3, 5, 10, 0x80402010}, {0, 0, 1, 1, 0xffffff00},
        {960, 4, 5, 6, 0xffffffff}, {958, 540, 6, 9, 0x80402010},
        {0, 0, 5, 5, 0xffffffff}, {1, 1, 3, 3, 0x80402010},
    };
    CHECK(!stream.update(rects, 6));
    CHECK(stream.init());
    CHECK(stream.update(rects, 6));
    CHECK_EQ(stream.batch_count(), 3u);
    CHECK_EQ(stream.batch(0).quads, 2u);
    CHECK_EQ(stream.batch(1).rgba, 0xffffffffu);
    CHECK_EQ(stream.batch(2).first_quad, 3u);
    const auto& tint = stream.batch(0).tint;
    for (int i = 0; i < 4; ++i) CHECK_NEAR(tint[i], (128 >> i) / 255.f, 0.00001f);
    const auto* v = stream.vertices();
    CHECK(v[0].x == 0 && v[0].y == 0 && v[1].x == 3 && v[1].y == 0);
    CHECK(v[2].x == 3 && v[2].y == 7 && v[3].x == 0 && v[3].y == 7);
    CHECK(v[6].x == 960 && v[6].y == 544);
    std::vector<MeHudRect> full(MeHudGxm::max_quads, {1, 2, 3, 4, 0xffffffff});
    CHECK(stream.update(full.data(), full.size()));
    CHECK_EQ(stream.batch(0).quads, 512u);
    CHECK_EQ(stream.batch(1).first_quad, 512u);
    const auto last = stream.batch(stream.batch_count() - 1);
    CHECK_EQ(last.first_quad + last.quads, full.size());
    full.push_back(full.back());
    CHECK(!stream.update(full.data(), full.size()));
    CHECK_EQ(stream.batch_count(), 0u);
    for (size_t i = 0; i < 200; i += 2) full[i].rgba = 0x12345678;
    CHECK(!stream.update(full.data(), 200));
    CHECK_EQ(stream.batch_count(), 0u);
    CHECK(stream.vertices() == v);
    stream.shutdown();
    stream.shutdown();
    CHECK(!stream.vertices());
}

TEST(me_vita_glue_hud_matches_french_spans_and_pause) {
    ConfigDb db;
    std::string why;
    CHECK(merge_pc_config("TdGameUI.fra", "[TdTutorialMessages]\nJump=Sautez \xc3\xa0 "
                          "l'\xc3\xa9" "chelle\n", &db, &why));
    MeHud hud(db, MeHudLanguage::FRA);
    MeHudGxm stream;
    CHECK(stream.init());
    const auto* v = stream.vertices();
    auto compare = [&] {
        CHECK(stream.update(hud));
        std::vector<MeHudRect> expected;
        hud.draw(expected);
        size_t next = 0;
        for (size_t i = 0; i < stream.batch_count(); ++i) {
            const auto& b = stream.batch(i);
            CHECK_EQ(b.first_quad, next);
            for (size_t j = 0; j < b.quads && next < expected.size(); ++j, ++next) {
                const auto& r = expected[next];
                CHECK_EQ(b.rgba, r.rgba);
                CHECK(v[next*4].x == r.x && v[next*4].y == r.y);
                CHECK(v[next*4+2].x == r.x+r.w && v[next*4+2].y == r.y+r.h);
            }
        }
        CHECK_EQ(next, expected.size());
        CHECK(stream.vertices() == v);
    };
    compare();
    CHECK_EQ(stream.batch_count(), 2u);
    CHECK(hud.prompt("Jump", 2000));
    hud.set_progress("Objectif", "01");
    compare();
    hud.press(MeHudKey::Start);
    compare();
    CHECK_EQ(stream.batch(0).rgba, 0x061525abu);
    hud.enter_game();
    hud.set_reticle(MeHudState::Reticle::Off);
    compare();
    CHECK_EQ(stream.batch_count(), 0u);
}
