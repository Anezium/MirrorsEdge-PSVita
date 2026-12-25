#include "test.h"

#include <cstdio>
#include <random>

#include "vita/lamp_light.h"

namespace {
using namespace amr;
using namespace amr::vita;
using Kind = me::PlacedLight::Kind;

struct Dice {
    std::mt19937 rng{7};
    float operator()(float lo, float hi) { return lo + (hi - lo) * float(rng() >> 8) / float(1 << 24); }
    Vec3 way() {
        for (;;) {
            const Vec3 v{(*this)(-1, 1), (*this)(-1, 1), (*this)(-1, 1)};
            const float n = std::sqrt(me::dot3(v, v));
            if (n > .1f && n < 1) return {v.x / n, v.y / n, v.z / n};
        }
    }
    me::PlacedLight lamp(bool spot) {
        me::PlacedLight l;
        l.kind = spot ? Kind::Spot : Kind::Point;
        l.origin = {(*this)(-500, 500), (*this)(-500, 500), (*this)(-500, 500)};
        l.direction = way();
        l.radius = (*this)(100, 3000);
        const float falls[] = {1, 2, 4, 8};
        l.falloff = falls[rng() % 4];
        const float outer = (*this)(5, 80);
        l.outer = std::cos(outer * 3.14159265f / 180);
        l.inner = std::cos((*this)(0, outer) * 3.14159265f / 180);
        for (auto& c : l.color) c = (*this)(0, 10);
        l.channels = 1;
        return l;
    }
};
}

// The program against the light of the cook, which has the formula of the PC.
TEST(me_lamp_program_gives_the_light_of_the_pc) {
    Dice dice;
    float worst = 0;
    int lit = 0;
    for (int i = 0; i < 40000; ++i) {
        const auto l = dice.lamp(i & 1);
        const auto n = dice.way(), other = dice.way();
        const Vec3 at{l.origin.x + dice(-1, 1) * l.radius, l.origin.y + dice(-1, 1) * l.radius, l.origin.z + dice(-1, 1) * l.radius};
        // Two steps on the surface whose product points along the normal, of any size and angle.
        const float a[3] = {n.y * other.z - n.z * other.y, n.z * other.x - n.x * other.z, n.x * other.y - n.y * other.x};
        const float b[3] = {n.y * a[2] - n.z * a[1], n.z * a[0] - n.x * a[2], n.x * a[1] - n.y * a[0]};
        const float p = dice(.1f, 9), q = dice(.1f, 9), lean = dice(-3, 3);
        float across[3], down[3], got[3];
        const bool turned = i & 2;
        for (int k = 0; k < 3; ++k) { across[k] = a[k] * p; down[k] = (b[k] * q + a[k] * lean) * (turned ? -1 : 1); }
        const float point[3] = {at.x, at.y, at.z};
        LampTerms(l, turned).shade(point, across, down, got);
        Vec3 from;
        const auto light = me::arriving(l, at, from);
        const float facing = std::max(0.f, me::dot3(n, from));
        lit += light[0] * facing > 0;
        for (size_t k = 0; k < 3; ++k) worst = std::max(worst, std::abs(got[k] - light[k] * facing));
    }
    std::printf("    %d of 40000 points lit, worst difference %.6f of 10\n", lit, worst);
    CHECK(lit > 5000);
    CHECK(worst < .004f);
}

// A draw that gets no lamp loses nothing that shows, and a stronger lamp is never left out for a weak one.
TEST(me_lamp_of_a_draw_is_the_strongest_that_reaches_it) {
    Dice dice;
    int none = 0, some = 0, wrong = 0;
    for (int i = 0; i < 4000; ++i) {
        std::vector<me::PlacedLight> lamps;
        for (int k = 0; k < 3; ++k) lamps.push_back(dice.lamp(k & 1));
        SceneBounds box;
        for (int k = 0; k < 3; ++k) { box.lo[k] = dice(-2500, 2500); box.hi[k] = box.lo[k] + dice(1, 600); }
        const int got = lamp_of(lamps, box, 1);
        (got < 0 ? none : some)++;
        const float most = got < 0 ? kLampLeast : lamp_most(lamps[size_t(got)], box);
        for (int s = 0; s < 60; ++s) {
            const Vec3 at{dice(box.lo[0], box.hi[0]), dice(box.lo[1], box.hi[1]), dice(box.lo[2], box.hi[2])};
            for (const auto& l : lamps) {
                Vec3 from;
                const auto light = me::arriving(l, at, from);
                wrong += std::max({light[0], light[1], light[2]}) > most * 1.0001f;
            }
        }
        CHECK_EQ(lamp_of(lamps, box, 2), -1);  // no lighting channel in common
    }
    std::printf("    %d draws with a lamp, %d without, %d points wrong\n", some, none, wrong);
    CHECK(none > 100 && some > 100);
    CHECK_EQ(wrong, 0);
}
