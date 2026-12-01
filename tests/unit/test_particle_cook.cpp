#include <cstddef>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>

#include "core/instance.h"
#include "core/scenario.h"
#include "host/particle_cook.h"
#include "host/particle_material.h"
#include "host/particle_source.h"
#include "test.h"

using namespace amr;
using namespace amr::apt;

namespace {

std::unique_ptr<Package> load(const std::string& directory, const char* name) {
    std::string error;
    auto package = Package::load_file(directory + "/" + name + ".upk", Package::Mode::kStream, &error);
    if (!package) std::fprintf(stderr, "%s\n", error.c_str());
    CHECK(package);
    return package;
}

void check_distribution(const Image& image, uint32_t operation,
                        const Object* source, const char* name) {
    Reader op = image.record(Operations, operation);
    CHECK(image.string(op.u32()) == type_name(source));
    Reader raw = image.parameter(op.u32(), name);
    CHECK_EQ(raw.u32(), 1u);
    CHECK_EQ(raw.u8(), uint8_t(PropKind::Struct));
    CHECK(image.string(raw.u32()) == "RawDistributionFloat");
    CHECK_EQ(raw.u8(), 1u);
    Reader table = image.record(Tables, raw.u32());
    const Value source_raw = property(source, name);
    const Value source_table = source_raw.field("LookupTable");
    const int32_t count = source_table.array().num;
    CHECK(count > 0);
    CHECK_EQ(table.u32(), uint32_t(count));
    for (int32_t i = 0; i < count; ++i) {
        const float input = source_table.element(i).as<float>(PropKind::Float);
        const float result = table.f32();
        CHECK(std::memcmp(&input, &result, sizeof(float)) == 0);
    }
    CHECK(table.ok() && table.remaining() == 0);
    for (auto* field : {"Type", "Op", "LookupTableNumElements", "LookupTableChunkSize"})
        CHECK_EQ(raw.u8(), source_raw.field(field).as<uint8_t>(PropKind::Byte));
    for (auto* field : {"LookupTableTimeScale", "LookupTableStartTime"}) {
        const float input = source_raw.field(field).as<float>(PropKind::Float);
        const float result = raw.f32();
        CHECK(std::memcmp(&input, &result, sizeof(float)) == 0);
    }
}

size_t check_trail2(const Image& image, const Object* system, float tip, float base,
                    float distance, uint32_t cap, bool legacy = false) {
    if (!system) { CHECK(system); return 0; }
    for (uint32_t t = 1; t <= image.count(Templates); ++t) {
        Reader templ = image.record(Templates, t);
        if (templ.i32() != system->export_index + 1) continue;
        templ.skip(5 * 4);
        const uint32_t distances = templ.u32();
        templ.skip(size_t(distances) * 4);
        const uint32_t slots = templ.u32();
        size_t count = 0;
        for (uint32_t i = 0; i < slots; ++i) {
            const uint32_t slot_id = templ.u32();
            if (!slot_id) continue;
            Reader slot = image.record(Slots, slot_id);
            slot.skip(4 * 4);
            const uint32_t lods = slot.u32();
            for (uint32_t j = 0; j < lods; ++j) {
                Trail2 trail;
                if (!image.trail2(slot.u32(), &trail)) continue;
                CHECK(trail.render_as_blade);
                CHECK(trail.use_min_particle_distance);
                CHECK(!trail.loop_spawn);
                const std::array<float, 3> expected_tip{0, 0, legacy && i == 3 ? 40.0f : tip};
                const std::array<float, 3> expected_base{0, 0, legacy && i == 3 ? -10.0f : base};
                CHECK(trail.local_base_points[0] == expected_tip);
                CHECK(trail.local_base_points[1] == expected_base);
                CHECK_EQ(trail.min_particle_distance, distance);
                CHECK_EQ(trail.min_tessellation_distance, 0.0f);
                CHECK_EQ(trail.max_trails, 1u);
                CHECK_EQ(trail.max_particles_per_trail, cap);
                ++count;
            }
        }
        return count;
    }
    return 0;
}

} // namespace

TEST(particle_image_roundtrip_and_bad_identity) {
    RunConfig config;
    std::string config_error;
    CHECK(!config.particle_cook);
    CHECK(parse_run_config("particle_cook 1\n", &config, &config_error));
    CHECK(config.particle_cook);
    CHECK(!parse_run_config("particle_cook true\n", &config, &config_error));
    Records records;
    Writer w;
    w.u32(3);
    w.f32(-0.0f);
    w.f32(1.0f);
    w.f32(-1.0f);
    records[Tables].push_back(w.bytes);
    const auto bytes = encode(42, records);
    std::string error;
    Image image;
    CHECK(image.decode(bytes, 42, &error));
    Reader table = image.record(Tables, 1);
    CHECK_EQ(table.u32(), 3u);
    CHECK_EQ(table.u32(), 0x80000000u);
    CHECK_EQ(table.f32(), 1.0f);
    CHECK_EQ(table.f32(), -1.0f);
    CHECK(!image.decode(bytes, 43, &error));
    auto damaged = bytes;
    damaged.back() ^= 1;
    CHECK(!image.decode(damaged, 42, &error));
    damaged.pop_back();
    CHECK(!image.decode(damaged, 42, &error));
    // A valid checksum is insufficient when the section has bad references.
    Writer op;
    op.u32(123);
    op.u32(0);
    records[Operations].push_back(op.bytes);
    CHECK(!image.decode(encode(42, records), 42, &error));
}

TEST(particle_completion_template_delay) {
    struct SystemValues {
        ScriptArray emitters;
        float delay = 0, delay_low = 0;
        uint32_t use_range = 0;
    } system_values;
    struct RequiredValues {
        int32_t loops = 3;
        float duration = 1.0f, delay = 0.25f;
        uint32_t first_only = 0, recalc = 0;
    } required_values;
    struct LodValues { Object* required; Object* spawn; };
    struct SpawnValues { ScriptArray rate_table; };
    Class system_class, emitter_class, lod_class, required_class, spawn_class;
    ScriptStruct raw;
    raw.kind = ObjKind::ScriptStruct;
    std::deque<Property> props;
    auto add = [&](Struct& owner, const char* name, PropKind kind, size_t offset,
                   size_t size, Object* ref = nullptr) {
        auto& p = props.emplace_back();
        p.name = names().make(name);
        p.kind = ObjKind::Property;
        p.pk = kind;
        p.offset = int32_t(offset);
        p.elem_size = int32_t(size);
        p.bool_mask = 1;
        p.ref = ref;
        owner.own_props.push_back(&p);
    };
    Property object_inner, float_inner;
    object_inner.kind = float_inner.kind = ObjKind::Property;
    object_inner.pk = PropKind::Object;
    object_inner.elem_size = sizeof(Object*);
    float_inner.pk = PropKind::Float;
    float_inner.elem_size = sizeof(float);
    add(system_class, "Emitters", PropKind::Array, offsetof(SystemValues, emitters),
        sizeof(ScriptArray), &object_inner);
    add(system_class, "Delay", PropKind::Float, offsetof(SystemValues, delay), sizeof(float));
    add(system_class, "DelayLow", PropKind::Float, offsetof(SystemValues, delay_low), sizeof(float));
    add(system_class, "bUseDelayRange", PropKind::Bool, offsetof(SystemValues, use_range), 4);
    add(emitter_class, "LODLevels", PropKind::Array, 0, sizeof(ScriptArray), &object_inner);
    add(lod_class, "RequiredModule", PropKind::Object, offsetof(LodValues, required), sizeof(Object*));
    add(lod_class, "SpawnModule", PropKind::Object, offsetof(LodValues, spawn), sizeof(Object*));
    add(required_class, "EmitterLoops", PropKind::Int, offsetof(RequiredValues, loops), 4);
    add(required_class, "EmitterDuration", PropKind::Float, offsetof(RequiredValues, duration), 4);
    add(required_class, "EmitterDelay", PropKind::Float, offsetof(RequiredValues, delay), 4);
    add(required_class, "bDelayFirstLoopOnly", PropKind::Bool, offsetof(RequiredValues, first_only), 4);
    add(required_class, "bDurationRecalcEachLoop", PropKind::Bool, offsetof(RequiredValues, recalc), 4);
    add(spawn_class, "Rate", PropKind::Struct, 0, sizeof(SpawnValues), &raw);
    add(raw, "LookupTable", PropKind::Array, 0, sizeof(ScriptArray), &float_inner);

    Object system, emitter, lod, required, spawn;
    float zeros[4]{};
    SpawnValues spawn_values{{zeros, 4, 4}};
    LodValues lod_values{&required, &spawn};
    Object* lod_slot = &lod;
    ScriptArray lods{&lod_slot, 1, 1};
    Object* emitter_slot = &emitter;
    system_values.emitters = {&emitter_slot, 1, 1};
    auto bind = [](Object& object, Class& cls, void* values) {
        object.cls = &cls;
        object.props = static_cast<uint8_t*>(values);
    };
    bind(system, system_class, &system_values);
    bind(emitter, emitter_class, &lods);
    bind(lod, lod_class, &lod_values);
    bind(required, required_class, &required_values);
    bind(spawn, spawn_class, &spawn_values);

    auto expect_time = [&](float seconds) {
        const auto d = classify_template(&system);
        CHECK(d.completion == Completion::TimeBound);
        CHECK_EQ(d.seconds, seconds);
        CHECK_EQ(d.draws, 0u);
    };
    system_values.delay = 0.5f;
    system_values.delay_low = 0.125f;
    expect_time(5.25f); // Three loops of 1 + 0.25 + 0.5.
    system_values.use_range = 1;
    const auto ranged = classify_template(&system);
    CHECK(ranged.completion == Completion::LifetimeScalar);
    CHECK_EQ(ranged.seconds, 0.0f);
    CHECK_EQ(ranged.draws, uint32_t(DrawDelay));

    system_values.use_range = 0;
    required_values.delay = 0;
    required_values.first_only = 1;
    expect_time(3.0f); // Shortened retail completion gate after rollover.
    system_values.delay = 3.0f;
    expect_time(4.0f); // The gate cannot shorten before the first rollover.
    required_values.recalc = 1;
    CHECK(classify_template(&system).completion == Completion::LifetimeScalar);
    required_values.loops = 1;
    expect_time(4.0f); // A single loop keeps both delay sources.
}

TEST(particle_material_resource_uses_counted_texture_refs) {
    amr::apt::Bytes tail;
    auto word = [&](uint32_t value) {
        for (int bit = 24; bit >= 0; bit -= 8) tail.push_back(uint8_t(value >> bit));
    };
    word(0); // CompileErrors.
    word(0); // Dependency map.
    word(0); // Maximum dependency length.
    for (unsigned i = 0; i < 4; ++i) word(0); // GUID.
    word(1); // UVs.
    word(2);
    word(744);
    word(uint32_t(-219));
    for (unsigned i = 0; i < 5; ++i) word(i == 2 ? 1 : 0);
    word(3); // Later resource data.
    std::vector<int32_t> refs;
    CHECK(material_resource_refs(Reader(tail.data(), tail.size()), &refs));
    CHECK(refs == std::vector<int32_t>({744, -219}));
    CHECK(!material_resource_refs(Reader(tail.data(), tail.size() - 12), &refs));
    tail[35] = 9; // Declared array count does not fit.
    CHECK(!material_resource_refs(Reader(tail.data(), tail.size()), &refs));
}

TEST(particle_retail_cook_templates_distributions_and_materials) {
    const char* env = std::getenv("AMR_PARTICLE_DATA_DIR");
    CHECK(env);
    if (!env) return;
    Linker linker;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                             "Startup", "AliceGame", "Chapter1_W1_VoT_05_NPC"}) {
        auto package = load(env, name);
        if (!package) return;
        linker.add_package(std::move(package));
    }
    CHECK(linker.link());
    CHECK(instantiate_all(linker, nullptr));
    for (auto name : {"P_NPC_Grunt_SpawnBubbles", "P_NPC_Grunt_Bubble_Death"}) {
        const Object* system = linker.find(std::string("FX_NPC_DoomGrunt.") + name);
        CHECK(system);
        if (system) {
            const auto deadline = classify_template(system);
            CHECK(deadline.completion == Completion::FullScalar);
            CHECK(deadline.reason.find("ParticleModuleKillHeight") != std::string::npos);
        }
    }
    const auto* system = linker.find("FX_NPC_Boltfly.P_NPC_Boltfly_ImpactMetal");
    CHECK(system);
    if (!system) return;
    const auto d = classify_template(system);
    CHECK(d.completion == Completion::TimeBound);
    CHECK_EQ(d.seconds, 1.0f);
    CHECK(classify_template(linker.find("FX_Wpn_VorpalBlade.Lv01.P_Wpn_VB_ImpactNPC_Lv01"))
          .completion == Completion::FullScalar);
    Object* dust = linker.find("FX_Wpn_VorpalBlade.M_FX_Dust01");
    CHECK(dust);
    const auto material = resolve_particle_material(linker, dust);
    CHECK(material.resource_read);
    CHECK(material.status == "native resource texture reference");
    CHECK_EQ(material.textures.size(), size_t(1));
    if (!material.textures.empty())
        CHECK(names().str(material.textures.front()->name) == std::string("T_FX_Dust01"));
    CHECK_EQ(material.blend, uint8_t(2));
    CHECK_EQ(material.lighting, uint8_t(2));

    std::map<Object*, ParticleMaterial> materials;
    const auto cooked = cook_package(linker, *system->package, materials);
    CHECK(cooked.omitted > 0 && cooked.tables > 0);
    const auto repeat = cook_package(linker, *system->package, materials);
    CHECK(repeat.bytes == cooked.bytes);
    Image image;
    std::string error;
    CHECK(image.decode(cooked.bytes, source_key(*system->package), &error));
    if (!error.empty()) return;
    Reader templ;
    for (uint32_t i = 1; i <= image.count(Templates); ++i) {
        Reader candidate = image.record(Templates, i);
        if (candidate.i32() == system->export_index + 1) {
            templ = candidate;
            break;
        }
    }
    CHECK(image.string(templ.u32()) == system->path());
    CHECK_EQ(templ.f32(), property(system, "WarmupTime").as<float>(PropKind::Float));
    CHECK_EQ(templ.u32(), uint32_t(Completion::TimeBound));
    CHECK_EQ(templ.f32(), 1.0f);
    templ.u32(); // Template parameters.
    const auto distances = property(system, "LODDistances");
    CHECK_EQ(templ.i32(), distances.array().num);
    for (int32_t i = 0; i < distances.array().num; ++i)
        CHECK_EQ(templ.f32(), distances.element(i).as<float>(PropKind::Float));
    const auto emitters = property(system, "Emitters");
    CHECK_EQ(templ.i32(), emitters.array().num);
    for (int32_t i = 0; i < emitters.array().num; ++i) {
        const auto* emitter = emitters.element(i).object();
        Reader slot = image.record(Slots, templ.u32());
        CHECK(emitter);
        if (!emitter) continue;
        CHECK(image.omits(uint32_t(emitter->export_index + 1)));
        CHECK(slot.u32() > 0); // Asset.
        const auto lods = property(emitter, "LODLevels");
        CHECK_EQ(slot.u32(), uint32_t(lods.array().num == 0));
        slot.skip(8); // Emitter and class names.
        CHECK_EQ(slot.i32(), lods.array().num);
        for (int32_t j = 0; j < lods.array().num; ++j) {
            const auto* lod = lods.element(j).object();
            Reader compiled = image.record(Lods, slot.u32());
            CHECK(image.omits(uint32_t(lod->export_index + 1)));
            CHECK((compiled.u32() & (1u << 16)) != 0);
            CHECK(compiled.u32() > 0); // Required op.
            check_distribution(image, compiled.u32(), property(lod, "SpawnModule").object(), "Rate");
            compiled.skip(12); // Type-data op, material, mesh.
            const auto modules = property(lod, "Modules");
            CHECK_EQ(compiled.i32(), modules.array().num);
            for (int32_t op = 0; op < modules.array().num; ++op) {
                const auto* module = modules.element(op).object();
                const uint32_t id = compiled.u32();
                CHECK(image.string(image.record(Operations, id).u32()) == type_name(module));
                if (is_a(module, "ParticleModuleLifetime"))
                    check_distribution(image, id, module, "Lifetime");
            }
        }
    }
    CHECK((templ.u32() & ~kCompletionDrawMask) == 0);
    CHECK_EQ(templ.u32(), 0u);
    CHECK(templ.ok() && !templ.remaining());
    for (auto* level : {"Hyst", "Lv01", "Lv02", "Lv03", "Lv04"}) {
        const auto* idle = linker.find(std::string("FX_Wpn_VorpalBlade.") + level +
                                       ".P_Wpn_VB_IdleFX_" + level);
        CHECK_EQ(check_trail2(image, idle, 15, -15, 10, 50), size_t(1));
        if (idle) CHECK(classify_template(idle).completion == Completion::FullScalar);
    }
    CHECK_EQ(check_trail2(image, linker.find("GFX_Weapons.VorpalBlade.VB_M_Trail_L4"),
                         35, -30, 10, 100, true), size_t(4));
    const auto* ink = linker.find("FX_NPC_DoomGrunt.P_NPC_Grunt_InkTrail_dot2");
    CHECK(ink);
    if (ink) {
        const auto ink_package = cook_package(linker, *ink->package, materials);
        Image ink_image;
        CHECK(ink_image.decode(ink_package.bytes, source_key(*ink->package), &error));
        CHECK_EQ(check_trail2(ink_image, ink, 100, -40, 20, 200), size_t(2));
    }
    const auto anim = classify_template(linker.find("FX_Wpn_VorpalBlade.Lv01.P_VB_BladeTrail_Lv01"));
    CHECK(anim.completion == Completion::NeverUnlessDeactivated);
    CHECK((anim.draws & (DrawRate | DrawRateScale | DrawBurstCount)) == 0);
    const auto hit = classify_template(linker.find("FX_NPC_DoomGrunt.P_NPC_miniGrunt_Dmg_01"));
    CHECK(hit.completion == Completion::LifetimeScalar);
    CHECK(hit.draws & DrawLifetime);
    const auto death = classify_template(linker.find("GFX_Alice.Death.DT_W_NPC"));
    CHECK(death.completion == Completion::Unclassified);
    CHECK(death.reason == "slot 0 LOD 0: ParticleModuleSpawn.Rate");

}
