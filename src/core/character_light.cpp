#include "character_light.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "actor_collision.h"
#include "movement.h"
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
// The pieces of a ray end here: the sun is far, and a whole ray to it took .3 ms of a tick. What is in the way is mostly near.
constexpr float kPieces[] = {1500.f, 6000.f, 24000.f};
// In one tick, over everybody: pieces of rays for the lamps that stand, and as many for those that ride.
constexpr int kRays = 1;
// The PC does not sum again for somebody who has not moved. Here his rays keep, but a door may have opened.
constexpr float kStep = 10.f;
constexpr double kStanding = 2., kRiding = .3, kRidingAtMost = 1.;
// A thing out of the picture keeps its light so long: when it comes back, it needs no whole sum at once. If it is asked for
// again after more than kGone and has moved further than kMoved, it is as new.
constexpr double kKept = 60., kGone = 1.;
constexpr float kMoved = 200.f;
constexpr size_t kStates = 64;

// As me_trace::world_blocks, but each lamp of each person remembers what was in the way last.
bool in_the_way(const Object* source, const Object* lamp, const Vec3& at, const Vec3& end) {
    auto* geometry = collision_world();
    if (!geometry) return false;
    auto* body = const_cast<Object*>(source);
    ActorLineTrace policy{body, ActorTraceTargets::World};
    policy.flags = kRay;
    auto query = policy.geometry_query();
    const auto filter = blocking_volume_trace_filter(body, kRay);
    query.filter = &filter;
    const auto memory = reinterpret_cast<uintptr_t>(source)*31 + reinterpret_cast<uintptr_t>(lamp);
    return geometry->ray_blocked(at, end, &query, reinterpret_cast<const Object*>(memory), RayPurpose::Light);
}

int pieces(float length) {
    int n = 1;
    for (float end : kPieces) n += length > end;
    return n;
}

// Piece `i` of the ray, 0 at the body.
bool piece_in_the_way(const Object* source, const Object* lamp, const Vec3& at, const Vec3& end, float length, int i, int of) {
    const auto along = [&](float d) {
        const float t = d/length;
        return Vec3{at.x + (end.x-at.x)*t, at.y + (end.y-at.y)*t, at.z + (end.z-at.z)*t};
    };
    return in_the_way(source, lamp, i ? along(kPieces[i-1]) : at, i+1 < of ? along(kPieces[i]) : end);
}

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

// The masks of LightingChannelContainer, read once: the struct is the same in every class of components.
struct Channels {
    uint32_t bits = 0, dynamic = 0, composite = 0, initialized = 0;
    explicit Channels(const Object* component) {
        const auto* p = component && component->cls && component->props
            ? apt::find_property(component->cls, "LightingChannels") : nullptr;
        if (!p || p->pk != PropKind::Struct || !p->ref) return;
        const auto* type = static_cast<const Struct*>(p->ref);
        const auto bit = [&](const char* name) {
            const auto* b = apt::find_property(type, name);
            return b && b->pk == PropKind::Bool ? uint32_t(b->bool_mask) : 0u;
        };
        std::memcpy(&bits, component->props + p->offset, std::min<size_t>(4, size_t(p->elem_size)));
        dynamic = bit("Dynamic");
        composite = bit("CompositeDynamic");
        initialized = bit("bInitialized");
    }
    // 0x00d321a0: a mesh that names no channel gets one when it is attached, and people move.
    uint32_t mesh() const { return ((bits & initialized ? bits : bits | dynamic) & ~(composite | initialized)); }
    // 0x00ff1490: a lamp meets an environment by CompositeDynamic, never by Dynamic.
    uint32_t environment() const {
        return (bits & ~(dynamic | composite | initialized)) | (bits & composite ? dynamic : 0);
    }
    uint32_t plain() const { return bits & ~(composite | initialized); }
};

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

void LightSphere::glow(const float color[3]) {
    for (int k = 0; k < 3; ++k) c[k][0] += color[k]/(kWall[0]*.282095f);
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

CharacterShade character_shade(LightSphere light, float bounce, const float glow[3]) {
    light.bounce(bounce);
    light.glow(glow);  // 0x00ff52fb: after the bounce
    return character_shade(light);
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

const CharacterLights::Fields& CharacterLights::fields(const Class* cls) {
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

void CharacterLights::reach(Light& l) {
    const auto& f = fields(l.component->cls);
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
    const Channels names(c);
    l.channels = names.environment();
    l.plain = names.plain();
    if (!l.channels && !l.plain) return;
    // 0x00ed9210: a lamp that stands is in the list that is read about three times a second.
    // 0x00eda560: a lamp that is itself lit, or that must stay dynamic, is not in it.
    const bool fixed = (w.get_bool(actor, "bStatic") || (w.get_bool(actor, "bNoDelete") && !w.get_bool(actor, "bMovable"))) &&
                       !w.get_bool(c, "bForceDynamicLight") && !w.get_object(c, "LightEnvironment");
    l.dynamic = !fixed && l.kind != Kind::Sky;
    if (l.kind == Kind::Sky && !w.get_bool(actor, "bStatic")) l.dynamic = true;
    l.shadows = l.kind != Kind::Sky && w.get_bool(c, "CastShadows") && w.get_bool(c, "CastStaticShadows");
    l.changes = l.dynamic || !w.get_bool(actor, "bStatic");
    reach(l);
    const float outer = std::clamp(w.get_float(c, "OuterConeAngle"), 0.f, 89.f);
    const float inner = std::clamp(w.get_float(c, "InnerConeAngle"), 0.f, outer);
    l.outer = std::cos(outer*kPi/180);
    l.inner = std::cos(inner*kPi/180);
    place(w, l);
    (l.dynamic ? riding_ : standing_).push_back(uint32_t(lights_.size()));
    lights_.push_back(l);
}

void CharacterLights::actor_unlisted(const Object* actor) {
    states_.erase(std::remove_if(states_.begin(), states_.end(), [&](const State& s) { return s.key == actor; }), states_.end());
    if (!apt::is_a(actor, "Light")) return;
    lights_.erase(std::remove_if(lights_.begin(), lights_.end(), [&](const Light& l) { return l.actor == actor; }),
                  lights_.end());
    again();
}

void CharacterLights::again() {
    standing_.clear();
    riding_.clear();
    for (size_t i = 0; i < lights_.size(); ++i) (lights_[i].dynamic ? riding_ : standing_).push_back(uint32_t(i));
    for (auto& s : states_) {  // the places in the list have changed
        s.building = false;
        s.answers.clear();
    }
}

void CharacterLights::remove(const ObjectSet& removed) {
    lights_.erase(std::remove_if(lights_.begin(), lights_.end(),
                                 [&](const Light& l) { return removed.count(l.actor) || removed.count(l.component); }),
                  lights_.end());
    states_.erase(std::remove_if(states_.begin(), states_.end(),
                                 [&](const State& s) { return removed.count(const_cast<Object*>(s.key)); }), states_.end());
    fields_.clear();
    again();
}

void CharacterLights::reset() {
    ready_ = false;
    lights_.clear();
    states_.clear();
    fields_.clear();
    again();
}

void CharacterLights::scan(World& w) {
    lights_.clear();
    again();
    ready_ = true;
    for (Object* a : w.actors()) if (w.is_live(a)) actor_listed(w, a);
}

CharacterLights::Settings CharacterLights::settings(World& w, Object* mesh) {
    Settings s;
    s.channels = Channels(mesh).mesh();
    Object* e = mesh ? w.get_object(mesh, "LightEnvironment") : nullptr;
    s.environment = e && w.get_bool(e, "bEnabled");
    if (!s.environment) return s;
    s.interval = w.get_float(e, "MinTimeBetweenFullUpdates");
    s.hidden = w.get_float(e, "InvisibleUpdateTime");
    s.bounce = w.get_float(e, "BouncedLightingIntensity");
    if (const auto* p = apt::find_property(e->cls, "AmbientGlow")) std::memcpy(s.glow, e->props + p->offset, sizeof s.glow);
    return s;
}

float CharacterLights::bounce(World& w, Object* mesh) {
    Object* e = mesh ? w.get_object(mesh, "LightEnvironment") : nullptr;
    return e && w.get_bool(e, "bEnabled") ? w.get_float(e, "BouncedLightingIntensity") : 0;
}

bool CharacterLights::gather(World& w, const Object* source, const Vec3& at, const Settings& s, bool dynamic,
                             LightSphere& out, size_t& from_light, int* rays, State* state, std::vector<Part>* parts) {
    const auto& order = dynamic ? riding_ : standing_;
    for (; from_light < order.size(); ++from_light) {
        auto& l = lights_[order[from_light]];
        if (!((s.environment ? l.channels : l.plain) & s.channels)) continue;
        // Once a tick for everybody; a sum out of turn asks again.
        if (l.changes && (!rays || l.read != ticks_)) {
            l.read = ticks_;
            if (l.dynamic) place(w, l);
            reach(l);
        }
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
        const auto& f = fields(l.component->cls);
        const uint8_t* props = l.component->props;
        if (!f.enabled || !bool_get(f.enabled, props + f.enabled->offset)) continue;
        float color[3], lower[3]{};
        Fields::read(f.color, f.brightness, props, color);
        if (l.kind == Light::Kind::Sky) {
            ++counts.near;
            Fields::read(f.lower_color, f.lower_brightness, props, lower);
            out.sky(color, lower);
        } else {
            if ((color[0]+color[1]+color[2])*gain <= 0) continue;
            if (l.shadows) {
                Answer* a = nullptr;
                bool ask = true, whole = true;
                if (state) {
                    for (auto& x : state->answers) if (x.lamp == l.component) a = &x;
                    if (a) {
                        const double age = now_ - a->when;
                        const Vec3 d{at.x-a->at.x, at.y-a->at.y, at.z-a->at.z};
                        ask = age < 0 || (dynamic ? age >= kRiding : age >= kStanding || dot(d, d) > kStep*kStep);
                        if (dynamic && age < kRidingAtMost && rays && *rays <= 0) ask = false;
                    }
                    // A lamp that rides keeps its old answer while the new one is made. The others wait.
                    whole = !rays || (dynamic && (!a || now_ - a->when >= kRidingAtMost));
                    if (ask && !dynamic && rays && *rays <= 0) return false;  // goes on here in the next tick
                    if (!a) a = &state->answers.emplace_back(Answer{l.component, {}, -kKept, false});
                }
                bool dark = a && a->dark;
                if (ask) {
                    const float length = l.kind == Light::Kind::Directional ? kFarLight
                        : std::sqrt((end.x-at.x)*(end.x-at.x) + (end.y-at.y)*(end.y-at.y) + (end.z-at.z)*(end.z-at.z));
                    const int of = pieces(length);
                    int done = whole || !a ? 0 : a->done;
                    const int wall = a && a->wall < of ? a->wall : 0;
                    bool blocked = false, over = false;
                    int piece = 0;
                    while (!blocked && done < of && !over) {
                        ++counts.rays;
                        if (rays) --*rays;
                        piece = done == 0 ? wall : done <= wall ? done-1 : done;
                        blocked = piece_in_the_way(source, l.component, at, end, length, piece, of);
                        ++done;
                        over = !whole && *rays <= 0;
                    }
                    if (blocked || done >= of) {
                        dark = blocked;
                        if (a) *a = {l.component, at, now_, dark, 0, uint8_t(blocked ? piece : wall)};
                    } else {
                        a->done = uint8_t(done);
                        if (!dynamic) return false;
                    }
                }
                if (dark) { ++counts.near; continue; }
            }
            ++counts.near;
            for (float& x : color) x *= gain;
            out.lamp(from, color);
        }
        if (parts) parts->push_back({&l, from, {color[0], color[1], color[2]}, {lower[0], lower[1], lower[2]}});
    }
    return true;
}

LightSphere CharacterLights::sum(World& w, const Object* source, const Vec3& at, const Settings& s, bool dynamic,
                                 std::vector<Part>* parts) {
    if (!ready_) scan(w);
    LightSphere out;
    size_t light = 0;
    gather(w, source, at, s, dynamic, out, light, nullptr, nullptr, parts);
    out.bounce(s.bounce);
    out.glow(s.glow);
    return out;
}

void CharacterLights::start(World& w, State& s, Object* mesh, const Vec3& at) {
    s.settings = settings(w, mesh);
    s.built = {};
    s.light = 0;
    s.building = true;
    s.from = at;
    for (auto& x : s.answers) x.done = 0;  // half a ray from another place
}

void CharacterLights::finish(State& s, double now) {
    ++counts.sums;
    s.building = false;
    s.shown.bounce = s.settings.bounce;
    std::copy_n(s.settings.glow, 3, s.shown.glow);
    // 0x00ff5b40: the time to the next sum is spread by a fifth to either side, so that people do not ask together.
    s.draws = s.draws*1664525u + 1013904223u;
    const float spread = .8f + .4f*float(s.draws >> 8)/float(1 << 24);
    s.next_time = now + spread*(s.visible ? s.settings.interval : s.settings.hidden);
    s.next = s.built;
    if (!s.ready || !s.visible) s.current = s.next;  // nobody sees the step
    s.ready = true;
    s.answers.erase(std::remove_if(s.answers.begin(), s.answers.end(), [&](const Answer& a) { return now - a.when > 2*kStanding; }),
                    s.answers.end());
}

const CharacterLights::Lit* CharacterLights::known(const Object* key) const {
    for (const auto& s : states_) if (s.key == key) return s.ready && s.visible && now_ - s.before <= kGone ? &s.shown : nullptr;
    return nullptr;
}

void CharacterLights::tick(World& w, double now) {
    if (!ready_) scan(w);
    states_.erase(std::remove_if(states_.begin(), states_.end(), [&](const State& s) { return s.before < now - kKept || s.before > now; }),
                  states_.end());
    // One budget for everybody: a sum may take some ticks, and who waits longest goes first.
    ++ticks_;
    now_ = now;
    int rays = kRays;
    std::vector<State*>& due = due_;
    due.clear();
    for (auto& s : states_) if (s.building) due.push_back(&s);
    std::sort(due.begin(), due.end(), [](const State* a, const State* b) { return a->next_time < b->next_time; });
    for (State* s : due) {
        if (!gather(w, s->key, s->from, s->settings, false, s->built, s->light, &rays, s, nullptr)) break;
        finish(*s, now);
    }
    riding_rays_ = kRays;
}

const CharacterLights::Lit& CharacterLights::sample(World& w, const Object* key, Object* mesh, const Vec3& at, double now, bool visible) {
    if (!ready_) scan(w);
    auto it = std::find_if(states_.begin(), states_.end(), [&](const State& x) { return x.key == key; });
    if (it == states_.end()) {
        if (states_.size() >= kStates) {  // who was not asked for longest makes room
            const auto old = std::min_element(states_.begin(), states_.end(), [](const State& a, const State& b) { return a.before < b.before; });
            if (old->before < now) states_.erase(old);
        }
        states_.emplace_back();
        it = states_.end() - 1;
        it->key = key;
        it->draws = uint32_t(states_.size())*7919u;
        it->next_time = it->before = now;
    }
    auto& s = *it;
    if (now - s.before > kGone) {
        s.visible = false;
        const Vec3 d{at.x-s.from.x, at.y-s.from.y, at.z-s.from.z};
        if (dot(d, d) > kMoved*kMoved) s.ready = s.building = false, s.next_time = now;
    }
    // Somebody who comes into the picture waits no longer than people in it.
    if (visible && !s.visible && s.ready) s.next_time = std::min(s.next_time, now + s.settings.interval);
    s.visible = visible;
    if (!s.building && now >= s.next_time) start(w, s, mesh, at);
    if (!visible) { s.before = now; return s.shown; }
    if (!s.ready) {
        // In the picture before the first sum is done: now, whatever it costs.
        ++counts.late;
        gather(w, key, s.from, s.settings, false, s.built, s.light, nullptr, &s, nullptr);
        finish(s, now);
    } else {
        // 0x00ff29d0: in a straight line, so that it arrives when the next sum is due.
        const double left = std::max(s.next_time - s.before, 1e-5);
        s.current.towards(s.next, float(std::clamp((now - s.before)/left, 0., 1.)));
    }
    s.before = now;
    s.shown.direct = s.current;
    size_t light = 0;
    gather(w, key, at, s.settings, true, s.shown.direct, light, &riding_rays_, &s, nullptr);
    return s.shown;
}

}  // namespace amr
