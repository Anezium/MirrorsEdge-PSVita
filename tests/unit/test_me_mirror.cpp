#include "test.h"

#include <filesystem>

#include "../../tools/me_mirror_cook.h"
#include "vita/scene_batch.h"

namespace {
using namespace amr;
using namespace amr::vita;

// A cube of one colour per side, so that a wrong side shows.
MeCubeImage sides() {
    MeCubeImage c;
    const float colours[6][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {.25f, .25f, .25f}, {1, 1, 1}};
    for (int f = 0; f < 6; ++f) {
        c.faces[f].side = 8;
        c.faces[f].pixels.assign(64, {colours[f][0], colours[f][1], colours[f][2]});
    }
    return c;
}

MirrorFile whole() {
    MirrorFile f;
    f.sources.resize(2);
    f.skies = {{8, 2, 0, 40}};
    f.looks.resize(1);
    f.levels["Town"] = {3, 10, {{1, 0}}};
    f.sky_bytes = 40;
    return f;
}
// As the vertex program: the eye in the frame of the surface, mirrored.
std::array<float, 3> seen(const MirrorFrame& f, const float to[3]) {
    float q[4], v[3], c[3];
    for (int k = 0; k < 4; ++k) q[k] = f.turn[k] / 127.f;
    for (int k = 0; k < 3; ++k) c[k] = q[(k + 1) % 3] * to[(k + 2) % 3] - q[(k + 2) % 3] * to[(k + 1) % 3] - q[3] * to[k];
    for (int k = 0; k < 3; ++k) v[k] = to[k] + 2 * (q[(k + 1) % 3] * c[(k + 2) % 3] - q[(k + 2) % 3] * c[(k + 1) % 3]);
    return {-v[0], q[3] < 0 ? v[1] : -v[1], v[2]};
}
std::string mirror_path(const char* name) { return (std::filesystem::temp_directory_path() / name).string(); }
}  // namespace

TEST(me_mirror_each_direction_in_front_has_one_place) {
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        float d[3], back[2];
        mirror_direction((x + .5f) / 16, (y + .5f) / 16, d);
        CHECK(d[2] >= 0);
        CHECK_NEAR(d[0] * d[0] + d[1] * d[1] + d[2] * d[2], 1, 1e-5f);
        mirror_place(d, back);
        CHECK_NEAR(back[0], (x + .5f) / 16, 1e-5f);
        CHECK_NEAR(back[1], (y + .5f) / 16, 1e-5f);
    }
    const float straight[3] = {0, 0, 1}, along[3] = {1, 0, 0};
    float at[2];
    mirror_place(straight, at);
    CHECK_NEAR(at[0], .5f, 1e-6f);
    mirror_place(along, at);
    CHECK_NEAR(at[0], 1, 1e-6f);  // the rim of the half is the rim of the picture
    CHECK_NEAR(at[1], 1, 1e-6f);
}

// What the pixel program makes of the picture for one direction.
float shown(const me::mirror::Seen& s, const float d[3], float colour, int k) {
    TextureMip mip;
    mip.width = mip.height = int(s.sky.side);
    mip.data.assign(s.bytes.begin(), s.bytes.begin() + s.sky.side * s.sky.side / 2);
    std::vector<uint8_t> rgba;
    std::string why;
    if (!decode_texture_mip(mip, TextureFormat::DXT1, &rgba, &why)) return -1;
    float uv[2];
    mirror_place(d, uv);
    const auto at = [&](float x) { return size_t(std::min(x * s.sky.side, s.sky.side - 1.f)); };
    const float root = rgba[(at(uv[1]) * s.sky.side + at(uv[0])) * 4 + k] / 255.f;
    return colour + (s.look.at[k] + s.look.by[k] * colour) * (root * root - s.look.mean[k]);
}

TEST(me_mirror_picture_shows_what_the_material_makes_of_the_light) {
    // As the golden tower: the square of the light, partly grey, in a tint, times a mask; and a Fresnel term of power 2.
    const float tint[3] = {1, .875f, .54f}, mean[3] = {.3f, .3f, .4f};
    const auto material = [&](const float c[3], float bend, float mask, int k) {
        const float two[3] = {2 * c[0] * c[0], 2 * c[1] * c[1], 2 * c[2] * c[2]};
        const float grey = .3f * two[0] + .59f * two[1] + .11f * two[2];
        return .05f + mask * tint[k] * (two[k] + (grey - two[k]) * .6f) * (.2f + bend);
    };
    const float masks[4] = {.1f, .3f, .6f, 1};
    std::vector<float> baked;
    for (float m : masks) for (int k = 0; k < 3; ++k) baked.push_back(material(mean, .5f, m, k));
    const auto s = me::mirror::see(me::mirror::half_of(sides(), 256), [&](const std::array<float, 4>& light, std::vector<float>& to) {
        to.clear();
        for (float m : masks) for (int k = 0; k < 3; ++k) to.push_back(material(light.data(), (1 - light[3]) * (1 - light[3]), m, k));
    }, baked);
    CHECK_EQ(int(s.sky.levels), 7);
    CHECK_EQ(int(s.bytes.size()), (4096 * 16 + 4096 * 4 + 4096 + 1024 + 256 + 64 + 16) / 2);
    CHECK_EQ(int(s.sky.bytes), int(s.bytes.size()));
    CHECK_NEAR(s.left, 0, 1e-2f);  // here every place is the same line of its colour
    const MeCubeImage cube = sides();
    for (const auto& way : {std::array<float, 3>{0, 0, 1}, {.95f, .05f, .3f}, {-.95f, .05f, .3f}, {.05f, .95f, .3f}, {.05f, -.95f, .3f}}) {
        const float size = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]), d[3] = {way[0] / size, way[1] / size, way[2] / size};
        const auto c = cube.sample({d[0], d[1], d[2]});
        for (int i = 0; i < 4; ++i) for (int k = 0; k < 3; ++k)
            CHECK_NEAR(shown(s, d, baked[size_t(i) * 3 + k], k), material(c.data(), (1 - d[2]) * (1 - d[2]), masks[i], k), .03f);
    }
}

TEST(me_mirror_frame_follows_the_picture_of_the_surface) {
    // A wall that looks along -X. U runs along +Y, V down; then the same with U turned round.
    for (const float turn : {1.f, -1.f}) {
        const double normal[3] = {-1, 0, 0}, tangent[3] = {0, turn, 0};
        const auto v = me::mirror::turn(normal, tangent, turn);
        {
            // Normal x tangent = (0, 0, -turn); V grows downwards, so the second axis of the picture is that or its opposite.
            CHECK(turn > 0 ? v.turn[3] > 0 : v.turn[3] < 0);
            const float straight[3] = {-1, 0, 0}, along[3] = {0, turn, 0}, down[3] = {0, 0, -1};
            for (int k = 0; k < 3; ++k) {
                CHECK_NEAR(seen(v, straight)[k], k == 2, .02f);
                CHECK_NEAR(seen(v, along)[k], k == 0 ? -1 : 0, .02f);  // the shader gives the mirrored eye
                CHECK_NEAR(seen(v, down)[k], k == 1 ? -1 : 0, .02f);
            }
        }
    }
}

TEST(me_mirror_frame_of_any_surface_is_a_turn) {
    // Normals and pictures in many directions: the axes must come back within what a byte can hold.
    for (int n = 0; n < 200; ++n) {
        const float z = 1 - 2 * (n + .5f) / 200, a = n * 2.4f, ring = std::sqrt(1 - z * z), c[3] = {ring * std::cos(a), ring * std::sin(a), z};
        const float other[3] = {std::sin(n * 1.7f), std::cos(n * 1.1f), .3f}, along = other[0] * c[0] + other[1] * c[1] + other[2] * c[2];
        float t[3], b[3];
        for (int k = 0; k < 3; ++k) t[k] = other[k] - along * c[k];
        const float size = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
        if (size < .2f) continue;
        for (float& x : t) x /= size;
        const float side = n % 2 ? 1.f : -1.f;
        for (int k = 0; k < 3; ++k) b[k] = side * (c[(k + 1) % 3] * t[(k + 2) % 3] - c[(k + 2) % 3] * t[(k + 1) % 3]);
        const double normal[3] = {c[0] * 3, c[1] * 3, c[2] * 3}, tangent[3] = {t[0] + .2 * c[0], t[1] + .2 * c[1], t[2] + .2 * c[2]};
        const auto f = me::mirror::turn(normal, tangent, side);
        for (int k = 0; k < 3; ++k) {
            CHECK_NEAR(seen(f, c)[k], k == 2, .03f);
            CHECK_NEAR(seen(f, t)[k], k == 0 ? -1 : 0, .03f);
            CHECK_NEAR(seen(f, b)[k], k == 1 ? -1 : 0, .03f);
        }
    }
}

TEST(me_mirror_frame_stands_before_the_place_in_the_light_map) {
    for (int n = 0; n < 1000; ++n) {
        const float at[2] = {n / 999.f, std::fabs(std::sin(n * 1.3f))};
        SceneVertex v;
        v.x = 5, v.u = 7;
        std::memcpy(reinterpret_cast<uint8_t*>(&v) + 16, at, 8);
        const int8_t turn[4] = {1, -2, int8_t(n % 127), -127};
        small_light_place(v, turn);
        uint16_t small[2];
        std::memcpy(small, reinterpret_cast<uint8_t*>(&v) + 20, 4);
        CHECK(!std::memcmp(reinterpret_cast<uint8_t*>(&v) + 16, turn, 4) && v.x == 5 && v.u == 7);
        // A hundredth of a texel on the widest page.
        for (int k = 0; k < 2; ++k) CHECK_NEAR(small[k] / 65535.f * 1024, at[k] * 1024, .01f);
    }
}

TEST(me_mirror_file_comes_back_and_a_bad_one_is_refused) {
    const auto path = mirror_path("me_mirror_test.mirror");
    std::vector<uint8_t> pictures(40, 7);
    CHECK(whole().write(path, pictures));
    MirrorFile f;
    CHECK(f.open(path));
    if (!(f.open(path))) return;
    CHECK_EQ(int(f.levels.at("Town").vertices), 10);
    CHECK_EQ(int(f.levels.at("Town").rows.at(0).material), 1);
    std::vector<uint8_t> p(40);
    CHECK(f.load(p.data()));
    CHECK(p == pictures);
    CHECK(!f.load(p.data()));  // once
    const auto refused = [&](auto change) {
        auto bad = whole();
        change(bad);
        return !bad.write(path, std::vector<uint8_t>(bad.sky_bytes));
    };
    CHECK(refused([](MirrorFile& b) { b.levels["Town"].rows[0].look = 1; }));
    CHECK(refused([](MirrorFile& b) { b.levels["Town"].rows[0].material = 3; }));
    CHECK(refused([](MirrorFile& b) { b.skies[0].bytes = 32; }));
    CHECK(refused([](MirrorFile& b) { b.looks[0].sky = 1; }));
    // A file that ends too early.
    CHECK(whole().write(path, pictures));
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 1);
    CHECK(f.open(path));
    if (!(f.open(path))) return;
    CHECK(!f.load(p.data()));
    f = {};
    std::filesystem::remove(path);
}
