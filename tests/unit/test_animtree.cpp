// Unit tests for the animation tree's blend weights, sequence time advance and
// slot (SetActiveChild / custom anim) transitions.
#include <cmath>

#include "core/animtree.h"
#include "test.h"

using namespace amr;

namespace {

bool near(float a, float b, float tol = 1e-5f) { return std::fabs(a - b) <= tol; }

}  // namespace

// --- blend weights ----------------------------------------------------------
TEST(animtree_blend_snap) {
    AnimBlendState b;
    b.reset(3, 0);
    CHECK_EQ(b.child_count, 3);
    CHECK_NEAR(b.weight_of(0), 1.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.0f, 1e-5f);
    b.set_target(2, 0.0f);
    CHECK_EQ(b.target, 2);
    CHECK_NEAR(b.weight_of(0), 0.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(2), 1.0f, 1e-5f);
    CHECK(!b.blending());
}

TEST(animtree_blend_cross_fade) {
    AnimBlendState b;
    b.reset(4, 0);
    b.set_target(2, 0.4f);
    CHECK(b.blending());
    b.tick(0.2f);
    CHECK_NEAR(b.weight_of(0), 0.5f, 1e-5f);
    CHECK_NEAR(b.weight_of(2), 0.5f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(3), 0.0f, 1e-5f);
    float sum = 0.0f;
    for (int i = 0; i < 4; ++i) sum += b.weight_of(i);
    CHECK_NEAR(sum, 1.0f, 1e-5f);
    b.tick(0.2f);
    CHECK(!b.blending());
    CHECK_NEAR(b.weight_of(0), 0.0f, 1e-5f);
    CHECK_NEAR(b.weight_of(2), 1.0f, 1e-5f);
}

TEST(animtree_blend_retarget_mid_fade) {
    AnimBlendState b;
    b.reset(2, 0);
    b.set_target(1, 1.0f);
    b.tick(0.25f);
    CHECK_NEAR(b.weight_of(0), 0.75f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.25f, 1e-5f);
    // The engine starts the new fade from the current weights, not from the
    // original target, so a rapid idle/run/idle transition never pops.
    b.set_target(0, 0.5f);
    b.tick(0.25f);
    CHECK_NEAR(b.weight_of(0), 0.875f, 1e-5f);
    CHECK_NEAR(b.weight_of(1), 0.125f, 1e-5f);
}

TEST(animtree_blend_rejects_bad_index) {
    AnimBlendState b;
    b.reset(2, 1);
    b.set_target(-1, 0.2f);
    b.set_target(5, 0.2f);
    CHECK_EQ(b.target, 1);
    CHECK_NEAR(b.weight_of(1), 1.0f, 1e-5f);
}

// --- sequence advance and end ----------------------------------------------
TEST(animtree_sequence_loop_wrap) {
    AnimSequenceState s;
    s.play(true, 1.0f, 0.0f);
    s.length = 1.0f;
    CHECK(!s.tick(0.6f, 1.0f));
    CHECK_NEAR(s.time, 0.6f, 1e-5f);
    CHECK(!s.tick(0.6f, 1.0f));
    CHECK_NEAR(s.time, 0.2f, 1e-5f);  // wrapped, still playing
    CHECK(s.playing);
}

TEST(animtree_sequence_end) {
    AnimSequenceState s;
    s.play(false, 1.0f, 0.0f);
    s.length = 1.0f;
    CHECK(!s.tick(0.5f, 1.0f));
    CHECK(s.tick(0.7f, 1.0f));  // reports the end once
    CHECK(!s.playing);
    CHECK_NEAR(s.time, 1.0f, 1e-5f);
    CHECK(!s.tick(0.1f, 1.0f));  // no second end
}

TEST(animtree_sequence_rate_and_global) {
    AnimSequenceState s;
    s.play(true, 2.0f, 0.0f);
    s.length = 2.0f;
    s.tick(0.25f, 1.0f);  // 2 * 0.25
    CHECK_NEAR(s.time, 0.5f, 1e-5f);
    s.tick(0.25f, 0.5f);  // 2 * 0.5 * 0.25
    CHECK_NEAR(s.time, 0.75f, 1e-5f);
    s.stop();
    CHECK(!s.tick(1.0f, 1.0f));
    CHECK_NEAR(s.time, 0.0f, 1e-5f);
}

TEST(animtree_sequence_set_position) {
    AnimSequenceState s;
    s.length = 2.0f;
    s.looping = true;
    s.set_position(2.5f);
    CHECK_NEAR(s.time, 0.5f, 1e-5f);
    s.looping = false;
    s.set_position(3.0f);
    CHECK_NEAR(s.time, 2.0f, 1e-5f);
    s.set_position(-1.0f);
    CHECK_NEAR(s.time, 0.0f, 1e-5f);
    CHECK(!s.playing);
}

// --- slot -------------------------------------------------------------------
TEST(animtree_slot_activate_and_return) {
    // BlendBySlot_Alice: child 0 is the static tree, child 1 is a dynamic slot.
    AnimBlendState slot;
    slot.reset(4, 0);
    // Script PlayCustomAnim -> SetActiveChild(1, 0.2)
    slot.set_target(1, 0.2f);
    slot.tick(0.1f);
    CHECK_NEAR(slot.weight_of(0), 0.5f, 1e-5f);
    CHECK_NEAR(slot.weight_of(1), 0.5f, 1e-5f);

    // The custom sequence ends: the slot fades back to the static child.
    slot.tick(0.1f);
    CHECK_NEAR(slot.weight_of(1), 1.0f, 1e-5f);
    slot.set_target(0, 0.2f);
    slot.tick(0.2f);
    CHECK_NEAR(slot.weight_of(0), 1.0f, 1e-5f);
    CHECK_NEAR(slot.weight_of(1), 0.0f, 1e-5f);
}

TEST(animtree_slot_never_loops_forever) {
    // A one-shot slot animation stops at its length and is reported once; the
    // owning slot then returns to its base child.
    AnimSequenceState custom;
    custom.play(false, 1.0f, 0.0f);
    custom.length = 0.5f;
    CHECK(!custom.tick(0.3f, 1.0f));
    CHECK(custom.tick(0.3f, 1.0f));
    CHECK(!custom.playing);
    CHECK_NEAR(custom.time, 0.5f, 1e-5f);

    AnimBlendState slot;
    slot.reset(2, 1);  // slot active at start
    slot.set_target(0, 0.1f);
    slot.tick(0.1f);
    CHECK_NEAR(slot.weight_of(0), 1.0f, 1e-5f);
}
