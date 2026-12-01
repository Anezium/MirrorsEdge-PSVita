#include <cstdlib>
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
        if (system) CHECK(classify_template(system).completion == Completion::KillHeight);
    }
    const auto* system = linker.find("FX_NPC_Boltfly.P_NPC_Boltfly_ImpactMetal");
    CHECK(system);
    if (!system) return;
    const auto d = classify_template(system);
    CHECK(d.completion == Completion::TimeBound);
    CHECK_EQ(d.seconds, 1.0f);
    CHECK(classify_template(linker.find("FX_Wpn_VorpalBlade.Lv01.P_Wpn_VB_ImpactNPC_Lv01"))
          .completion == Completion::SiblingRead);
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
    CHECK(templ.ok() && !templ.remaining());
}
