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
    f.skies = {{8, 2, 0, 80}};
    f.looks.resize(1);
    f.levels["Town"] = {3, 10, 4, 5, 0, {{1, 0}}};
    f.sky_bytes = 80;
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

TEST(me_mirror_picture_holds_the_half_in_front) {
    MirrorSky sky;
    const auto bytes = me::mirror::picture(sides(), 64, sky);
    CHECK_EQ(int(sky.levels), 5);
    CHECK_EQ(int(bytes.size()), 64 * 64 + 32 * 32 + 16 * 16 + 8 * 8 + 4 * 4);
    CHECK_EQ(int(sky.bytes), int(bytes.size()));
    TextureMip mip;
    mip.width = mip.height = 64;
    mip.data.assign(bytes.begin(), bytes.begin() + 64 * 64);
    std::vector<uint8_t> rgba;
    std::string why;
    CHECK(decode_texture_mip(mip, TextureFormat::DXT5, &rgba, &why));
    if (!(decode_texture_mip(mip, TextureFormat::DXT5, &rgba, &why))) return;
    const auto at = [&](float x, float y, float z) {
        const float d[3] = {x, y, z};
        float uv[2];
        mirror_place(d, uv);
        return &rgba[(size_t(std::min(uv[1] * 64, 63.f)) * 64 + size_t(std::min(uv[0] * 64, 63.f))) * 4];
    };
    // The root of the light, and the Fresnel term beside it.
    CHECK_NEAR(at(0, 0, 1)[0], 128, 8);
    CHECK_NEAR(at(0, 0, 1)[3], 0, 1);
    CHECK(at(1, 0, .02f)[0] > 245 && at(1, 0, .02f)[1] < 10 && at(1, 0, .02f)[3] > 200);  // +X
    CHECK(at(-1, 0, .02f)[1] > 245 && at(-1, 0, .02f)[0] < 10);
    CHECK(at(0, 1, .02f)[2] > 245 && at(0, 1, .02f)[0] < 10);
    CHECK(at(0, -1, .02f)[0] > 245 && at(0, -1, .02f)[1] > 245 && at(0, -1, .02f)[2] < 10);
}

TEST(me_mirror_short_form_gives_back_a_surface_that_is_a_line) {
    std::vector<float> colour, amount, front, edge;
    for (int i = 0; i < 32; ++i) for (int k = 0; k < 3; ++k) {
        colour.push_back(i / 32.f * (k + 1));
        amount.push_back(.1f + .5f * colour.back());
        front.push_back(amount.back() * .02f);
        edge.push_back(amount.back() * 1.98f);
    }
    const float mean[3] = {.3f, .3f, .4f};
    const auto s = me::mirror::shorten(colour, amount, front, edge, mean);
    CHECK_NEAR(s.look.at[1], .1f, 1e-4f);
    CHECK_NEAR(s.look.by[1], .5f, 1e-4f);
    CHECK_NEAR(s.left, 0, 1e-3f);
    CHECK_NEAR(s.look.front, .02f, 1e-4f);
    CHECK_NEAR(s.look.angle, 1.96f, 1e-4f);
    CHECK_NEAR(s.look.mean[2], .4f, 1e-6f);
    // Half way between the two the picture was baked: there nothing changes for the mean light.
    CHECK_NEAR(s.look.front + s.look.angle * .5f, 1, 1e-4f);
    // Without an angle the whole amount counts from everywhere.
    const auto plain = me::mirror::shorten(colour, amount, {}, {}, mean);
    CHECK_NEAR(plain.look.front, 1, 0);
    CHECK_NEAR(plain.look.angle, 0, 0);
}

TEST(me_mirror_frame_follows_the_picture_of_the_surface) {
    // A wall that looks along -X. U runs along +Y, V down; then the same with U turned round.
    for (const float turn : {1.f, -1.f}) {
        SceneData s;
        for (const auto [y, z] : {std::pair{0.f, 0.f}, {100.f, 0.f}, {100.f, 100.f}, {0.f, 100.f}}) {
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
    std::vector<uint8_t> pictures(80, 7);
    std::vector<MirrorFrame> frames(5);
    frames[4].tangent[3] = -127;
    CHECK(whole().write(path, pictures, frames));
    MirrorFile f;
    CHECK(f.open(path));
    if (!(f.open(path))) return;
    CHECK_EQ(int(f.levels.at("Town").begin), 4);
    CHECK_EQ(int(f.levels.at("Town").rows.at(0).material), 1);
    std::vector<uint8_t> p(80);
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
    CHECK(refused([](MirrorFile& b) { b.skies[0].bytes = 64; }));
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
