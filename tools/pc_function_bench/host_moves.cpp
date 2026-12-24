// The moves of the player. The file is included, not linked, to reach its local functions.
#include "core/me_parkour.cpp"

#include "core/actor_collision.h"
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
                    SweepContact, const LineTraceQuery* query) override {
        if (++asked != 1) throw std::runtime_error("more than one trace");
        keep("trace.start", start);
        keep("trace.end", end);
        keep("trace.extent", extent);
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        b.loose("trace.flags") = policy ? policy->flags : 0;
        if (b.loose("hit") && hit) hit->time = .5f;
        return b.loose("hit");
    }
    const CollisionStats& stats() const override { return none; }
};

std::function<void()> movement_trace(Bench& b, bool walking_cap) {
    auto world = std::make_shared<AskedWorld>(b);
    set_collision_world(world.get());
    return [&b, world, walking_cap] {
        world->asked = 0;
        const float r = b.number("radius"), h = b.number("height");
        b.loose("ret") = me_movement_trace_for_blocking(b.world, b.object("self"), b.object("pawn"), vector(b, "end"),
                                                       vector(b, "start"), {r, r, h}, nullptr, walking_cap);
    };
}
const pcbench::Register trace("trace_for_blocking", [](Bench& b) { return movement_trace(b, true); });
const pcbench::Register plain("trace_for_blocking_plain", [](Bench& b) { return movement_trace(b, false); });

const pcbench::Register speed("average_speed", [](Bench& b) {
    return [&b] { b.number("ret") = SpeedSamples(b.world, b.object("self")).average(b.number("duration")); };
});
}  // namespace
