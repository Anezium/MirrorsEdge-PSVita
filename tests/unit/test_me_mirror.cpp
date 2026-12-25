#include "test.h"

#include <filesystem>

#include "../../tools/me_mirror_cook.h"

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
    f.levels["Town"] = {3, 10, 4, 5, 0, {{1, 0}}};
    f.sky_bytes = 40;
    f.frames = 5;
    return f;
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
        SceneData s;
        for (const auto& [y, z] : {std::pair{0.f, 0.f}, {100.f, 0.f}, {100.f, 100.f}, {0.f, 100.f}}) {
            SceneVertex v;
            v.y = y, v.z = z;
            v.u = float_to_half(turn * y / 100), v.v = float_to_half(-z / 100);
            v.nx = 0, v.ny = v.nz = 128;
            s.vertices.push_back(v);
        }
        for (uint16_t i : {0, 1, 2, 0, 2, 3}) s.indices.push_back(i);
        SceneDraw d;
        d.index_count = 6, d.vertex_count = 4;
        const auto f = me::mirror::frames(s, d);
        CHECK(f.size() == 4);
        if (!(f.size() == 4)) return;
        for (const auto& v : f) {
            CHECK_EQ(int(v.normal[0]), -127);
            CHECK_NEAR(v.tangent[1], 127 * turn, 1);
            // normal x tangent = (0, 0, -turn); V grows downwards, so the third axis is that or its opposite.
            CHECK_EQ(int(v.tangent[3]), turn > 0 ? 127 : -127);
        }
    }
}

TEST(me_mirror_file_comes_back_and_a_bad_one_is_refused) {
    const auto path = mirror_path("me_mirror_test.mirror");
    std::vector<uint8_t> pictures(40, 7);
    std::vector<MirrorFrame> frames(5);
    frames[4].tangent[3] = -127;
    CHECK(whole().write(path, pictures, frames));
    MirrorFile f;
    CHECK(f.open(path));
    if (!(f.open(path))) return;
    CHECK_EQ(int(f.levels.at("Town").begin), 4);
    CHECK_EQ(int(f.levels.at("Town").rows.at(0).material), 1);
    std::vector<uint8_t> p(40);
    std::vector<MirrorFrame> back(5);
    CHECK(f.load(p.data(), back.data()));
    CHECK(p == pictures);
    CHECK_EQ(int(back[4].tangent[3]), -127);
    CHECK(!f.load(p.data(), back.data()));  // once
    const auto refused = [&](auto change) {
        auto bad = whole();
        change(bad);
        return !bad.write(path, std::vector<uint8_t>(bad.sky_bytes), std::vector<MirrorFrame>(bad.frames));
    };
    CHECK(refused([](MirrorFile& b) { b.levels["Town"].count = 7; }));       // past the vertices of the level
    CHECK(refused([](MirrorFile& b) { b.levels["Town"].first = 1; }));       // past the frames
    CHECK(refused([](MirrorFile& b) { b.levels["Town"].rows[0].look = 1; }));
    CHECK(refused([](MirrorFile& b) { b.levels["Town"].rows[0].material = 3; }));
    CHECK(refused([](MirrorFile& b) { b.skies[0].bytes = 32; }));
    CHECK(refused([](MirrorFile& b) { b.looks[0].sky = 1; }));
    // A file that ends too early.
    CHECK(whole().write(path, pictures, frames));
    std::filesystem::resize_file(path, std::filesystem::file_size(path) - 1);
    CHECK(f.open(path));
    if (!(f.open(path))) return;
    CHECK(!f.load(p.data(), back.data()));
    f = {};
    std::filesystem::remove(path);
}
