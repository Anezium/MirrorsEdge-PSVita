#include "particle_program.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "particle_life.h"
#include "particle_source.h"

namespace amr::particles {
namespace {

float lerp(float a, float b, float t) { return a + (b - a) * t; }

// Both readers below present the same tagged fields: Cooked walks APT1 value
// lists (override block first, then the class default block), Reflected walks
// the instantiated objects.
struct Cooked {
    const apt::Image* image = nullptr;
    Reader value;
    uint32_t block = 0;
    Reader fields;
    bool has_fields = false;

    Cooked field(const char* name) const {
        if (block) {
            Reader item = image->parameter(block, name);
            if (item.ok() && item.remaining() && item.u32()) return {image, item};
        }
        if (!has_fields) return {image, {}};
        Reader r = fields;
        const uint32_t count = r.u32();
        for (uint32_t i = 0; i < count && r.ok(); ++i) {
            const bool match = image->string(r.u32()) == name;
            const uint32_t dim = r.u32();
            if (match && dim) return {image, r};
            for (uint32_t j = 0; j < dim; ++j) skip(r);
        }
        return {image, {}};
    }
    static void skip(Reader& r) {
        switch (PropKind(r.u8())) {
        case PropKind::Byte: case PropKind::Bool: r.skip(1); break;
        case PropKind::Int: case PropKind::Float: case PropKind::Name: case PropKind::Str:
            r.skip(4); break;
        case PropKind::Object: case PropKind::Class: case PropKind::Component:
            r.skip(8); break;
        case PropKind::Struct: {
            r.skip(4);
            if (r.u8()) r.skip(20);
            skip_fields(r);
            break;
        }
        case PropKind::Array: {
            const uint32_t count = r.u32();
            for (uint32_t i = 0; i < count && r.ok(); ++i) skip(r);
            break;
        }
        default: r.fail(); break;
        }
    }
    static void skip_fields(Reader& r) {
        const uint32_t count = r.u32();
        for (uint32_t i = 0; i < count && r.ok(); ++i) {
            r.skip(4);
            const uint32_t dim = r.u32();
            for (uint32_t j = 0; j < dim && r.ok(); ++j) skip(r);
        }
    }
    template<class T> T as(PropKind kind, T fallback = {}) const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != kind) return fallback;
        switch (kind) {
        case PropKind::Float: return T(r.f32());
        case PropKind::Int: return T(r.i32());
        case PropKind::Bool: case PropKind::Byte: return T(r.u8());
        default: return fallback;
        }
    }
    bool flag(bool fallback = false) const { return as<uint8_t>(PropKind::Bool, fallback) != 0; }
    Name name() const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != PropKind::Name) return {};
        return names().make(image->string(r.u32()));
    }
    std::string name_key() const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != PropKind::Name) return {};
        return NameTable::lower(image->string(r.u32()));
    }
    std::string object_path() const {
        Reader r = value;
        if (!r.remaining()) return {};
        const auto kind = PropKind(r.u8());
        if (kind != PropKind::Object && kind != PropKind::Component) return {};
        r.u32();
        return image->string(r.u32());
    }
    Cooked structure() const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != PropKind::Struct) return {image, {}};
        r.skip(4);
        if (r.u8()) r.skip(20);
        return {image, {}, 0, r, true};
    }
    template<class F> void each(F visit) const {
        Reader r = value;
        if (!r.remaining() || PropKind(r.u8()) != PropKind::Array) return;
        const uint32_t count = r.u32();
        for (uint32_t i = 0; i < count && r.ok(); ++i) {
            visit(Cooked{image, r});
            skip(r);
        }
    }
};

struct Reflected : apt::Value {
    Reflected(apt::Value value = {}) : apt::Value(value) {}
    Reflected field(const char* key) const { return apt::Value::field(key); }
    Name name() const { return as<Name>(PropKind::Name); }
    std::string name_key() const { return NameTable::lower(names().str(name())); }
    std::string object_path() const { return object() ? object()->path() : std::string(); }
    Reflected structure() const { return *this; }
    template<class F> void each(F visit) const {
        for (int i = 0; i < array().num; ++i) visit(Reflected{element(i)});
    }
};

struct ObjectFields {
    const Object* object = nullptr;
    Reflected field(const char* key) const { return apt::property(object, key); }
};

template<class V> float number(const V& value, const char* field, float def = 0) {
    return value.field(field).template as<float>(PropKind::Float, def);
}
template<class V> int32_t integer(const V& value, const char* field, int32_t def = 0) {
    return value.field(field).template as<int32_t>(PropKind::Int, def);
}
template<class V> uint8_t byte(const V& value, const char* field, uint8_t def = 0) {
    return value.field(field).template as<uint8_t>(PropKind::Byte, def);
}
template<class V> bool flag(const V& value, const char* field, bool def = false) {
    return value.field(field).flag(def);
}
template<class V> Vec3 vector(const V& data) {
    const auto v = data.structure();
    return {number(v, "X"), number(v, "Y"), number(v, "Z")};
}

template<class V> void curve(std::vector<CurvePoint>* out, const V& interp, bool is_vector) {
    interp.structure().field("Points").each([&](const auto& entry) {
        const auto p = entry.structure();
        for (int axis = 0; axis < (is_vector ? 3 : 1); ++axis) {
            CurvePoint point;
            point.in = number(p, "InVal");
            point.mode = byte(p, "InterpMode");
            if (is_vector) {
                const Vec3 o = vector(p.field("OutVal"));
                const Vec3 a = vector(p.field("ArriveTangent"));
                const Vec3 l = vector(p.field("LeaveTangent"));
                const float* oo = &o.x; const float* aa = &a.x; const float* ll = &l.x;
                point.out = oo[axis]; point.arrive = aa[axis]; point.leave = ll[axis];
            } else {
                point.out = number(p, "OutVal");
                point.arrive = number(p, "ArriveTangent");
                point.leave = number(p, "LeaveTangent");
            }
            out[axis].push_back(point);
        }
    });
}

// The distribution object that survived the cook. Unknown classes leave the
// source Missing, which the completion classifier reports.
template<class V> void source(Distribution& d, const std::string& type, const V& fields, bool visual) {
    if (type.empty()) return;
    if (type == "DistributionFloatParticleParameter") {
        d.source = Distribution::Source::Parameter;
        if (visual) d.parameter_key = fields.field("ParameterName").name_key();
        else d.parameter = fields.field("ParameterName").name();
        d.parameter_mode = byte(fields, "ParamMode");
        d.input_min = number(fields, "MinInput");
        d.input_max = number(fields, "MaxInput", 1);
        d.output_min = number(fields, "MinOutput");
        d.output_max = number(fields, "MaxOutput", 1);
        d.a.x = number(fields, "Constant");
    } else if (type == "DistributionFloatConstant" || type == "DistributionVectorConstant") {
        d.source = Distribution::Source::Constant;
        d.a = d.vector ? vector(fields.field("Constant")) : Vec3{number(fields, "Constant"), 0, 0};
    } else if (type == "DistributionFloatUniform" || type == "DistributionVectorUniform") {
        d.source = Distribution::Source::Uniform;
        d.a = d.vector ? vector(fields.field("Min")) : Vec3{number(fields, "Min"), 0, 0};
        d.b = d.vector ? vector(fields.field("Max")) : Vec3{number(fields, "Max"), 0, 0};
    } else if (type == "DistributionFloatConstantCurve" || type == "DistributionVectorConstantCurve") {
        d.source = Distribution::Source::ConstantCurve;
        curve(d.curve, fields.field("ConstantCurve"), d.vector);
    }
}

void finish_table(Distribution& d) {
    if (d.source != Distribution::Source::Missing || d.lookup.size() < 3) return;
    const uint8_t dimension = d.vector ? 3 : 1;
    if (!d.op || !d.chunk || d.lookup.size() < size_t(2 + d.chunk)) return;
    if (d.op >= 2 && d.chunk < 2 * dimension) return;
    if (d.op > 3) return;
    d.source = Distribution::Source::Table;
}

Distribution distribution(const Cooked& field, bool visual) {
    Distribution d;
    Reader r = field.value;
    if (!r.remaining() || PropKind(r.u8()) != PropKind::Struct) return d;
    d.vector = field.image->string(r.u32()) == "RawDistributionVector";
    if (!r.u8()) return d;
    Reader table = field.image->record(apt::Tables, r.u32());
    if (table.remaining()) {
        const uint32_t count = table.u32();
        for (uint32_t i = 0; i < count && table.ok(); ++i) d.lookup.push_back(table.f32());
    }
    d.type = r.u8();
    d.op = r.u8();
    r.u8();
    d.chunk = r.u8();
    d.time_scale = r.f32();
    d.start_time = r.f32();
    // Packs of the other game that were cooked while the loader lost the inherited members: a baked table without its
    // operation and chunk size. Its first sample stood for the whole table.
    if (!d.op && d.lookup.size() >= 3) {
        d.op = 1;
        d.chunk = d.vector ? 3 : 1;
    }
    const auto type = field.image->string(r.u32());
    if (visual) {
        d.visual_table = true;
        finish_table(d);
    }
    if (d.source == Distribution::Source::Missing)
        source(d, type, Cooked{field.image, {}, 0, r, true}, visual);
    finish_table(d);
    return d;
}

Distribution distribution(const Reflected& field, bool visual) {
    Distribution d;
    const auto* structure = field.property ? prop_struct_type(field.property) : nullptr;
    if (!structure) return d;
    d.vector = same_name(names().str(structure->name), "RawDistributionVector");
    field.field("LookupTable").each([&](const Reflected& v) {
        d.lookup.push_back(v.as<float>(PropKind::Float));
    });
    d.type = byte(field, "Type");
    d.op = byte(field, "Op");
    d.chunk = byte(field, "LookupTableChunkSize");
    d.time_scale = number(field, "LookupTableTimeScale");
    d.start_time = number(field, "LookupTableStartTime");
    const auto* object = field.field("Distribution").object();
    if (visual) {
        d.visual_table = true;
        finish_table(d);
    }
    if (d.source == Distribution::Source::Missing)
        source(d, apt::type_name(object), ObjectFields{object}, visual);
    finish_table(d);
    return d;
}

bool is(const std::string& type, const char* base) {
    return type == base || type == std::string(base) + "_Seeded";
}

template<class V> bool appearance(Module& m, const std::string& type, const V& f) {
    auto raw = [&](const char* key) { return distribution(f.field(key), true); };
    if (is(type, "ParticleModuleColor")) {
        m.kind = Kind::Color;
        m.value = raw("StartColor");
        m.extra = raw("StartAlpha");
    } else if (type == "ParticleModuleColorOverLife") {
        m.kind = Kind::ColorLife;
        m.value = raw("ColorOverLife");
        m.extra = raw("AlphaOverLife");
    } else if (type == "ParticleModuleColorScaleOverLife") {
        m.kind = Kind::ColorScale;
        m.value = raw("ColorScaleOverLife");
        m.extra = raw("AlphaScaleOverLife");
        m.flag2 = flag(f, "bEmitterTime");
    } else if (is(type, "ParticleModuleSize")) {
        m.kind = Kind::Size;
        m.value = raw("StartSize");
    } else if (type == "ParticleModuleSizeMultiplyLife" || type == "ParticleModuleSizeScaleByTime") {
        const bool time = type == "ParticleModuleSizeScaleByTime";
        m.kind = time ? Kind::SizeTime : Kind::SizeLife;
        m.value = raw(time ? "SizeScaleByTime" : "LifeMultiplier");
        m.flag1 = flag(f, time ? "bEnableX" : "MultiplyX", true);
        m.flag2 = flag(f, time ? "bEnableY" : "MultiplyY", true);
        m.flag3 = flag(f, time ? "bEnableZ" : "MultiplyZ", true);
    } else if (type == "ParticleModuleSizeMultiplyVelocity") {
        m.kind = Kind::SizeSpeed;
        m.value = raw("VelocityMultiplier");
        m.flag1 = flag(f, "MultiplyX", true);
        m.flag2 = flag(f, "MultiplyY", true);
        m.flag3 = flag(f, "MultiplyZ", true);
    } else if (type == "ParticleModuleSizeScale") {
        m.kind = Kind::SizeScale;
        m.value = raw("SizeScale");
    } else if (is(type, "ParticleModuleRotation")) {
        m.kind = Kind::Rotation;
        m.value = raw("StartRotation");
    } else if (is(type, "ParticleModuleRotationRate")) {
        m.kind = Kind::RotationRate;
        m.value = raw("StartRotationRate");
    } else if (type == "ParticleModuleRotationRateMultiplyLife" || type == "ParticleModuleMeshRotationRateMultiplyLife") {
        m.kind = type == "ParticleModuleRotationRateMultiplyLife" ? Kind::RotationRateLife : Kind::MeshRotationRateLife;
        m.value = raw("LifeMultiplier");
    } else if (is(type, "ParticleModuleMeshRotation")) {
        m.kind = Kind::MeshRotation;
        m.value = raw("StartRotation");
        m.flag1 = flag(f, "bInheritParent");
    } else if (is(type, "ParticleModuleMeshRotationRate")) {
        m.kind = Kind::MeshRotationRate;
        m.value = raw("StartRotationRate");
    } else if (type == "ParticleModuleSubUV") {
        m.kind = Kind::SubUV;
        m.value = raw("SubImageIndex");
        m.flag1 = flag(f, "bUseRealTime");
    } else if (type == "ParticleModuleOrbit") {
        m.kind = Kind::Orbit;
        m.value = raw("OffsetAmount");
        m.extra = raw("RotationAmount");
        m.third = raw("RotationRateAmount");
        m.mode = byte(f, "ChainMode");
        m.visual = std::make_shared<VisualModule>();
        const char* keys[] = {"OffsetOptions", "RotationOptions", "RotationRateOptions"};
        for (size_t i = 0; i < 3; ++i) {
            const auto o = f.field(keys[i]).structure();
            m.visual->orbit_options[i] = uint8_t(flag(o, "bProcessDuringSpawn", true)) |
                uint8_t(flag(o, "bProcessDuringUpdate") << 1) | uint8_t(flag(o, "bUseEmitterTime") << 2);
        }
    } else if (is(type, "ParticleModuleParameterDynamic")) {
        m.kind = Kind::Dynamic;
        m.visual = std::make_shared<VisualModule>();
        f.field("DynamicParams").each([&](const auto& entry) {
            if (m.visual->dynamic.size() == 4) return;
            const auto v = entry.structure();
            m.visual->dynamic.push_back({distribution(v.field("ParamValue"), true),
                byte(v, "ValueMethod"), flag(v, "bUseEmitterTime"),
                flag(v, "bSpawnTimeOnly"), flag(v, "bScaleVelocityByParamValue")});
        });
    } else {
        return false;
    }
    return true;
}

template<class V> void module(Lod& lod, const std::string& type, const V& fields, bool visual) {
    if (!flag(fields, "bEnabled", true)) return;
    if (type == "ParticleModuleOrientationAxisLock") {
        if (visual) lod.visual->lock_axis = byte(fields, "LockAxisFlags");
        return;
    }
    Module m;
    auto raw = [&](const char* name) { return distribution(fields.field(name), visual); };
    // The clock side follows the particles that meet the world. The length of their ray is their size.
    if (!visual && (type == "ParticleModuleCollision" || type == "TdParticleModuleCollision")) {
        if (particle_hits_off) return;
        m.kind = Kind::Collision;
        m.collision = std::make_shared<CollisionModule>();
        auto& c = *m.collision;
        c.rules = {byte(fields, "CollisionCompletionOption"), flag(fields, "bPawnsDoNotDecrementCount"),
                   flag(fields, "bOnlyVerticalNormalsDecrementCount"), number(fields, "DirScalar"), number(fields, "VerticalFudgeFactor")};
        c.damping = raw("DampingFactor");
        c.damping_rotation = raw("DampingFactorRotation");
        c.max = raw("MaxCollisions");
        c.delay = raw("DelayAmount");
        c.mass = raw("ParticleMass");
        c.push = flag(fields, "bApplyPhysics");
        c.drop_detail = flag(fields, "bDropDetail");
        c.sound = flag(fields, "bPlaySoundOnCollision");
        c.sound_kind = byte(fields, "ParticleType");
        c.default_material = fields.field("DefaultImpactMaterial").object_path();
        lod.collides = true;
    } else if (!visual && is(type, "ParticleModuleSize")) {
        m.kind = Kind::Size;
        m.value = raw("StartSize");
    } else if (!visual && type == "ParticleModuleSizeMultiplyLife") {
        m.kind = Kind::SizeLife;
        m.value = raw("LifeMultiplier");
        m.flag1 = flag(fields, "MultiplyX", true);
        m.flag2 = flag(fields, "MultiplyY", true);
        m.flag3 = flag(fields, "MultiplyZ", true);
    } else if (is(type, "ParticleModuleLifetime")) {
        m.kind = Kind::Lifetime;
        m.value = raw("Lifetime");
    } else if (type == "ParticleModuleKillHeight") {
        m.kind = Kind::KillHeight;
        m.value = raw("Height");
        m.flag1 = flag(fields, "bFloor");
        m.flag2 = flag(fields, "bAbsolute");
        m.flag3 = flag(fields, "bApplyPSysScale");
    } else if (type == "ParticleModuleKillBox") {
        m.kind = Kind::KillBox;
        m.value = raw("LowerLeftCorner");
        m.extra = raw("UpperRightCorner");
        m.flag1 = flag(fields, "bKillInside");
        m.flag2 = flag(fields, "bAbsolute");
    } else if (type == "ParticleModuleLocationEmitter") {
        m.kind = Kind::Sibling;
        if (visual) {
            m.visual = std::make_shared<VisualModule>();
            m.visual->source_key = fields.field("EmitterName").name_key();
        } else {
            m.source = fields.field("EmitterName").name();
        }
        m.mode = byte(fields, "SelectionMethod");
        m.flag1 = flag(fields, "InheritSourceVelocity");
        m.scale = number(fields, "InheritSourceVelocityScale", 1);
    } else if (is(type, "ParticleModuleLocation")) {
        m.kind = Kind::Location;
        m.value = raw("StartLocation");
    } else if (is(type, "ParticleModuleVelocity")) {
        m.kind = Kind::Velocity;
        m.value = raw("StartVelocity");
        m.extra = raw("StartVelocityRadial");
    } else if (is(type, "ParticleModuleAcceleration")) {
        m.kind = Kind::Acceleration;
        m.value = raw("Acceleration");
    } else if (type == "ParticleModuleAccelerationOverLifetime") {
        m.kind = Kind::AccelerationOverLife;
        m.value = raw("AccelOverLife");
    } else if (type == "ParticleModuleVelocityOverLifetime") {
        m.kind = Kind::VelocityOverLife;
        m.value = raw("VelOverLife");
        m.flag3 = flag(fields, "Absolute");
    } else if (type == "ParticleModuleAttractorPoint") {
        m.kind = Kind::AttractorPoint;
        m.value = raw("Position");
        m.extra = raw("Range");
        m.third = raw("Strength");
        m.flag3 = flag(fields, "StrengthByDistance");
        if (visual) {
            m.flag1 = flag(fields, "bUseWorldSpacePosition");
            m.flag2 = flag(fields, "bAffectBaseVelocity");
        }
    } else if (is(type, "ParticleModuleLocationPrimitiveSphere") ||
               is(type, "ParticleModuleLocationPrimitiveCylinder")) {
        const bool sphere = type.find("Sphere") != std::string::npos;
        m.kind = sphere ? Kind::Sphere : Kind::Cylinder;
        m.value = raw("StartLocation");
        m.extra = raw("StartRadius");
        m.third = raw(sphere ? "VelocityScale" : "StartHeight");
        m.mode = byte(fields, "HeightAxis");
        m.flag1 = flag(fields, "SurfaceOnly");
        m.flag2 = flag(fields, "Velocity");
        m.flag3 = flag(fields, "RadialVelocity");
        static constexpr const char* axis[] = {"Positive_X", "Negative_X", "Positive_Y",
                                               "Negative_Y", "Positive_Z", "Negative_Z"};
        for (unsigned i = 0; i < 6; ++i) if (flag(fields, axis[i], true)) m.axes |= uint8_t(1u << i);
        if (!sphere) {
            m.visual = std::make_shared<VisualModule>();
            m.visual->cylinder_velocity = raw("VelocityScale");
        }
    } else if (!visual || !appearance(m, type, fields)) {
        return;
    }
    if (m.kind == Kind::Velocity || m.kind == Kind::Acceleration ||
        m.kind == Kind::AccelerationOverLife || m.kind == Kind::VelocityOverLife) {
        m.flag1 = flag(fields, "bAlwaysInWorldSpace");
        if (visual && (m.kind == Kind::Velocity || m.kind == Kind::VelocityOverLife))
            m.flag1 = flag(fields, "bInWorldSpace", m.flag1);
        m.flag2 = flag(fields, "bApplyOwnerScale");
    }
    if (type.size() > 7 && type.compare(type.size() - 7, 7, "_Seeded") == 0) {
        const auto seed = fields.field("RandomSeedInfo").structure();
        m.seeded = true;
        m.reset_seed = flag(seed, "bResetSeedOnEmitterLooping");
        if (visual) {
            if (!m.visual) m.visual = std::make_shared<VisualModule>();
            m.visual->seed_key = seed.field("ParameterName").name_key();
        } else {
            m.seed_parameter = seed.field("ParameterName").name();
        }
        m.seed_from_instance = flag(seed, "bGetSeedFromInstance");
        m.seed_is_index = flag(seed, "bInstanceSeedIsIndex");
        m.random_seed = flag(seed, "bRandomlySelectSeedArray");
        seed.field("RandomSeeds").each([&](const auto& value) {
            m.seeds.push_back(value.template as<int32_t>(PropKind::Int));
        });
    }
    lod.modules.push_back(std::move(m));
}

// Only a ray asks for the size. Elsewhere it would draw random numbers for nothing.
void finish_modules(Lod& lod, bool visual) {
    if (visual || lod.collides) return;
    lod.modules.erase(std::remove_if(lod.modules.begin(), lod.modules.end(), [](const Module& m) {
        return m.kind == Kind::Size || m.kind == Kind::SizeLife;
    }), lod.modules.end());
}

template<class V> void required(Lod& lod, const V& r) {
    lod.legacy = flag(r, "bUseLegacyEmitterTime", true);
    lod.duration = number(r, "EmitterDuration", 1);
    lod.duration_low = number(r, "EmitterDurationLow");
    lod.duration_range = flag(r, "bEmitterDurationUseRange");
    lod.delay = number(r, "EmitterDelay");
    lod.delay_low = number(r, "EmitterDelayLow");
    lod.delay_range = flag(r, "bEmitterDelayUseRange");
    lod.delay_first = flag(r, "bDelayFirstLoopOnly");
    lod.recalc = flag(r, "bDurationRecalcEachLoop");
    lod.local = flag(r, "bUseLocalSpace");
    lod.loops = integer(r, "EmitterLoops");
    lod.kill_on_completed = flag(r, "bKillOnCompleted");
    lod.kill_on_deactivate = flag(r, "bKillOnDeactivate");
    if (lod.visual) {
        auto& v = *lod.visual;
        v.subuv = byte(r, "InterpolationMethod");
        v.alignment = byte(r, "ScreenAlignment");
        v.render_mode = byte(r, "EmitterRenderMode");
        v.columns = uint16_t(std::clamp(integer(r, "SubImages_Horizontal", 1), 1, 256));
        v.rows = uint16_t(std::clamp(integer(r, "SubImages_Vertical", 1), 1, 256 / v.columns));
        v.random_changes = integer(r, "RandomImageChanges");
    }
}

template<class V> void spawn(Lod& lod, const V& fields) {
    lod.has_spawn = true;
    lod.rate = distribution(fields.field("Rate"), lod.visual != nullptr);
    lod.rate_scale = distribution(fields.field("RateScale"), lod.visual != nullptr);
    fields.field("BurstList").each([&](const auto& entry) {
        const auto b = entry.structure();
        lod.bursts.push_back({number(b, "Time"), integer(b, "Count"), integer(b, "CountLow", -1)});
    });
}

void type_data(Lod& lod, const std::string& type) {
    lod.anim_trail = type == "ParticleModuleTypeDataAnimTrail";
    lod.mesh = type == "ParticleModuleTypeDataMesh";
    if (lod.visual) lod.visual->sprite = type.empty();
}

template<class V> void template_fields(Program& p, const V& fields) {
    p.delay = number(fields, "Delay");
    p.delay_low = number(fields, "DelayLow");
    p.delay_range = flag(fields, "bUseDelayRange");
    p.lod_method = byte(fields, "LODMethod");
    p.lod_interval = number(fields, "LODDistanceCheckTime", .25f);
    p.update_mode = byte(fields, "SystemUpdateMode");
    p.update_delta = number(fields, "UpdateTime_Delta");
    p.warmup_rate = number(fields, "WarmupTickRate");
}

float curve_eval(const std::vector<CurvePoint>& points, float in) {
    const size_t n = points.size();
    if (!n) return 0;
    if (n < 2 || in <= points[0].in) return points[0].out;
    if (in >= points[n - 1].in) return points[n - 1].out;
    size_t i = 1;
    while (i < n && !(in < points[i].in)) ++i;
    const CurvePoint& p0 = points[i - 1];
    const CurvePoint& p1 = points[i];
    const float diff = p1.in - p0.in;
    constexpr uint8_t kConstant = 2, kLinear = 0;
    if (!(diff > 0) || p0.mode == kConstant) return p0.out;
    const float alpha = (in - p0.in) / diff;
    if (p0.mode == kLinear) return lerp(p0.out, p1.out, alpha);
    const float a2 = alpha * alpha, a3 = a2 * alpha;
    return ((2 * a3) - (3 * a2) + 1) * p0.out + (a3 - (2 * a2) + alpha) * (p0.leave * diff) +
           (a3 - a2) * (p1.arrive * diff) + ((-2 * a3) + (3 * a2)) * p1.out;
}

} // namespace

float Random::draw() {
    seed = seed * 196314165u + 907633515u;
    const uint32_t bits = 0x3f800000u | (seed & 0x007fffffu);
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value - 1.f;
}

bool Parameters::scalar(Name name, float* out) const {
    if (!component || name.none()) return false;
    const auto list = apt::property(component, "InstanceParameters");
    for (int i = 0; i < list.array().num; ++i) {
        const auto entry = list.element(i);
        if (entry.field("Name").as<Name>(PropKind::Name) != name) continue;
        if (entry.field("ParamType").as<uint8_t>(PropKind::Byte) != 1) continue;
        *out = entry.field("Scalar").as<float>(PropKind::Float);
        return true;
    }
    return false;
}

bool Parameters::scalar(const std::string& key, float* out) const {
    if (!visual || key.empty() || key == "none") return false;
    for (const auto& p : *visual) {
        if (p.type != 1 || p.key != key) continue;
        *out = p.scalar;
        return true;
    }
    return false;
}

bool Distribution::draws() const {
    switch (source) {
    case Source::Uniform: return true;
    case Source::Table: return op == 2 || op == 3;
    default: return false;
    }
}

Vec3 Distribution::value(float time, Random& rng, const Parameters& params) const {
    const unsigned dimension = vector ? 3 : 1;
    switch (source) {
    case Source::Missing: return {};
    case Source::Constant: return a;
    case Source::Uniform: {
        // Max + (Min - Max) * r per component, one draw each.
        const float* lo = &a.x; const float* hi = &b.x;
        float out[3]{};
        for (unsigned i = 0; i < dimension; ++i) out[i] = hi[i] + (lo[i] - hi[i]) * rng.draw();
        return {out[0], out[1], out[2]};
    }
    case Source::ConstantCurve:
        return {curve_eval(curve[0], time), vector ? curve_eval(curve[1], time) : 0.f,
                vector ? curve_eval(curve[2], time) : 0.f};
    case Source::Parameter: {
        float input = 0;
        const bool found = parameter_key.empty() ? params.scalar(parameter, &input)
                                                  : params.scalar(parameter_key, &input);
        if (!found) input = a.x;
        if (parameter_mode == 2) return {input, 0, 0};
        if (parameter_mode == 1) input = std::fabs(input);
        const float gradient = input_max <= input_min ? 0.f :
            (output_max - output_min) / (input_max - input_min);
        const float clamped = std::min(std::max(input, input_min), input_max);
        return {output_min + (clamped - input_min) * gradient, 0, 0};
    }
    case Source::Table: break;
    }
    // FRawDistribution: draws happen before the entry lookup.
    float r[3]{};
    if (op == 2) for (unsigned i = 0; i < dimension; ++i) r[i] = rng.draw();
    if (op == 3) r[0] = rng.draw();
    float t = (time - start_time) * time_scale;
    t = std::max(t, 0.f);
    const uint32_t index = t < 4294967040.f ? uint32_t(t) : 0xffffff00u;
    const uint32_t limit = uint32_t(lookup.size()) - chunk;
    uint64_t first = uint64_t(index) * chunk + 2;
    uint64_t second = first + chunk;
    first = std::min<uint64_t>(first, limit);
    second = std::min<uint64_t>(second, limit);
    const float alpha = t - std::floor(t);
    const float* e1 = lookup.data() + first;
    const float* e2 = lookup.data() + second;
    float out[3]{};
    if (visual_table && vector && op == 2) {
        auto lock = [](float v[3], unsigned mode) {
            if (mode == 1 || mode == 4) v[1] = v[0];
            if (mode == 2 || mode == 4) v[2] = v[0];
            if (mode == 3) v[2] = v[1];
        };
        float a[3], b[3];
        for (unsigned i = 0; i < 3; ++i) {
            a[i] = lerp(e1[i],e2[i],alpha);
            b[i] = lerp(e1[i+3],e2[i+3],alpha);
        }
        if (type & 0x80) {
            lock(a,type&7);
            lock(b,(type>>3)&7);
        }
        for (unsigned i = 0; i < 3; ++i) out[i] = lerp(a[i],b[i],r[i]);
        if (!(type & 0x80)) lock(out,type&7);
        return {out[0],out[1],out[2]};
    }
    if (op == 2) {
        for (unsigned i = 0; i < dimension; ++i) {
            const float v1 = lerp(e1[i], e2[i], alpha);
            const float v2 = lerp(e1[i + dimension], e2[i + dimension], alpha);
            out[i] = v1 + (v2 - v1) * r[i];
        }
    } else {
        const unsigned base = op == 3 && r[0] > .5f ? dimension : 0;
        for (unsigned i = 0; i < dimension; ++i) out[i] = lerp(e1[base + i], e2[base + i], alpha);
    }
    return {out[0], out[1], out[2]};
}

float Distribution::scalar(float time, Random& rng, const Parameters& params) const {
    return value(time, rng, params).x;
}

bool Lod::spatial() const {
    if (trail.render_as_blade) return true;
    for (const Module& m : modules)
        if (m.kind == Kind::KillHeight || m.kind == Kind::KillBox || m.kind == Kind::Sibling || m.kind == Kind::Collision)
            return true;
    return false;
}

size_t Program::lod_count() const {
    size_t count = 0;
    for (const Slot& s : slots) count = std::max(count, s.lods.size());
    return count;
}

VisualMaterial visual_material(const apt::Image& image, uint32_t id, bool anim_trail) {
    VisualMaterial result;
    Reader m = image.record(apt::Materials, id);
    Reader asset = image.record(apt::Assets, m.u32());
    const auto owner = image.string(asset.u32());
    const auto export_id = asset.u32();
    if (owner.empty() || !export_id) return result;
    result.key = owner + "/" + std::to_string(export_id);
    m.u32();  // base material
    const uint32_t flags = m.u32();
    m.u32();  // cook diagnostic
    const uint32_t count = m.u32();
    result.distortion = (flags & (1u << 17)) != 0;
    switch (flags & 255u) {
    case 3: result.blend = VisualBlend::Additive; break;
    case 4: case 5: result.blend = VisualBlend::Modulate; break;
    default: break;
    }
    // The cook ranks tagged SubUV/MIC bindings ahead of resource fallbacks.
    for (uint32_t i = 0; i < count && m.remaining() >= 4; ++i) {
        Reader tex = image.record(apt::Textures, m.u32());
        Reader source = image.record(apt::Assets, tex.u32());
        const auto package = image.string(source.u32());
        const auto texture = source.u32();
        if (package.empty() || !texture) continue;
        const std::string texture_path = package + "/" + std::to_string(texture) + ".vtex";
        if (result.texture.empty()) result.texture = texture_path;
        if (!anim_trail || !result.distortion) break;
        // The blade BG layer has authored distortion plus a dedicated light
        // mask. Use the light mask as a faint additive pass on Vita.
        if (image.string(source.u32()).find("Trail_BGLight") != std::string::npos) {
            result.texture = texture_path;
            break;
        }
    }
    if (anim_trail && result.distortion) {
        result.distortion = false;
        result.blend = VisualBlend::Additive;
    }
    return result;
}

GeometryUv geometry_uv(float u, float v) {
    // Each vertex picks its own cell. Corner bits preserve the inclusive
    // top and right texture boundaries in the existing atlas shader.
    auto edge = [](float uv) {
        return unsigned(std::round(std::clamp(uv,0.f,1.f)*geometry_uv_grid));
    };
    const unsigned x = edge(u), y = edge(v);
    return {uint8_t(std::min(x,geometry_uv_grid-1)+geometry_uv_grid*std::min(y,geometry_uv_grid-1)),
            uint8_t(unsigned(x == geometry_uv_grid)+2*unsigned(y == geometry_uv_grid))};
}

Program decode(const apt::Image& image, uint32_t template_id, bool visual) {
    Program p;
    Reader r = image.record(apt::Templates, template_id);
    r.u32();
    p.path = image.string(r.u32());
    p.warmup = r.f32();
    p.completion = apt::Completion(r.u32());
    p.deadline = r.f32();
    template_fields(p, Cooked{&image, {}, r.u32()});
    const uint32_t distances = r.u32();
    for (uint32_t i = 0; i < distances && r.ok(); ++i) p.distances.push_back(r.f32());
    const uint32_t slots = r.u32();
    if (!r.ok() || slots > r.remaining() / 4) return p;
    p.slots.resize(slots);
    for (Slot& slot : p.slots) {
        Reader s = image.record(apt::Slots, r.u32());
        s.u32();
        if (!s.ok() || s.u32()) continue;  // cooked-out keeps the ordinal, null instance
        const std::string name = image.string(s.u32());
        if (visual) slot.visual_name = NameTable::lower(name);
        else slot.name = names().make(name);
        s.u32();
        const uint32_t lods = s.u32();
        if (!s.ok() || lods > s.remaining() / 4) continue;
        slot.present = true;
        slot.lods.resize(lods);
        for (Lod& lod : slot.lods) {
            const uint32_t id = s.u32();
            Reader l = image.record(apt::Lods, id);
            lod.enabled = (l.u32() & (1u << 16)) != 0;
            auto op = [&](uint32_t operation) {
                Reader o = image.record(apt::Operations, operation);
                if (!operation || !o.ok()) return std::pair{std::string(), Cooked{&image, {}}};
                return std::pair{image.string(o.u32()), Cooked{&image, {}, o.u32()}};
            };
            if (visual) lod.visual = std::make_shared<VisualLod>();
            const auto req = op(l.u32());
            required(lod, req.second);
            const auto spn = op(l.u32());
            if (!spn.first.empty()) spawn(lod, spn.second);
            type_data(lod, op(l.u32()).first);
            const uint32_t material = l.u32();
            l.u32(); // mesh asset reference
            if (visual) {
                lod.visual->material = visual_material(image,material,lod.anim_trail);
                if (lod.mesh) {
                    const auto triangles = image.mesh_triangles(id);
                    lod.visual->mesh_triangles.reserve(triangles.size());
                    for (const auto& v : triangles)
                        lod.visual->mesh_triangles.push_back({{v.position[0],v.position[1],v.position[2]},
                                                              geometry_uv(v.u,v.v)});
                }
            }
            image.trail2(id, &lod.trail);
            const uint32_t count = l.u32();
            for (uint32_t i = 0; i < count && l.ok(); ++i) {
                const auto [type, fields] = op(l.u32());
                if (!visual || lod.visual->sprite || lod.mesh || lod.anim_trail ||
                    lod.trail.render_as_blade) module(lod, type, fields, visual);
            }
            finish_modules(lod, visual);
        }
    }
    r.u32();
    p.diagnostic = image.string(r.u32());
    return p;
}

Decoder::Decoder(const Object* system, bool visual) : system_(system), visual_(visual) {
    program_.path = system ? system->path() : std::string();
    template_fields(program_, ObjectFields{system});
    program_.warmup = number(ObjectFields{system}, "WarmupTime");
    Reflected{apt::property(system, "LODDistances")}.each([&](const Reflected& entry) {
        program_.distances.push_back(entry.as<float>(PropKind::Float));
    });
}

bool Decoder::step() {
    const Reflected emitters{apt::property(system_, "Emitters")};
    if (next_ < emitters.array().num) emitter(emitters.element(next_++).object());
    if (next_ < emitters.array().num) return false;
    // Without the cook, the object graph gives only the two distinctions the
    // interpreter acts on: spatial dependencies and an unresolved rate.
    program_.completion = full_ ? apt::Completion::FullScalar :
        unknown_ ? apt::Completion::Unclassified : apt::Completion::LifetimeScalar;
    program_.diagnostic = why_;
    return true;
}

void Decoder::emitter(const Object* emitter) {
    auto& slot = program_.slots.emplace_back();
    if (!emitter || !emitter->props || flag(ObjectFields{emitter}, "bCookedOut")) return;
    slot.present = true;
    const Name name = apt::property(emitter, "EmitterName").as<Name>(PropKind::Name);
    if (visual_) slot.visual_name = NameTable::lower(names().str(name));
    else slot.name = name;
    Reflected{apt::property(emitter, "LODLevels")}.each([&](const Reflected& item) {
        const auto* level = item.object();
        auto& lod = slot.lods.emplace_back();
        if (!level || !level->props) return;
        lod.enabled = flag(ObjectFields{level}, "bEnabled", true);
        if (visual_) lod.visual = std::make_shared<VisualLod>();
        required(lod, ObjectFields{apt::property(level, "RequiredModule").object()});
        if (const Object* s = apt::property(level, "SpawnModule").object()) spawn(lod, ObjectFields{s});
        const Object* type = apt::property(level, "TypeDataModule").object();
        type_data(lod, apt::type_name(type));
        if (apt::is_a(type, "ParticleModuleTypeDataTrail2")) {
            ObjectFields t{type};
            lod.trail.render_as_blade = flag(t, "RenderAsTrailOfBlade");
            lod.trail.use_min_particle_distance = flag(t, "bUseMinParticleDistanceForTessellation");
            lod.trail.loop_spawn = flag(t, visual_ ? "bUseLoopSpawn" : "bLoopSpawn");
            if (visual_) {
                auto point = apt::property(type, "LocalBasePoints");
                if (point.data && point.property->array_dim == 2) {
                    for (auto& edge : lod.trail.local_base_points) {
                        edge = {point.field("X").as<float>(PropKind::Float),
                                point.field("Y").as<float>(PropKind::Float),
                                point.field("Z").as<float>(PropKind::Float)};
                        point.data += prop_element_stride(point.property);
                    }
                }
            }
            lod.trail.min_particle_distance = number(t, "MinParticleDistance");
            lod.trail.min_tessellation_distance = number(t, "MinTessellationDistance");
            lod.trail.max_trails = uint32_t(integer(t, "MaxTrailCount", 1));
            lod.trail.max_particles_per_trail = uint32_t(integer(t, "MaxParticleInTrailCount", 100));
            full_ = true;
        }
        Reflected{apt::property(level, "Modules")}.each([&](const Reflected& m) {
            const auto* object = m.object();
            if (!visual_ || lod.visual->sprite || lod.mesh || lod.anim_trail || lod.trail.render_as_blade)
                module(lod, apt::type_name(object), ObjectFields{object}, visual_);
        });
        finish_modules(lod, visual_);
        lod.modules.shrink_to_fit();  // a template stays for the whole chapter part, and a module is 700 bytes on a PC
        lod.bursts.shrink_to_fit();
        if (lod.spatial()) full_ = true;
        if (lod.enabled && lod.has_spawn && !lod.anim_trail && !lod.rate.valid()) {
            unknown_ = true;
            if (why_.empty()) why_ = "slot " + std::to_string(program_.slots.size() - 1) + " LOD " +
                std::to_string(slot.lods.size() - 1) + ": ParticleModuleSpawn.Rate";
        }
    });
}

Program decode(const Object* system, bool visual) {
    Decoder decoder(system, visual);
    while (!decoder.step()) {}
    return decoder.take();
}

} // namespace amr::particles
