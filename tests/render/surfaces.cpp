// c++ -std=c++17 -Isrc tests/render/surfaces.cpp -o /tmp/surfaces && /tmp/surfaces
#include "vita/render_surfaces.h"
#include <cassert>

using namespace amr::vita;

int main() {
    // A skipped frame, a delayed fence and failure to acquire a spare must all be safe.
    DistortionBanks banks;
    unsigned completed = 0, waits = 0, allocations = 0;
    bool available = true;
    const auto acquire = [&](unsigned serial) {
        return banks.acquire(serial, completed, [&] { ++allocations; return available; },
                             [&](unsigned reader) { ++waits; completed = reader; });
    };
    assert(acquire(1) == 0 && !allocations);
    assert(acquire(2) == 1 && allocations == 1 && !waits);
    assert(acquire(3) == 0 && waits == 1 && completed == 1);
    completed = 3;
    assert(acquire(6) == 0 && waits == 1);
    banks = {};
    available = false;
    assert(acquire(7) == 0 && allocations == 1);
    assert(acquire(8) == 0 && allocations == 2 && completed == 7);
    assert(acquire(9) == 0 && allocations == 2 && completed == 8);

    // At most two frames in flight. A frame without refraction must not
    // create a dependency on a bank that it never sampled.
    for (bool spare : {false, true}) {
        available = spare;
        allocations = waits = completed = 0;
        banks = {};
        unsigned last_read[2]{};
        for (unsigned frame = 1; frame <= 1000; ++frame) {
            if (frame > 2) completed = std::max(completed, frame - 2);
            if (frame % 7 == 0) continue;
            const auto bank = acquire(frame);
            assert(bank <= unsigned(spare));
            assert(last_read[bank] <= completed);
            last_read[bank] = frame;
        }
        assert(allocations == 1);
        assert(spare ? waits == 0 : waits == 715);
    }

    assert(!SurfaceEffect::pass(false, true, true, 0));
    assert(!SurfaceEffect::pass(true, false, true, 0));
    assert(!SurfaceEffect::pass(true, true, false, 0));
    assert(!SurfaceEffect::pass(true, true, true, 15));
    assert(SurfaceEffect::pass(true, true, true, 14));

    auto divider = std::make_shared<SurfaceEffect>();
    divider->field.assign(SurfaceEffect::bytes, 128);
    divider->scale = .5f;
    auto darker = std::make_shared<SurfaceEffect>(*divider);
    darker->motion.u = 1.f;
    assert(!same_field(nullptr, *divider, 4));
    assert(same_field(divider.get(), *darker, 4));
    assert(!same_field(divider.get(), *darker, 65));
    darker->pan_v = -.1f;
    assert(!same_field(divider.get(), *darker, 4));
    darker->pan_v = 0;
    darker->field.back() = 129;
    assert(!same_field(divider.get(), *darker, 4));
    FieldUploads left, right;
    assert(left.upload(0, divider));
    assert(!left.upload(0, divider));
    assert(right.upload(0, divider));
    assert(left.upload(1, divider));
    assert(left.upload(0, darker));
    divider.reset();
    assert(left.source[1].expired() && right.source[0].expired());

    const float wvp[] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const SceneBounds boxes[] = {{{-2,-1,-1},{-1,1,1}}, {{2,0,0},{3,1,1}}, {{0,0,0},{1,1,1}}};
    const auto visible = [&](int i) { return scene_bounds_visible(boxes[i], wvp); };
    std::vector<int> draws{2,1,0,1};
    trim_distortion(draws, visible);
    assert((draws == std::vector<int>{2,0}));
    draws.assign(64, 1);
    trim_distortion(draws, visible);
    assert(draws.empty());
    draws.assign(65, 1);
    trim_distortion(draws, visible);
    assert(draws.size() == 65);

    SceneDraw a, b;
    a.material_index = 2;
    a.lightmap_index = 5;
    b = a;
    assert(repeat_reflection(a, b, -1, 0));
    assert(!repeat_reflection(a, b, 0, 0));
    assert(!repeat_reflection(a, b, -1, 1ull << 57));
    b.flags |= kSceneDecal;
    assert(!repeat_reflection(a, b, -1, 0));
    b = a;
    ++b.material_index;
    assert(!repeat_reflection(a, b, -1, 0));
    b = a;
    ++b.lightmap_index;
    assert(!repeat_reflection(a, b, -1, 0));

    SurfaceMotion u, v;
    MotionUniforms last;
    assert(!last.matches(u, -1, 0));
    last = {&u, -1, 0};
    assert(last.matches(u, -1, 0));
    assert(!last.matches(v, -1, 0));
    assert(!last.matches(u, 1, 0));
    assert(!last.matches(u, -1, 1));
    last = {};
    assert(!last.matches(u, -1, 0));

    SecondPrograms state;
    int x, y, z;
    assert(state.vertex(&x) && state.fragment(&y));
    assert(!state.vertex(&x) && !state.fragment(&y));
    assert(!state.vertex(&x) && state.fragment(&z));
    state = {};
    assert(state.vertex(&x) && state.fragment(&z));
}
