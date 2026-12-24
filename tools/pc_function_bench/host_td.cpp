// The Td* natives of the pawns, the controllers, the volumes and the path nodes that need something set up first.
#include "core/me_parkour.h"
#include "core/linker.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "host.h"

#include <cstring>

using namespace amr;
using pcbench::Bench;

namespace {
Function* script(Bench& b, Object* self, const char* name) {
    auto* fn = b.world.linker().find_function(self->cls, names().make(name));
    if (!fn) throw std::runtime_error(std::string("no script function ") + name);
    return fn;
}

const pcbench::Register closest("spline_closest", [](Bench& b) {
    auto* self = b.object("self");
    auto* fn = script(b, self, "FindClosestPointOnDSpline");
    return [&b, self, fn] {
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        std::vector<const Property*> p;
        for (const Property* q : fn->own_props) if (q->prop_flags & CPF_Parm) p.push_back(q);
        if (p.size() != 4) throw std::runtime_error("another FindClosestPointOnDSpline");
        for (int k = 0; k < 3; ++k) std::memcpy(parms.data() + p[0]->offset + 4 * k, &b.loose("at+" + std::to_string(4 * k)), 4);
        std::memcpy(parms.data() + p[3]->offset, &b.loose("hint"), 4);
        b.vm.call(self, fn, parms.data(), true);
        for (int k = 0; k < 3; ++k) std::memcpy(&b.loose("point+" + std::to_string(4 * k)), parms.data() + p[1]->offset + 4 * k, 4);
        std::memcpy(&b.loose("param"), parms.data() + p[2]->offset, 4);
    };
});

// Gives the answer of the case and keeps the box that was asked.
struct BoxWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit BoxWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) const {
        b.number(key + "+0") = v.x;
        b.number(key + "+4") = v.y;
        b.number(key + "+8") = v.z;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        throw std::runtime_error("a sweep in the place of a box");
    }
    bool line_trace(const Vec3&, const Vec3&, const Vec3&, SweepHit*, const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
        throw std::runtime_error("a line in the place of a box");
    }
    bool point_check(const Vec3& at, const Vec3& extent, SweepHit*, bool, const CollisionActorFilter*) const override {
        keep("trace.start", at);
        keep("trace.extent", extent);
        return b.loose("hit");
    }
    const CollisionStats& stats() const override { return none; }
};
const pcbench::Register drop("can_drop_weapon", [](Bench& b) {
    auto* self = b.object("self");
    auto* fn = script(b, self, "CanDropWeapon");
    auto world = std::make_shared<BoxWorld>(b);
    set_collision_world(world.get());
    return [&b, self, fn, world] {
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        b.vm.call(self, fn, parms.data(), true);
        b.loose("ret") = bool_get(fn->return_prop, parms.data() + fn->return_prop->offset);
    };
});
}  // namespace
