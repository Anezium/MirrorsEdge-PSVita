#include "../../tools/me_cast_clip.h"
#include "test.h"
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
