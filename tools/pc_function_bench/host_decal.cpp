// The marks of bullets.
#include "core/me_decal_marks.h"
#include "core/world.h"

#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
DecalFrame frame(Bench& b) {
    auto& w = b.world;
    auto* self = b.object("self");
    auto* owner = w.get_object(self, "Owner");
    const Vec3 scale = owner ? w.get_vec(owner, "DrawScale3D") : Vec3{1, 1, 1};
    const bool mirrored = w.get_bool(self, "bStaticDecal") && owner && !(0.f <= scale.z * scale.y * scale.x);
    w.set_bool(self, "bFlipBackfaceDirection", mirrored);
    return me_decal_frame(w.get_vec(self, "Location"), w.get_rot(self, "Orientation"), w.get_float(self, "DecalRotation"), w.get_float(self, "Width"),
                          w.get_float(self, "Height"), w.get_float(self, "NearPlane"), w.get_float(self, "FarPlane"), mirrored);
}
const pcbench::Register place("decal_frame", [](Bench& b) {
    return [&b] {
        const auto f = frame(b);
        auto* self = b.object("self");
        b.world.set_vec(self, "HitLocation", f.location);
        b.world.set_vec(self, "HitNormal", f.normal);
        b.world.set_vec(self, "HitTangent", f.tangent);
        b.world.set_vec(self, "HitBinormal", f.binormal);
    };
});
const pcbench::Register meets("decal_meets", [](Bench& b) {
    return [&b] {
        Vec3 corner[3];
        for (int n = 0; n < 3; ++n) {
            const auto at = [&](int k) { return b.number("corners+" + std::to_string(12 * n + 4 * k)); };
            corner[n] = {at(0), at(1), at(2)};
        }
        b.loose("ret") = me_decal_meets(frame(b), corner);
    };
});
}  // namespace
