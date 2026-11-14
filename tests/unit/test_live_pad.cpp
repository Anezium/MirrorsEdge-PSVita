#include "core/player.h"
#include "test.h"
using namespace amr;
TEST(pad_binding_matches_cooked_endpoints_and_dead_zones) {
    CHECK_EQ(pad_binding_axis(128, false, .3f), 0.f);
    CHECK_EQ(pad_binding_axis(0, true, .3f), 1.f);
    CHECK_EQ(pad_binding_axis(255, false, .3f), 1.f);
    CHECK_EQ(pad_binding_axis(0, false, .3f), -1.f);
    CHECK_EQ(pad_binding_axis(160, false, .3f), 0.f);
    CHECK(pad_binding_axis(160, false, .2f) > 0.f);
    CHECK_NEAR(pad_binding_axis(0, false, .2f, .8f), -.8f, 1e-6);
}
TEST(pad_transcript_rejects_malformed_samples_without_partial_output) {
    std::vector<PadSample> rows;
    std::string why;
    CHECK(parse_pad_script("# replay\n0.02 128 0 255 128 1\n0.04 128 128 128 128 0 # release\n", &rows, &why));
    CHECK_EQ(rows.size(), size_t(2));
    CHECK(rows[0].context_down && !rows[1].context_down);
    CHECK_EQ(rows[1].dt, .04f);
    for (auto text : {"", "0 128 0 128 128 0", ".2 128 0 128 128 0", ".02 256 0 128 128 0",
                      ".02 128 0 128 128 2", ".02 128 0 128 128", ".02 128 0 128 128 0 extra",
                      "nan 128 0 128 128 0", ".02 128 0 128 128 0\ninvalid"}) {
        CHECK(!parse_pad_script(text, &rows, &why));
        CHECK_EQ(rows.size(), size_t(2));
    }
}
