#include "character_light.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "me_trace.h"
#include "particle_source.h"
#include "props.h"
#include "world.h"

namespace amr {
namespace {
constexpr float kPi = 3.14159265358979f;
// 0x00ff11e0: movers, the level, what casts a shadow, and stop at the first hit. People are left out: the PC meets them
// too, but here a guard beside another would switch his lamp off by the size of a whole box.
constexpr uint32_t kRay = 0x2396;
constexpr float kFarLight = 100000.f;  // TraceDistance

float linear(uint8_t code) {
    static const auto table = [] {
        std::array<float, 256> t;
        for (int i = 0; i < 256; ++i) {
            const float u = i / 255.f;
            t[i] = u <= .04045f ? u / 12.92f : std::pow((u + .055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table[code];
}

float luminance(const float c[3]) { return c[0]*.3f + c[1]*.59f + c[2]*.11f; }

// Times the share that each order keeps on a wall: 1, 2/3, 1/4 of the plain basis (times pi).
struct Basis { float y[9]; };
Basis basis(const Vec3& d) {
    return {{.282095f, .488603f*d.x, .488603f*d.y, .488603f*d.z, 1.092548f*d.x*d.y, 1.092548f*d.y*d.z,
             .315392f*(3*d.z*d.z-1), 1.092548f*d.x*d.z, .546274f*(d.x*d.x-d.y*d.y)}};
}
constexpr float kWall[9] = {kPi, 2*kPi/3, 2*kPi/3, 2*kPi/3, kPi/4, kPi/4, kPi/4, kPi/4, kPi/4};

uint32_t channels(const Object* component, bool light) {
    const auto* p = component && component->cls && component->props ? apt::find_property(component->cls, "LightingChannels")
                                                                    : nullptr;
    if (!p || p->pk != PropKind::Struct || !p->ref) return 0;
    const auto* type = static_cast<const Struct*>(p->ref);
    const auto bit = [&](const char* name) {
        const auto* b = apt::find_property(type, name);
        return b && b->pk == PropKind::Bool ? uint32_t(b->bool_mask) : 0u;
    };
    uint32_t bits = 0;
    std::memcpy(&bits, component->props + p->offset, std::min<size_t>(4, size_t(p->elem_size)));
    const uint32_t dynamic = bit("Dynamic"), composite = bit("CompositeDynamic");
    // 0x00d321a0: a mesh that names no channel gets one when it is attached, and people move.
    if (!light && !(bits & bit("bInitialized"))) return (bits & ~composite) | dynamic;
    bits &= ~bit("bInitialized");
    // 0x00ff1490: a lamp meets an environment by CompositeDynamic, never by Dynamic.
    if (light) return (bits & ~(dynamic | composite)) | (bits & composite ? dynamic : 0);
    return bits & ~composite;
}

float dot(const Vec3& a, const Vec3& b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
}  // namespace

void LightSphere::lamp(const Vec3& d, const float color[3], float gain) {
    const auto b = basis(d);
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 9; ++i) c[k][i] += color[k]*gain*b.y[i];
}

void LightSphere::sky(const float upper[3], const float lower[3]) {
    // On a wall: upper*(.5+.5 n.z) + lower*(.5-.5 n.z).
    for (int k = 0; k < 3; ++k) {
        c[k][0] += (upper[k] + lower[k])*.5f/(kWall[0]*.282095f);
        c[k][3] += (upper[k] - lower[k])*.5f/(kWall[3]*.488603f);
    }
}

void LightSphere::bounce(float share) {
    if (share <= 0) return;
    LightSphere back;
    for (int i = 0; i < 9; ++i) {
        const float one[3] = {c[0][i], c[1][i], c[2][i]}, grey = luminance(one);
        for (int k = 0; k < 3; ++k) back.c[k][i] = share*(2*one[k] - grey)*(i ? -1.f : 1.f);
    }
    add(back);
}

void LightSphere::add(const LightSphere& o) {
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 9; ++i) c[k][i] += o.c[k][i];
}

void LightSphere::towards(const LightSphere& o, float a) {
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 9; ++i) c[k][i] += (o.c[k][i] - c[k][i])*a;
}

void LightSphere::value(const Vec3& n, float out[3]) const {
    const auto b = basis(n);
    for (int k = 0; k < 3; ++k) {
        out[k] = 0;
        for (int i = 0; i < 9; ++i) out[k] += c[k][i]*b.y[i]*kWall[i];
    }
}

LightSphere::Lamp LightSphere::main_lamp(LightSphere* rest) const {
    Lamp lamp;
    float axis[3];
    for (int i = 0; i < 3; ++i) {
        const float one[3] = {c[0][i+1], c[1][i+1], c[2][i+1]};
        axis[i] = luminance(one);
    }
    const float length = std::sqrt(axis[0]*axis[0] + axis[1]*axis[1] + axis[2]*axis[2]);
    if (length > 1e-6f) lamp.towards = {axis[0]/length, axis[1]/length, axis[2]/length};
    const auto b = basis(lamp.towards);
    float norm = 0;
    for (float y : b.y) norm += y*y;
    for (int k = 0; k < 3; ++k) {
        float sum = 0;
        for (int i = 0; i < 9; ++i) sum += c[k][i]*b.y[i];
        lamp.color[k] = std::max(0.f, sum/norm);
    }
    if (rest) {
        *rest = *this;
        rest->lamp(lamp.towards, lamp.color, -1);
    }
    return lamp;
}

CharacterShade character_shade(const LightSphere& light) {
    LightSphere rest;
    const auto lamp = light.main_lamp(&rest);
    CharacterShade out;
    out.direction = lamp.towards;
    // The rest is mean + slope x along the lamp. The nearest a + b max(0, x) over a sphere has b = 1.6 slope.
    for (int k = 0; k < 3; ++k) {
        const float slope = (rest.c[k][1]*lamp.towards.x + rest.c[k][2]*lamp.towards.y + rest.c[k][3]*lamp.towards.z)*
                            .488603f*kWall[1];
        const float more = std::max(1.6f*slope, -lamp.color[k]);
        out.lamp[k] = lamp.color[k] + more;
        out.ambient[k] = std::max(0.f, rest.c[k][0]*.282095f*kWall[0] - more/4);
    }
    return out;
}

// Where a class of light components keeps what the game can change.
struct CharacterLights::Fields {
    const Class* cls;
    const Property *enabled, *brightness, *color, *lower_brightness, *lower_color, *radius, *falloff;
    static void read(const Property* color, const Property* brightness, const uint8_t* props, float out[3]) {
        float gain = 0;
        uint8_t code[4]{};  // B, G, R, A
        if (color && brightness) {
            std::memcpy(&gain, props + brightness->offset, 4);
            std::memcpy(code, props + color->offset, 4);
        }
        for (int k = 0; k < 3; ++k) out[k] = linear(code[2-k])*gain;
    }
};

CharacterLights::CharacterLights() = default;
CharacterLights::~CharacterLights() = default;

const CharacterLights::Fields& CharacterLights::fields(World& w, const Class* cls) {
    (void)w;
    for (const auto& f : fields_) if (f.cls == cls) return f;
    const auto find = [&](const char* name) { return apt::find_property(cls, name); };
    fields_.push_back({cls, find("bEnabled"), find("Brightness"), find("LightColor"), find("LowerBrightness"), find("LowerColor"),
                       find("Radius"), find("FalloffExponent")});
    return fields_.back();
}

void CharacterLights::place(World& w, Light& l) {
    l.at = w.get_vec(l.actor, "Location");
    const auto rot = w.get_rot(l.actor, "Rotation");
    float axis[3];
    rot_to_vector(rot.pitch, rot.yaw, axis);
    l.direction = {axis[0], axis[1], axis[2]};
}

void CharacterLights::reach(World& w, Light& l) {
    const auto& f = fields(w, l.component->cls);
    if (f.radius) std::memcpy(&l.radius, l.component->props + f.radius->offset, 4);
    if (f.falloff) std::memcpy(&l.falloff, l.component->props + f.falloff->offset, 4);
}

void CharacterLights::actor_listed(World& w, Object* actor) {
    if (!ready_ || !actor || !actor->props || !apt::is_a(actor, "Light")) return;
    Object* c = w.get_object(actor, "LightComponent");
    if (!c || !c->props) return;
    Light l;
    using Kind = Light::Kind;
    if (apt::is_a(c, "SkyLightComponent")) l.kind = Kind::Sky;
    else if (apt::is_a(c, "DirectionalLightComponent")) l.kind = Kind::Directional;
    else if (apt::is_a(c, "SpotLightComponent")) l.kind = Kind::Spot;
    else if (!apt::is_a(c, "PointLightComponent")) return;
    l.actor = actor;
    l.component = c;
    l.channels = channels(c, true);
    if (!l.channels) return;
    // 0x00ed9210: a lamp that stands is in the list that is read about three times a second.
    const bool fixed = w.get_bool(actor, "bStatic") || (w.get_bool(actor, "bNoDelete") && !w.get_bool(actor, "bMovable"));
    l.dynamic = !fixed && l.kind != Kind::Sky;
    if (l.kind == Kind::Sky && !w.get_bool(actor, "bStatic")) l.dynamic = true;
    l.shadows = l.kind != Kind::Sky && w.get_bool(c, "CastShadows") && w.get_bool(c, "CastStaticShadows");
    l.changes = !w.get_bool(actor, "bStatic");
    reach(w, l);
    const float outer = std::clamp(w.get_float(c, "OuterConeAngle"), 0.f, 89.f);
    const float inner = std::clamp(w.get_float(c, "InnerConeAngle"), 0.f, outer);
    l.outer = std::cos(outer*kPi/180);
    l.inner = std::cos(inner*kPi/180);
    place(w, l);
    lights_.push_back(l);
}

void CharacterLights::actor_unlisted(const Object* actor) {
    if (!apt::is_a(actor, "Light")) return;
    lights_.erase(std::remove_if(lights_.begin(), lights_.end(), [&](const Light& l) { return l.actor == actor; }),
                  lights_.end());
}

void CharacterLights::remove(const ObjectSet& removed) {
    lights_.erase(std::remove_if(lights_.begin(), lights_.end(),
                                 [&](const Light& l) { return removed.count(l.actor) || removed.count(l.component); }),
                  lights_.end());
    states_.erase(std::remove_if(states_.begin(), states_.end(),
                                 [&](const State& s) { return removed.count(const_cast<Object*>(s.key)); }), states_.end());
    fields_.clear();
}

void CharacterLights::reset() {
    ready_ = false;
    lights_.clear();
    states_.clear();
    fields_.clear();
}

void CharacterLights::scan(World& w) {
    lights_.clear();
    ready_ = true;
    for (Object* a : w.actors()) if (w.is_live(a)) actor_listed(w, a);
}

CharacterLights::Settings CharacterLights::settings(World& w, Object* mesh) {
    Settings s;
    s.channels = channels(mesh, false);
    if (Object* e = mesh ? w.get_object(mesh, "LightEnvironment") : nullptr) {
        s.interval = w.get_float(e, "MinTimeBetweenFullUpdates");
        s.bounce = w.get_float(e, "BouncedLightingIntensity");
    }
    return s;
}

LightSphere CharacterLights::sum(World& w, const Object* source, const Vec3& at, const Settings& s, bool dynamic,
                                 std::vector<Part>* parts) {
    LightSphere out;
    ++counts.sums;
    for (auto& l : lights_) {
        if (l.dynamic != dynamic || !(l.channels & s.channels)) continue;
        if (l.dynamic) place(w, l);
        if (l.changes) reach(w, l);
        float gain = 1;
        Vec3 from{0, 0, 1}, end;
        if (l.kind == Light::Kind::Directional) {
            from = {-l.direction.x, -l.direction.y, -l.direction.z};
            end = {at.x + from.x*kFarLight, at.y + from.y*kFarLight, at.z + from.z*kFarLight};
        } else if (l.kind != Light::Kind::Sky) {
            const Vec3 d{l.at.x-at.x, l.at.y-at.y, l.at.z-at.z};
            const float square = dot(d, d);
            if (square >= l.radius*l.radius) continue;
            const float length = std::sqrt(square);
            if (length > 0) from = {d.x/length, d.y/length, d.z/length};
            if (l.kind == Light::Kind::Spot) {
                const float k = std::clamp((-dot(from, l.direction)-l.outer)/std::max(1e-4f, l.inner-l.outer), 0.f, 1.f);
                if (k <= 0) continue;
                gain = k*k;
            }
            gain *= std::pow(1-square/(l.radius*l.radius), l.falloff);
            end = l.at;
        }
        ++counts.near;
        const auto& f = fields(w, l.component->cls);
        const uint8_t* props = l.component->props;
        if (!f.enabled || !bool_get(f.enabled, props + f.enabled->offset)) continue;
        float color[3], lower[3]{};
        Fields::read(f.color, f.brightness, props, color);
        if (l.kind == Light::Kind::Sky) {
            Fields::read(f.lower_color, f.lower_brightness, props, lower);
            out.sky(color, lower);
        } else {
            if ((color[0]+color[1]+color[2])*gain <= 0) continue;
            if (l.shadows) {
                ++counts.rays;
                if (me_trace::world_blocks(const_cast<Object*>(source), at, end, kRay, RayPurpose::Light)) continue;
            }
            for (float& x : color) x *= gain;
            out.lamp(from, color);
        }
        if (parts) parts->push_back({&l, from, {color[0], color[1], color[2]}, {lower[0], lower[1], lower[2]}});
    }
    out.bounce(s.bounce);
    return out;
}

const LightSphere& CharacterLights::sample(World& w, const Object* key, const Vec3& at, const Settings& s, double now) {
    if (!ready_) scan(w);
    auto it = std::find_if(states_.begin(), states_.end(), [&](const State& x) { return x.key == key; });
    const bool first = it == states_.end();
    if (first) {
        states_.push_back({});
        it = states_.end() - 1;
        it->key = key;
    }
    auto& state = *it;
    if (first || now - state.last > state.interval) {
        // 0x00ff5b40: the time to the next sum is spread by a fifth to either side, so that people do not ask together.
        state.draws = state.draws*1664525u + 1013904223u + (first ? uint32_t(states_.size())*7919u : 0u);
        state.interval = s.interval*(.8f + .4f*float(state.draws >> 8)/float(1 << 24));
        state.last = now;
        state.next = sum(w, key, at, s, false);
        if (first) state.current = state.next;
    }
    if (!first) {
        // 0x00ff29d0: in a straight line, so that it arrives when the next sum is due.
        const double left = std::max(state.last + state.interval - now, 1e-5);
        state.current.towards(state.next, float(std::clamp((now - state.before)/left, 0., 1.)));
    }
    state.before = now;
    state.shown = state.current;
    bool rides = false;
    for (const auto& l : lights_) rides |= l.dynamic;
    if (rides) state.shown.add(sum(w, key, at, s, true));
    return state.shown;
}

void CharacterLights::forget(double since) {
    states_.erase(std::remove_if(states_.begin(), states_.end(), [&](const State& s) { return s.before < since; }),
                  states_.end());
}

}  // namespace amr
