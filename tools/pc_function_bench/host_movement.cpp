// The movement of the pawns (cases_walk.py). The class that moves them is private to the file.
#include "core/movement.cpp"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
struct Mover {
    PawnShape shape{};
    PawnMovementInfo info{};
};
const pcbench::Register calc_velocity("calc_velocity", [](Bench& b) {
    auto* pawn = b.object("self");
    return [&b, pawn] {
        Mover m;
        TdPhysics td{b.world, pawn, m.shape, m.info};
        td.calc_velocity(b.number("dt"), b.number("limit"), b.number("friction"), b.loose("brake") != 0);
    };
});

Vec3 vector(Bench& b, const std::string& key, int from = 0) {
    return {b.number(key + "+" + std::to_string(from)), b.number(key + "+" + std::to_string(from + 4)), b.number(key + "+" + std::to_string(from + 8))};
}
void keep(Bench& b, const std::string& key, const Vec3& v, int from = 0) {
    const float at[]{v.x, v.y, v.z};
    for (int k = 0; k < 3; ++k) b.number(key + "+" + std::to_string(from + 4 * k)) = at[k];
}
// Answers by the number of the question. The same rule is `drawn` in cases_walk.py.
struct NumberedWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit NumberedWorld(Bench& bench) : b(bench) {}
    bool ask(SweepHit* hit) {
        uint32_t h = b.loose("world") + ++b.loose("event.asks") * 0x9E3779B9u;
        const auto draw = [&] { h = h * 0x0019660Du + 0x3C6EF35Fu; return h >> 16; };
        draw();
        if (draw() % 8 >= b.loose("world.often")) return false;
        const uint32_t kind = draw() % 4;
        const float time = float(draw() % 65) / 64.f;
        const auto wall = "world.wall" + std::to_string(draw() % 4);
        const bool guard = draw() % 8 == 0;
        if (!hit) return true;
        *hit = {};
        hit->hit = true;
        hit->time = kind == 0 ? 0.f : kind == 1 ? .03125f : time;
        hit->normal = vector(b, wall);
        hit->actor = b.object(guard ? "guard" : "wall");
        return true;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit* hit, const Vec3* delta, const LineTraceQuery*) override {
        if (delta->x == 0 && delta->y == 0 && delta->z == 0) return false;
        const auto n = ++b.loose("event.moves");
        if (n <= 12) keep(b, "event.move" + std::to_string(n), *delta);
        return ask(hit);
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
        keep(b, "event.look.start", start);
        keep(b, "event.look.end", end);
        keep(b, "event.look.extent", extent);
        return ask(hit);
    }
    bool point_check(const Vec3&, const Vec3&, SweepHit*, bool, const CollisionActorFilter*) const override { return false; }
    const CollisionStats& stats() const override { return none; }
};
// Runs `call` in that world. `falls_at` is the number of the wall whose script lets her fall.
pcbench::Maker among_walls(std::function<void(Bench&, TdPhysics&)> call) {
    return [call](Bench& b) {
        static std::unique_ptr<NumberedWorld> world;
        world = std::make_unique<NumberedWorld>(b);
        set_collision_world(world.get());
        auto* pawn = b.object("self");
        b.world.set_bool(pawn, "bCollideActors", false);
        b.answer = [&b, pawn](Object*, const char* name, const Bench::Write& write, const Bench::Read&) {
            if (std::strcmp(name, "HitWall")) return;
            auto* fn = b.world.linker().find_function(pawn->cls, names().make(name));
            std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
            write(fn, parms.data());
            Vec3 normal;
            std::memcpy(&normal, parms.data() + fn->find_prop(names().make("HitNormal"))->offset, sizeof normal);
            keep(b, "event.wall", normal);
            if (b.loose("event.HitWall") == b.loose("falls_at")) b.world.set_byte(pawn, "Physics", PHYS_Falling);
        };
        for (const auto* it : {"wall", "guard"}) b.world.set_bool(b.object(it), "bWorldGeometry", true);  // a move tells him of a bump: another case
        return [&b, call, pawn] {
            Mover m;
            m.shape.radius = 30;
            m.shape.half_height = 90;
            TdPhysics td{b.world, pawn, m.shape, m.info};
            for (const auto* key : {"asks", "moves", "HitWall"}) b.loose(std::string("event.") + key) = 0;
            call(b, td);
        };
    };
}
const pcbench::Register step_up("step_up", among_walls([](Bench& b, TdPhysics& td) {
    SweepHit h{};
    h.hit = true;
    h.time = b.number("hit+32");
    h.normal = vector(b, "hit", 20);
    h.actor = b.object("wall");
    td.step_up(vector(b, "want"), vector(b, "delta"), h);
    b.number("hit+32") = h.time;
    keep(b, "hit", h.normal, 20);
}));
}  // namespace
