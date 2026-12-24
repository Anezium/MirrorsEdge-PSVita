#include "core/hull_check.h"
#include "hull_reference.h"
#include "test.h"

#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace amr;

namespace {
struct Box {
    std::vector<Vec3> points, faces{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, edges{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    Box(Vec3 lo, Vec3 hi) {
        for (int k = 0; k < 8; ++k) points.push_back({k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z});
    }
    HullContact check(Vec3 from, Vec3 move, Vec3 half, float limit = 1.f) const {
        const Vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        return box_hull_check({points.data(), uint32_t(points.size()), faces.data(), 3, edges.data(), 3}, axes, from,
                              {from.x + move.x, from.y + move.y, from.z + move.z}, half, limit);
    }
};
constexpr Vec3 kHalf{30, 30, 90};
}  // namespace

// 00DD1C8D..00DD1D85. The wall is the side y = 0 of a box, she stands on its + side and runs along it.
TEST(hull_check_a_close_start_counts_only_for_a_creeping_move) {
    const Box wall({-500, -200, -200}, {500, 0, 200});
    const auto at = [&](float gap, float dy, float dx = -22) { return wall.check({0, 30 + gap, 0}, {dx, dy, 0}, kHalf); };
    const auto hit = at(.004f, -.008f);
    CHECK(hit.kind == HullContact::Close);
    CHECK(hit.time == 0.f);
    CHECK(hit.normal.y > .99f && std::fabs(hit.normal.x - .05f) < .001f);  // against the move
    CHECK(at(.004f, -.02f).kind == HullContact::Entry);                    // towards the wall, no creeping
    CHECK(at(.004f, 0.f).kind == HullContact::Miss);                       // along the wall
    CHECK(at(.004f, .005f).kind == HullContact::Miss);                     // away from it
    CHECK(at(.02f, -.008f).kind == HullContact::Miss);                     // too far to count, too slow to arrive
}

TEST(hull_check_a_start_inside_stops_or_leaves_by_the_nearer_side) {
    const Box wall({-500, -200, -200}, {500, 0, 200});
    const auto along = wall.check({0, 29.9f, 0}, {-22, 0, 0}, kHalf);
    CHECK(along.kind == HullContact::Inside);
    CHECK(along.time == 0.f);
    CHECK(along.normal.x == 1.f);
    CHECK(wall.check({0, 29.9f, 0}, {0, 5, 0}, kHalf).kind == HullContact::Miss);     // straight out
    CHECK(wall.check({0, 29.9f, 0}, {4, 5, 0}, kHalf).kind == HullContact::Inside);   // more than 26 degrees off
    CHECK(wall.check({0, -150, 0}, {0, 5, 0}, kHalf).kind == HullContact::Inside);    // the far side is nearer
}

// Turned and leaning hulls against the test model, which was written apart from this function.
TEST(hull_check_agrees_with_the_model_on_turned_hulls) {
    namespace hr = hull_reference;
    std::mt19937 dice(7);
    const auto roll = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(dice); };
    int count[4]{}, wrong = 0;
    for (int n = 0; n < 60000; ++n) {
        // A box with a leaning top, turned about z by the axes of the mover.
        const float yaw = n % 3 ? roll(0, 6.28f) : 0.f, c = std::cos(yaw), s = std::sin(yaw);
        const Vec3 axes[3] = {{c, s, 0}, {-s, c, 0}, {0, 0, 1}};
        const Vec3 size{roll(5, 150), roll(5, 150), roll(5, 150)};
        const float lean = n % 2 ? roll(-.5f, .5f) : 0.f;
        std::vector<Vec3> points, faces, edges;
        hr::Hull model;
        const auto world = [&](Vec3 p) {
            return hr::V{p.x * axes[0].x + p.y * axes[0].y, p.x * axes[1].x + p.y * axes[1].y, p.z};
        };
        for (int k = 0; k < 8; ++k) {
            const float x = k & 1 ? size.x : -size.x;
            points.push_back({x, k & 2 ? size.y : -size.y, k & 4 ? size.z + lean * x : -size.z});
        }
        const float up = 1.f / std::sqrt(1 + lean * lean);
        faces = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {-lean * up, 0, up}};
        edges = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {up, 0, lean * up}};
        for (const auto& p : points) model.points.push_back(world(p));
        for (const auto& p : faces) model.faces.push_back(world(p));
        for (const auto& p : edges) model.edges.push_back(world(p));
        // Near a side half of the time, with a slow part towards it.
        Vec3 from{roll(-250, 250), roll(-250, 250), roll(-250, 250)}, move{roll(-25, 25), roll(-25, 25), roll(-25, 25)};
        if (n % 2 == 0 && n % 3 == 0) {
            from.x = size.x + kHalf.x + roll(-.02f, .02f);
            from.y *= .3f;
            from.z *= .3f;
            move.x = roll(-.02f, .02f);
        }
        const auto ours = box_hull_check({points.data(), 8, faces.data(), 4, edges.data(), 4}, axes, from,
                                         {from.x + move.x, from.y + move.y, from.z + move.z}, kHalf);
        const auto a = world(from), b = world({from.x + move.x, from.y + move.y, from.z + move.z});
        const auto pc = hr::line_check(model, a, b, {kHalf.x, kHalf.y, kHalf.z});
        const float size_of = std::sqrt(ours.normal.x * ours.normal.x + ours.normal.y * ours.normal.y + ours.normal.z * ours.normal.z);
        const auto normal = world(ours.normal);
        ++count[ours.kind];
        const bool agree = int(ours.kind) == int(pc.kind) &&
                           (pc.kind == hr::Hit::Miss || (std::fabs(ours.time - pc.time) < 1e-4f &&
                                                         hr::dot(normal, pc.normal) > .999f * size_of));
        wrong += !agree;
    }
    std::printf("  %d pass, %d enter, %d close, %d inside, %d differ\n", count[0], count[1], count[2], count[3], wrong);
    CHECK(count[0] > 5000 && count[1] > 1000 && count[2] > 100 && count[3] > 1000);
    CHECK_EQ(wrong, 0);
}
