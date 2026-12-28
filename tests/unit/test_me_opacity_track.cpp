#include <cstdlib>
#include <random>
#include "test.h"
#include "core/animtree.h"
#include "me_one_map.h"
#include "core/matinee.h"
#include "vita/scene_materials.h"
#include "../../tools/me_material_states.h"

using namespace amr;
using namespace amr::vita;

namespace {
SceneData with_track(const std::string& path, const std::string& parameter) {
    SceneData scene;
    scene.materials.resize(3);
    scene.materials[0].name = "Other";
    scene.materials[1].name = path;
    scene.materials[1].flags = kMaterialTranslucent;
    MeMaterialLook look;
    look.opacity = parameter;
    scene.materials[2].name = look.name(path, 1);
    return scene;
}
}

TEST(me_opacity_track_continuous_and_isolated) {
    auto scene = with_track("Decor.Panel", "strength");
    SceneTables tables;
    tables.publish(scene, {}, {});
    MeMaterialStates states(scene);
    CHECK_EQ(states.slots(), size_t(1));
    MeMaterialLook remap;
    std::string path;
    size_t index = 0;
    CHECK(remap.parse(scene.materials[2].name, &path, &index));
    CHECK_EQ(index, size_t(1));
    CHECK(remap.name(path, index + 47) == "Decor.Panel@48:OPACITY=strength");
    MeMaterialParams params;
    int updates = 0;
    const auto sample = [&] {
        states.capture(params, 0, [](size_t, size_t) { CHECK(false); },
            [](size_t, const float*) { CHECK(false); }, [&](size_t i, float f) {
                ++updates;
                CHECK_EQ(i, size_t(1));
                tables.set_opacity(i, f);
            });
        CHECK_EQ(tables.materials()[0].opacity(), 1.f);
        return tables.materials()[1].opacity();
    };
    CHECK_EQ(sample(), 1.f);
    CHECK_EQ(sample(), 1.f);
    CHECK_EQ(updates, 1);
    params.set("Other", "Strength", 0);
    CHECK_EQ(sample(), 1.f);
    std::mt19937 random(28417);
    for (int i = 0; i < 2048; ++i) {
        const float factor = float(random() >> 8) / 16777216.f;
        const float alpha = float(random() >> 8) / 16777216.f;
        params.set("Decor.Panel", "Strength", factor);
        CHECK_EQ(sample(), factor);
        CHECK_EQ(tables.materials()[1].sampled_opacity(alpha), alpha * factor);
    }
    params.set("Decor.Panel", "strength", 0);
    CHECK_EQ(sample(), 0.f);
    scene.materials[1].flags |= kMaterialConstantOpacity;
    CHECK_EQ(MeMaterialStates(scene).slots(), size_t(0));
}

// The boundary under test is the actual TdUsed output, not a player input replay.
TEST(me_opacity_track_retail_delay_and_matinee) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with Stormdrain_StdE_Spt");
        return;
    }
    const std::string level = "Stormdrain_StdE_Spt";
    MeNativeState state;
    Map map(level, data, plain);
    map.rt.vm->me_state = &state;
    auto& w = *map.world;
    auto& k = *w.kismet();
    std::string why;
    CHECK(k.initialize({level}, &why));
    const auto find = [&](int id) -> Object* {
        for (auto* o : map.rt.linker.objects())
            if (o && o->package && o->package->name() == level && o->export_index + 1 == id) return o;
        return nullptr;
    };
    auto* used = find(4198);
    auto* instance = find(3082);
    auto* track = find(1787);
    auto* action = find(4114);
    CHECK(used && instance && track && action);
    if (!used || !instance || !track || !action) return;
    CHECK(w.get_object(used, "InteractSkelMeshRef") == find(6561));
    me::ScalarTracks tracks;
    me::settable_colours(map.rt.linker, &tracks);
    auto name = me::opacity_track(instance, tracks);
    CHECK(name == "opacity");
    auto scene = with_track(instance->path(), name);
    MeMaterialStates states(scene);
    float scale = -1;
    const auto step = [&] {
        k.tick(1.f / 30.f);
        states.capture(state.material_params, w.time(), [](size_t, size_t) { CHECK(false); },
            [](size_t, const float*) { CHECK(false); }, [&](size_t, float f) { scale = f; });
        return scale;
    };
    for (int i = 0; i < 180; ++i) CHECK_EQ(step(), 1.f);
    CHECK(k.activate_named_output_link(used, "Start"));
    for (int i = 0; i < 58; ++i) CHECK_EQ(step(), 1.f);
    int changing = 0;
    for (int i = 0; i < 100; ++i) {
        const float value = step();
        if (value > 0 && value < 1) {
            CHECK_EQ(value, k.matinee()->eval_float_curve(track, "FloatTrack", w.get_float(action, "Position")));
            ++changing;
        }
    }
    CHECK(changing > 50);
    CHECK_EQ(scale, 0.f);
    CHECK(w.event_errors().empty());
    CHECK(w.script_errors().empty());
}
