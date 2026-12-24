// The moves of the player. The file is included, not linked, to reach its local functions.
#include "core/me_parkour.cpp"

#include "core/actor_collision.h"
#include "core/ue_math.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
Vec3 vector(Bench& b, const std::string& key) {
    return {b.number(key + "+0"), b.number(key + "+4"), b.number(key + "+8")};
}

// Gives the answer of the case and keeps what was asked.
struct AskedWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    int asked = 0;
    explicit AskedWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) {
        b.number(key + "+0") = v.x;
        b.number(key + "+4") = v.y;
        b.number(key + "+8") = v.z;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        throw std::runtime_error("a sweep in the place of a trace");
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool,
                    SweepContact contact, const LineTraceQuery* query) override {
        if (++asked != 1) throw std::runtime_error("more than one trace");
        keep("trace.start", start);
        keep("trace.end", end);
        keep("trace.extent", extent);
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        b.loose("trace.flags") = policy ? policy->flags : 0;
        b.loose("trace.any_contact") = contact == SweepContact::Any;
        if (b.loose("hit") && hit) {
            hit->time = .5f;
            if (b.given("ground")) hit->location = {start.x, start.y, b.number("ground")};
        }
        return b.loose("hit");
    }
    const CollisionStats& stats() const override { return none; }
};

// The function before and after me/plank-floor: with the walking cap of our own as a choice, or without it.
bool ask(bool (*f)(World&, Object*, Object*, Vec3, Vec3, Vec3, SweepHit*, bool), Bench& b, Vec3 end, Vec3 start, Vec3 extent, bool cap) {
    return f(b.world, b.object("self"), b.object("pawn"), end, start, extent, nullptr, cap);
}
bool ask(bool (*f)(World&, Object*, Vec3, Vec3, Vec3, SweepHit*), Bench& b, Vec3 end, Vec3 start, Vec3 extent, bool) {
    return f(b.world, b.object("pawn"), end, start, extent, nullptr);
}
std::function<void()> movement_trace(Bench& b, bool walking_cap) {
    auto world = std::make_shared<AskedWorld>(b);
    set_collision_world(world.get());
    return [&b, world, walking_cap] {
        world->asked = 0;
        const float r = b.number("radius"), h = b.number("height");
        b.loose("ret") = ask(&me_movement_trace_for_blocking, b, vector(b, "end"), vector(b, "start"), {r, r, h}, walking_cap);
    };
}
const pcbench::Register trace("trace_for_blocking", [](Bench& b) { return movement_trace(b, true); });
const pcbench::Register plain("trace_for_blocking_plain", [](Bench& b) { return movement_trace(b, false); });

const pcbench::Register speed("average_speed", [](Bench& b) {
    return [&b] { b.number("ret") = SpeedSamples(b.world, b.object("self")).average(b.number("duration")); };
});

const pcbench::Register timer("move_timer", [](Bench& b) {
    return [&b] { tick_move_timer(b.world, b.object("self"), b.number("dt")); };
});

#ifndef BENCH_BEFORE_GUARD_MOVES
const pcbench::Register melee("melee_turn", [](Bench& b) {
    return [&b] { tick_bot_melee(b.world, b.object("pawn"), b.object("self"), b.number("dt")); };
});
const pcbench::Register fall("falling_bot", [](Bench& b) {
    auto world = std::make_shared<AskedWorld>(b);
    set_collision_world(world.get());
    return [&b, world] {
        world->asked = 0;
        tick_bot_fall(b.world, b.object("pawn"), b.object("self"));
    };
});
#endif

// The arithmetic of the engine (ue_math.h).
const pcbench::Register sines("sine_table", [](Bench& b) {
    std::vector<float*> out;
    for (int i = 0; i < UeMath::kAngles; ++i) out.push_back(&b.number("table+" + std::to_string(4 * i)));
    return [out] { for (int i = 0; i < UeMath::kAngles; ++i) *out[size_t(i)] = UeMath::get().sin_tab[i]; };
});
const pcbench::Register angles("vector_to_rot", [](Bench& b) {
    return [&b] {
        const Vec3 v = vector(b, "v");
        int32_t rot[3];
        vector_to_rot(&v.x, rot);
        for (int k = 0; k < 3; ++k) b.loose("rot+" + std::to_string(4 * k)) = uint32_t(rot[k]);
    };
});
}  // namespace
#include "host_td_moves.inc"
