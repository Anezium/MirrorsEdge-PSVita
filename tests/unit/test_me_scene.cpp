#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <unistd.h>
#include <utility>

#include "../../tools/me_scene_writer.h"
#include "core/material.h"
#include "core/me_runtime.h"
#include "core/texture.h"
#include "test.h"
#include "vita/post_lut.h"
#include "vita/scene_batch.h"

using namespace amr::vita;

// Opt in with the external GOG root and/or the result of me_cook_scene.
TEST(me_sp00_wire_fence_uses_the_authored_opacity_input) {
    using namespace amr;
    if (const char* root = std::getenv("ME_DATA_ROOT")) {
        MeRuntime runtime;
        const bool booted = runtime.boot(root, "INT", [](const auto&) {}, MeRuntime::Use::OfflineCook);
        CHECK(booted);
        if (!booted) return;
        int fences = 0;
        for (size_t i = 0; i < runtime.linker.packages().size(); ++i) {
            for (auto* obj : runtime.linker.package_exports(i)) {
                if (!obj || obj->name != names().make("M_TestFence_01") || !is_material_object(obj)) continue;
                const auto m = resolve_material(runtime.linker, obj);
                CHECK(m.blend == MaterialBlend::Masked && m.two_sided);
                CHECK(m.texture_name == "T_WireFence_01_D");
                CHECK(m.opacity_texture && names().str(m.opacity_texture->name) == "T_WireFence_01_A");
                CHECK(m.opacity_channel == 1 && m.uv_channel == 0);
                CHECK(m.uv_scale[0] == 30 && m.uv_scale[1] == 30);
                ++fences;
            }
        }
        CHECK(fences == 2);
    }
    if (const char* dir = std::getenv("ME_SCENE_DIR")) {
        SceneData scene;
        std::string error;
        const auto root = std::string(dir) + "/";
        CHECK(load_scene_file(root + "SP00.vsc", &scene, &error));
        int wires = 0;
        for (const auto& m : scene.materials) {
            if (m.name == "P_Generic.Fences.M_FenceMetal_01")
                CHECK(!(m.flags & (kMaterialMasked | kMaterialTranslucent)));
            if (m.name == "P_Generic.Fences.M_RazorWire_01")
                CHECK((m.flags & kMaterialMasked) && (m.flags & kMaterialTwoSided));
            if (m.name == "G_PlazaTemplates.M_PlazaWallDetails_01")
                CHECK(m.texture_index >= 0);
            if (m.name != "P_Generic.Fences.M_TestFence_01") continue;
            ++wires;
            CHECK((m.flags & kMaterialMasked) && (m.flags & kMaterialTwoSided));
            CHECK(!(m.flags & kMaterialTranslucent));
            TextureData tex;
            CHECK(m.texture_index >= 0);
            if (m.texture_index < 0) continue;
            CHECK(read_vita_texture(root + scene.textures.at(m.texture_index), &tex, &error));
            CHECK(tex.mips.size() >= 4);
            for (const auto& mip : tex.mips) {
                if (mip.width < 16) break;
                std::vector<uint8_t> rgba;
                CHECK(decode_texture_mip(mip, tex.format, &rgba, &error));
                size_t visible = 0;
                for (size_t i = 3; i < rgba.size(); i += 4) visible += rgba[i] >= 128;
                const size_t pixels = size_t(mip.width) * mip.height;
                CHECK(visible > pixels / 10 && visible < pixels / 3);
                // The raw alpha plane would keep 3426; the authored sRGB G
                // channel has different coverage even at the largest mip.
                if (mip.width == 128) CHECK(visible == 3263);
            }
        }
        CHECK(wires == 3);
    }
}

TEST(me_post_applies_authored_channels_after_gamma_without_london_desaturation) {
    amr::MePost post;
    for (int i = 0; i <= post.segments; ++i) {
        post.slope[i][0] = 1;
        post.slope[i][1] = .5f;
        post.intercept[i][2] = .25f;
    }
    post.intercept[15][2] = 1;
    CHECK(post.evaluate(1, 2) == 1);
    CHECK(post.evaluate(.999f, 2) == .25f);
    PostLut lut;
    lut.build_me(post, 2.f);
    const float gray = xbox_linear_to_gamma_fast(.25f);
    const float sample[] = {gray, gray, gray};
    float out[3];
    lut.apply(sample, out);
    CHECK(std::abs(out[0] - .5f) < .005f);
    CHECK(std::abs(out[1] - .25f) < .005f);
    CHECK(out[2] == .25f);
    CHECK(lut.rebuild(2.f, PostVolume::London));
    CHECK(!lut.me_curves);
}

TEST(me_scene_roundtrip_multiple_actors_and_reject_invalid_tables) {
    SceneData source, loaded;
    source.flags = kScene16BitLocalIndices | kSceneBakedIrradiance;
    source.vertices.resize(6);
    source.indices = {0, 1, 2, 0, 1, 2};
    source.draws = {{0, 0, 3, 0, 3, -1}, {1, 3, 3, 3, 3, -1}};
    for (const char* actor : {"A", "B"}) {
        auto& b = source.bindings.emplace_back();
        b.level = "Level";
        b.actor = actor;
        b.component = b.actor + ".Mesh";
        for (int i = 0; i < 4; ++i) b.baked_actor[i * 5] = 1;
    }
    char path[] = "/tmp/me-scene-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    std::string error;
    amr::me::write_scene(path, source);
    const bool ok = load_scene_file(path, &loaded, &error);
    CHECK(ok);
    if (ok && loaded.bindings.size() == 2 && loaded.draws.size() == 2) {
        CHECK(loaded.bindings[1].component == "B.Mesh");
        CHECK(loaded.draws[1].binding_index == 1);
    } else CHECK(false);
    auto invalid = [&](size_t at, uint32_t word) {
        amr::me::write_scene(path, source);
        std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(at);
        f.write(reinterpret_cast<const char*>(&word), 4);
        f.close();
        return !load_scene_file(path, &loaded, &error);
    };
    constexpr size_t indices = 96 + 6 * 24, draws = indices + 12;
    CHECK(invalid(56, 4));
    CHECK(invalid(60, 96));
    CHECK(invalid(indices, 3));  // valid global vertex, invalid draw-local index
    CHECK(invalid(draws + 4, 2));
    CHECK(invalid(draws + 16, 0));
    CHECK(invalid(draws + 24, 0));
    CHECK(invalid(draws + 28, 3));
    std::remove(path);
}

TEST(me_vertex_irradiance_survives_upload_alongside_uv_lightmaps) {
    SceneData input, output;
    input.flags = kScene16BitLocalIndices | kSceneBakedIrradiance;
    input.materials = {{0, kMaterialVertexLight, "vertex"}, {0, 0, "atlas"}};
    input.vertices.resize(6);
    input.indices = {0, 1, 2, 0, 1, 2};
    input.draws = {{-1, 0, 3, 0, 3, 0}, {-1, 3, 3, 3, 3, 1}};
    // Half4 RGB + alpha, not a pair of half UVs.
    const uint16_t light[] = {0x3800, 0x3c00, 0x4000, 0x3c00};
    std::memcpy(reinterpret_cast<unsigned char*>(&input.vertices[0]) + 16, light, sizeof light);
    input.vertices[3].u2 = 0x3800;
    std::string error;
    CHECK(batch_irradiance_scene(input, &output, &error));
    CHECK(output.draws.size() == 2);
    if (output.vertices.size() != 6) return;
    CHECK(std::memcmp(reinterpret_cast<unsigned char*>(&output.vertices[0]) + 16, light, sizeof light) == 0);
    float u = 0, v = 0;
    irradiance_vertex_uv(output.vertices[3], &u, &v);
    CHECK(u == 0.5f && v == 0.0f);
}

TEST(me_qualification_keeps_material_identity_and_reuses_the_vertex_arena) {
    SceneData input, mapped, batched;
    input.flags = kScene16BitLocalIndices | kSceneBakedIrradiance | kSceneDistinctMaterials;
    input.materials = {{0, kMaterialRunnerVision, "A", {1, 0, 0}},
                       {0, kMaterialRunnerVision, "B", {1.5f, 0, 0}}};
    input.vertices.resize(6);
    input.indices = {0, 1, 2, 0, 1, 2};
    input.draws = {{-1, 0, 3, 0, 3, 0}, {-1, 3, 3, 3, 3, 1}};
    auto* arena = input.vertices.data();
    std::string error;
    CHECK(batch_irradiance_scene(std::move(input), &mapped, &error, true));
    CHECK(arena == mapped.vertices.data());
    CHECK(batch_lit_scene(mapped, &batched, nullptr, &error));
    CHECK(batched.draws.size() == 2);
    if (batched.draws.size() == 2)
        CHECK(batched.draws[0].material_index != batched.draws[1].material_index);
}
