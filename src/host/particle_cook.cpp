#include "particle_cook.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <unordered_map>

#include "particle_material.h"
#include "particle_source.h"

namespace amr::apt {
namespace {

float number(const Object* object, const char* name) {
    return property(object, name).as<float>(PropKind::Float);
}

int32_t integer(const Object* object, const char* name) {
    return property(object, name).as<int32_t>(PropKind::Int);
}

bool enabled(const Object* object) { return object && property(object, "bEnabled").flag(true); }

// Two leading floats describe the range. Each following scalar entry is a
// literal sample or an endpoint of a random pair. Only evaluate baked tables
// with known scalar packing; parameter-backed distributions take another path.
std::optional<float> max_scalar(Value raw) {
    const auto table = raw.field("LookupTable");
    const int32_t count = table.array().num;
    auto stride = raw.field("LookupTableChunkSize").as<uint8_t>(PropKind::Byte);
    const auto op = raw.field("Op").as<uint8_t>(PropKind::Byte);
    // Retail constants can omit both stride bytes. Their two samples are
    // identical, and there is no clock-dependent lookup.
    if (!stride && op == 0 && count == 4 &&
        table.element(2).as<float>(PropKind::Float, NAN) ==
        table.element(3).as<float>(PropKind::Float, NAN))
        stride = 1;
    if (raw.field("Distribution").object()) return {};
    if (!stride || stride > 2 || op > 3 || count < 2 + stride || (count - 2) % stride)
        return {};
    float maximum = 0;
    for (int32_t i = 2; i < count; ++i) {
        const float value = table.element(i).as<float>(PropKind::Float, NAN);
        if (!std::isfinite(value) || value < 0) return {};
        maximum = std::max(maximum, value);
    }
    return maximum;
}

bool parameter(Value raw) {
    return type_name(raw.field("Distribution").object()).find("Parameter") != std::string::npos;
}

Deadline lod_deadline(const Object* lod) {
    const Object* required = property(lod, "RequiredModule").object();
    const Object* spawn = property(lod, "SpawnModule").object();
    const Object* type = property(lod, "TypeDataModule").object();
    const Value modules = property(lod, "Modules");
    if (parameter(property(spawn, "Rate")) || parameter(property(spawn, "RateScale")))
        return {Completion::ParameterSpawn, 0};

    bool supported = required && spawn && (!type || is_a(type, "ParticleModuleTypeDataMesh"));
    float lifetime = 0;
    for (int32_t i = 0; i < modules.array().num; ++i) {
        const Object* module = modules.element(i).object();
        if (!enabled(module)) continue;
        if (is_a(module, "ParticleModuleKillHeight")) return {Completion::KillHeight, 0};
        if (is_a(module, "ParticleModuleLocationEmitter")) return {Completion::SiblingRead, 0};
        const auto cls = type_name(module);
        static constexpr const char* visual[] = {
            "ParticleModuleAcceleration", "ParticleModuleAccelerationOverLifetime",
            "ParticleModuleAttractorPoint", "ParticleModuleColor", "ParticleModuleColorOverLife",
            "ParticleModuleColorScaleOverLife", "ParticleModuleLocation",
            "ParticleModuleLocationPrimitiveCylinder", "ParticleModuleLocationPrimitiveSphere",
            "ParticleModuleMeshRotation", "ParticleModuleMeshRotationRate", "ParticleModuleOrbit",
            "ParticleModuleParameterDynamic", "ParticleModuleRotation", "ParticleModuleRotationRate",
            "ParticleModuleSize", "ParticleModuleSizeMultiplyLife", "ParticleModuleSizeScale",
            "ParticleModuleSizeScaleByTime", "ParticleModuleSubUV", "ParticleModuleVelocity",
            "ParticleModuleVelocityOverLifetime"
        };
        if (std::find(std::begin(visual), std::end(visual), cls) == std::end(visual) &&
            cls != "ParticleModuleLifetime") supported = false;
        if (is_a(module, "ParticleModuleLifetime")) {
            const Value raw = property(module, "Lifetime");
            const auto upper = max_scalar(raw);
            if (!upper || parameter(raw)) supported = false;
            else lifetime += *upper;
        }
    }

    // Prove the loop-end time also dominates particle death. Continuous rate,
    // a randomized loop clock or a burst that could outlive the clock requires
    // scalar scheduling. This includes an otherwise finite emitter.
    const int32_t loops = integer(required, "EmitterLoops");
    const float duration = number(required, "EmitterDuration");
    const float delay = number(required, "EmitterDelay");
    if (!supported || loops <= 0 || !std::isfinite(duration) || !std::isfinite(delay) ||
        !(duration > 0) || !(delay >= 0) ||
        (loops > 1 && (property(required, "bDelayFirstLoopOnly").flag() && delay != 0)) ||
        property(required, "bEmitterDurationUseRange").flag() ||
        property(required, "bEmitterDelayUseRange").flag())
        return {};
    const auto rate = max_scalar(property(spawn, "Rate"));
    const auto scale = max_scalar(property(spawn, "RateScale"));
    if (enabled(spawn) && !(rate == 0 || scale == 0)) return {};
    const Value bursts = property(spawn, "BurstList");
    for (int32_t i = 0; enabled(spawn) && i < bursts.array().num; ++i) {
        const Value burst = bursts.element(i);
        const float time = burst.field("Time").as<float>(PropKind::Float, NAN);
        // The qualified 30 Hz clock can schedule a burst one tick late and
        // detect death on the following tick. Require both to precede loop end.
        constexpr float scheduler_margin = 2.0f / 30.0f;
        if (!(time >= 0 && time + lifetime + scheduler_margin < duration) || lifetime == 0)
            return {};
    }
    const float done = (duration + delay) * float(loops);
    return std::isfinite(done) ? Deadline{Completion::TimeBound, done} : Deadline{};
}

// Use the original retail flags and Linked reflection values, including CDO
// and archetype inheritance. Name/asset/table IDs are local to this image.
class Cook {
public:
    Cook(Linker& linker, const Package& package, std::map<Object*, ParticleMaterial>& materials)
        : linker_(linker), package_(package), materials_(materials) {}

    CookedPackage run();

private:
    uint32_t add(Section section, Writer writer);
    uint32_t pool(Section section, Writer writer);
    uint32_t string(const std::string& value);
    uint32_t asset(const Object* object);
    uint32_t texture(Object* object);
    uint32_t material(Object* object);
    uint32_t operation(const Object* object);
    uint32_t lod(const Object* object);
    uint32_t slot(const Object* object);
    void system(const Object* object);
    void collect_omissions();

    void fields(Writer& writer, const Struct* type, const uint8_t* data,
                bool system, unsigned depth, const uint8_t* defaults = nullptr);
    void value(Writer& writer, Value value, unsigned depth);
    uint32_t lookup(Value table);
    uint32_t parameters(const Object* object, bool system = false);

    Linker& linker_;
    const Package& package_;
    std::map<Object*, ParticleMaterial>& materials_;
    Records records_;
    std::array<std::map<Bytes, uint32_t>, SectionCount> pools_;
    std::map<std::pair<const Struct*, bool>, uint32_t> defaults_;
    std::map<const Object*, uint32_t> assets_, textures_, material_ids_, operations_, lods_, slots_;
    CookedPackage result_;
};

uint32_t Cook::add(Section section, Writer writer) {
    records_[section].push_back(std::move(writer.bytes));
    return uint32_t(records_[section].size());
}

uint32_t Cook::pool(Section section, Writer writer) {
    auto entry = pools_[section].try_emplace(writer.bytes, uint32_t(records_[section].size() + 1));
    if (entry.second) add(section, std::move(writer));
    return entry.first->second;
}

uint32_t Cook::string(const std::string& value) {
    if (value.empty()) return 0;
    Writer w;
    w.bytes.assign(value.begin(), value.end());
    return pool(Strings, std::move(w));
}

uint32_t Cook::asset(const Object* object) {
    if (!object || !object->package || object->export_index < 0) return 0;
    const auto cached = assets_.find(object);
    if (cached != assets_.end()) return cached->second;
    Writer w;
    w.u32(string(object->package->name()));
    w.u32(uint32_t(object->export_index + 1));
    w.u32(string(object->path()));
    return assets_[object] = add(Assets, std::move(w));
}

uint32_t Cook::texture(Object* object) {
    const auto cached = textures_.find(object);
    if (cached != textures_.end()) return cached->second;
    Writer w;
    w.u32(asset(object));
    w.u32(texture_cap(object));
    result_.textures.insert(object);
    return textures_[object] = add(Textures, std::move(w));
}

uint32_t Cook::material(Object* object) {
    if (!object) return 0;
    const auto cached = material_ids_.find(object);
    if (cached != material_ids_.end()) return cached->second;
    auto found = materials_.find(object);
    if (found == materials_.end())
        found = materials_.emplace(object, resolve_particle_material(linker_, object)).first;
    const auto& value = found->second;
    Writer w;
    w.u32(asset(object));
    w.u32(asset(value.root));
    w.u32(uint32_t(value.blend) | (uint32_t(value.lighting) << 8) |
          (uint32_t(value.two_sided) << 16) | (uint32_t(value.distortion) << 17) |
          (uint32_t(value.sub_uv) << 18) | (uint32_t(value.resource_read) << 19));
    w.u32(string(value.status));
    w.u32(uint32_t(value.textures.size()));
    for (Object* t : value.textures) w.u32(texture(t));
    return material_ids_[object] = add(Materials, std::move(w));
}

uint32_t Cook::lookup(Value table) {
    if (!table.array().num) return 0;
    Writer w;
    w.u32(uint32_t(table.array().num));
    for (int32_t i = 0; i < table.array().num; ++i)
        w.f32(table.element(i).as<float>(PropKind::Float));
    return pool(Tables, std::move(w));
}

void Cook::fields(Writer& w, const Struct* type, const uint8_t* data,
                  bool system, unsigned depth, const uint8_t* defaults) {
    Writer entries;
    uint32_t count = 0;
    if (type && data) for (const Property* p : type->all_props) {
        if (p->offset < 0 || prop_element_stride(p) <= 0 ||
            (p->outer && p->outer->path() == "Core.Object")) continue;
        const std::string name = names().str(p->name);
        if (system && (name == "Emitters" || name == "WarmupTime" || name == "LODDistances"))
            continue;
        Writer values;
        const size_t stride = size_t(prop_element_stride(p));
        for (int32_t i = 0; i < p->array_dim; ++i)
            value(values, {p, data + p->offset + size_t(i) * stride}, depth);
        if (defaults) {
            Writer base;
            for (int32_t i = 0; i < p->array_dim; ++i)
                value(base, {p, defaults + p->offset + size_t(i) * stride}, depth);
            if (values.bytes == base.bytes) continue;
        }
        entries.u32(string(name));
        entries.u32(uint32_t(p->array_dim));
        entries.append(values.bytes);
        ++count;
    }
    w.u32(count);
    w.append(entries.bytes);
}

void Cook::value(Writer& w, Value v, unsigned depth) {
    if (depth > 24) throw std::runtime_error("particle parameter recursion");
    const auto kind = v.property->pk;
    w.u8(uint8_t(kind));
    switch (kind) {
    case PropKind::Byte: w.u8(v.as<uint8_t>(kind)); break;
    case PropKind::Bool: w.u8(v.flag()); break;
    case PropKind::Int: w.u32(uint32_t(v.as<int32_t>(kind))); break;
    case PropKind::Float: w.f32(v.as<float>(kind)); break;
    case PropKind::Name: w.u32(string(names().str(v.as<Name>(kind)))); break;
    case PropKind::Str: w.u32(string(str_get(v.as<ScriptArray>(kind)))); break;
    case PropKind::Object: case PropKind::Component: case PropKind::Class: {
        const auto* object = v.object();
        w.u32(asset(object));
        w.u32(object ? string(object->path()) : 0);
        break;
    }
    case PropKind::Struct: {
        const auto* type = prop_struct_type(v.property);
        const std::string name = type ? names().str(type->name) : std::string();
        w.u32(string(name));
        if (name == "RawDistributionFloat" || name == "RawDistributionVector") {
            w.u8(1);
            const uint32_t table = lookup(v.field("LookupTable"));
            w.u32(table);
            w.u8(v.field("Type").as<uint8_t>(PropKind::Byte));
            w.u8(v.field("Op").as<uint8_t>(PropKind::Byte));
            w.u8(v.field("LookupTableNumElements").as<uint8_t>(PropKind::Byte));
            w.u8(v.field("LookupTableChunkSize").as<uint8_t>(PropKind::Byte));
            w.f32(v.field("LookupTableTimeScale").as<float>(PropKind::Float));
            w.f32(v.field("LookupTableStartTime").as<float>(PropKind::Float));
            const Object* source = v.field("Distribution").object();
            w.u32(string(type_name(source)));
            fields(w, source ? source->cls : nullptr, source ? source->props : nullptr, false, depth + 1);
        } else {
            w.u8(0);
            fields(w, type, v.data, false, depth + 1);
        }
        break;
    }
    case PropKind::Array: {
        const auto array = v.array();
        w.u32(uint32_t(array.num));
        for (int32_t i = 0; i < array.num; ++i) {
            const Value element = v.element(i);
            if (!element.property) throw std::runtime_error("invalid particle parameter array");
            value(w, element, depth + 1);
        }
        break;
    }
    default:
        throw std::runtime_error("unsupported particle property " + v.property->path());
    }
}

uint32_t Cook::parameters(const Object* object, bool system) {
    const auto* cls = object->cls;
    const auto* cdo = cls->cdo;
    const auto* defaults = cdo ? cdo->props : nullptr;
    uint32_t base = 0;
    if (defaults) {
        const auto key = std::make_pair(static_cast<const Struct*>(cls), system);
        auto cached = defaults_.find(key);
        if (cached == defaults_.end()) {
            Writer original;
            original.u32(0);
            fields(original, cls, defaults, system, 0);
            cached = defaults_.emplace(key, pool(Parameters, std::move(original))).first;
        }
        base = cached->second;
    }
    Writer params;
    params.u32(base);
    fields(params, cls, object->props, system, 0, defaults);
    return pool(Parameters, std::move(params));
}

uint32_t Cook::operation(const Object* object) {
    if (!object) return 0;
    const auto cached = operations_.find(object);
    if (cached != operations_.end()) return cached->second;
    if (!object->props) throw std::runtime_error("missing module properties: " + object->path());
    Writer w;
    w.u32(string(type_name(object)));
    w.u32(parameters(object));
    return operations_[object] = pool(Operations, std::move(w));
}

uint32_t Cook::lod(const Object* object) {
    if (!object) return 0;
    const auto cached = lods_.find(object);
    if (cached != lods_.end()) return cached->second;
    const auto* required = property(object, "RequiredModule").object();
    const auto* type = property(object, "TypeDataModule").object();
    Writer w;
    const uint32_t detail = property(object, "DetailMode").as<uint8_t>(PropKind::Byte, 0xff);
    w.u32((uint32_t(integer(object, "Level")) & 0xffff) | (uint32_t(enabled(object)) << 16) |
          (detail << 24));
    w.u32(operation(required));
    w.u32(operation(property(object, "SpawnModule").object()));
    w.u32(operation(type));
    w.u32(material(property(required, "Material").object()));
    w.u32(asset(property(type, "Mesh").object()));
    const Value modules = property(object, "Modules");
    w.u32(uint32_t(modules.array().num));
    for (int32_t i = 0; i < modules.array().num; ++i)
        w.u32(operation(modules.element(i).object()));
    return lods_[object] = add(Lods, std::move(w));
}

uint32_t Cook::slot(const Object* object) {
    // A null slot stays in the template's slot list. A cooked-out export
    // retains its identity and class even though its LOD array was stripped.
    if (!object) return 0;
    const auto cached = slots_.find(object);
    if (cached != slots_.end()) return cached->second;
    const Value levels = property(object, "LODLevels");
    const bool stripped = property(object, "bCookedOut").flag() || !levels.array().num;
    Writer w;
    w.u32(asset(object));
    w.u32(stripped);
    w.u32(string(names().str(property(object, "EmitterName").as<Name>(PropKind::Name))));
    w.u32(string(type_name(object)));
    w.u32(uint32_t(levels.array().num));
    for (int32_t i = 0; i < levels.array().num; ++i)
        w.u32(lod(levels.element(i).object()));
    return slots_[object] = add(Slots, std::move(w));
}

void Cook::system(const Object* object) {
    if (!object->props) throw std::runtime_error("missing template properties: " + object->path());
    const int32_t export_id = object->export_index + 1;
    const Deadline completion = classify_template(object);
    result_.templates.emplace(export_id, completion);
    Writer w;
    w.u32(uint32_t(export_id));
    w.u32(string(object->path()));
    w.f32(number(object, "WarmupTime"));
    w.u32(uint32_t(completion.completion));
    w.f32(completion.seconds);
    w.u32(parameters(object, true));
    const Value distances = property(object, "LODDistances");
    w.u32(uint32_t(distances.array().num));
    for (int32_t i = 0; i < distances.array().num; ++i)
        w.f32(distances.element(i).as<float>(PropKind::Float));
    const Value emitters = property(object, "Emitters");
    w.u32(uint32_t(emitters.array().num));
    for (int32_t i = 0; i < emitters.array().num; ++i) {
        const Object* emitter = emitters.element(i).object();
        w.u32(slot(emitter));
        const Value levels = property(emitter, "LODLevels");
        for (int32_t j = 0; j < levels.array().num; ++j) {
            const Object* lod = levels.element(j).object();
            const Object* required = property(lod, "RequiredModule").object();
            if (Object* m = property(required, "Material").object())
                result_.template_materials[export_id].insert(m);
        }
    }
    add(Templates, std::move(w));
}

void Cook::collect_omissions() {
    // Limit removal to exports owned by a cooked template. Defaults and
    // external distribution archetypes retain their ordinary loader behavior.
    for (size_t i = 0; i < package_.exports().size(); ++i) {
        const Object* object = linker_.resolve(&package_, int32_t(i + 1));
        if (!object || (object->flags & RF_ClassDefaultObject)) continue;
        const std::string type = type_name(object);
        if (!(type == "ParticleSpriteEmitter" || type == "ParticleEmitter" ||
              type == "ParticleLODLevel" || type.find("ParticleModule") == 0 ||
              type.find("Distribution") == 0)) continue;
        for (const Object* outer = object->outer; outer && outer->package == &package_;
             outer = outer->outer) {
            if (!result_.templates.count(outer->export_index + 1)) continue;
            Writer w;
            w.u32(uint32_t(i + 1));
            add(Omitted, std::move(w));
            break;
        }
    }
}

CookedPackage Cook::run() {
    for (size_t i = 0; i < package_.exports().size(); ++i) {
        const Object* object = linker_.resolve(&package_, int32_t(i + 1));
        if (!object || (object->flags & RF_ClassDefaultObject) ||
            type_name(object) != "ParticleSystem") continue;
        system(object);
    }
    if (result_.templates.empty()) return {};
    collect_omissions();
    result_.tables = records_[Tables].size();
    result_.omitted = records_[Omitted].size();
    result_.bytes = encode(source_key(package_), records_);
    if (result_.bytes.empty()) throw std::runtime_error("APT1 image exceeds size limit");
    return std::move(result_);
}

} // namespace

Deadline classify_template(const Object* system) {
    const Value emitters = property(system, "Emitters");
    Deadline result{Completion::TimeBound, 0};
    for (int32_t i = 0; i < emitters.array().num; ++i) {
        const Object* emitter = emitters.element(i).object();
        if (!emitter || property(emitter, "bCookedOut").flag()) continue;
        const Value lods = property(emitter, "LODLevels");
        // A live emitter with multiple selectable clocks needs scalar state.
        if (lods.array().num > 1) result.completion = Completion::Inconclusive;
        for (int32_t j = 0; j < lods.array().num; ++j) {
            const Object* lod = lods.element(j).object();
            if (!enabled(lod)) continue;
            const Deadline d = lod_deadline(lod);
            if (d.completion != Completion::TimeBound) {
                if (d.completion != Completion::Inconclusive) return d;
                result.completion = d.completion;
            }
            result.seconds = std::max(result.seconds, d.seconds);
        }
    }
    if (result.completion != Completion::TimeBound) result.seconds = 0;
    return result;
}

uint32_t texture_cap(const Object* texture) {
    const int32_t largest = std::max(integer(texture, "SizeX"), integer(texture, "SizeY"));
    return largest <= 256 ? 128 : 256;
}

CookedPackage cook_package(Linker& linker, const Package& package,
                           std::map<Object*, ParticleMaterial>& materials) {
    return Cook(linker, package, materials).run();
}

} // namespace amr::apt
