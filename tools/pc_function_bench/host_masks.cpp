// Masks of bones, and the rotations of a clip.
#include "core/anim.h"
#include "core/pose_plan.h"

#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
std::string at(const char* block, int n) { return std::string(block) + "+" + std::to_string(n); }

const pcbench::Register mask_branches("mask_branches", [](Bench& b) {
    return [&b] {
        constexpr int kBones = 14, kFirst = 3;
        SkelMesh mesh;
        mesh.bones.resize(kBones);
        for (int n = 0; n < kBones; ++n) mesh.bones[size_t(n)].parent = n ? int(b.loose(at("bones", 72 * n + 56))) : 0;
        std::vector<int> first;
        for (int k = 0; k < kFirst; ++k)
            if (const int bone = int(b.loose(at("first", 4 * k))); bone >= 0) first.push_back(bone);
        BoneMask mask;
        const auto edge = mask.set_branches(first, b.world.get_bool(b.object("self"), "bOnlyJointsBelowParent"), mesh);
        for (int n = 0; n < kBones; ++n) b.number(at("weights", 4 * n)) = mask.weight[size_t(n)];
        uint32_t bits = 0;
        for (const uint8_t bone : edge) bits |= 1u << bone;
        b.loose("edge") = bits;
    };
});

template <class Decode>
void answer(Bench& b, Decode decode) {
    const Quat q = decode(b.loose("key+0"), b.loose("key+4"), b.loose("key+8"));
    const float out[] = {q.x, q.y, q.z, q.w};
    for (int k = 0; k < 4; ++k) b.number(at("out", 4 * k)) = out[k];
}
float real(uint32_t bits) { float f; std::memcpy(&f, &bits, 4); return f; }

const pcbench::Register key_fixed48("key_fixed48", [](Bench& b) {
    return [&b] { answer(b, [](uint32_t x, uint32_t y, uint32_t) { return decode_quat_fixed48no(uint16_t(x), uint16_t(x >> 16), uint16_t(y)); }); };
});
const pcbench::Register key_fixed32("key_fixed32", [](Bench& b) {
    return [&b] { answer(b, [](uint32_t x, uint32_t, uint32_t) { return decode_quat_fixed32no(x); }); };
});
const pcbench::Register key_float96("key_float96", [](Bench& b) {
    return [&b] { answer(b, [](uint32_t x, uint32_t y, uint32_t z) { return decode_quat_float96no(real(x), real(y), real(z)); }); };
});
const pcbench::Register key_interval("key_interval", [](Bench& b) {
    return [&b] {
        answer(b, [&b](uint32_t x, uint32_t, uint32_t) {
            const auto three = [&b](const char* name) { return Vec3{b.number(at(name, 0)), b.number(at(name, 4)), b.number(at(name, 8))}; };
            return decode_quat_interval_fixed32no(x, three("low"), three("range"));
        });
    };
});
const pcbench::Register key_float32("key_float32", [](Bench& b) {
    return [&b] { answer(b, [](uint32_t x, uint32_t, uint32_t) { return decode_quat_float32no(x); }); };
});
}  // namespace
