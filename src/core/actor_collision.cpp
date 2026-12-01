// Actor-to-actor collision: primitives, touch/volume pass and actor traces
// (actor_collision.h). The engine names this file follows are in
// docs/ENGINE_NATIVES.md: AActor::Touch/UnTouch/PostTouch/Bump,
// AActor::EncroachingOn/EncroachedBy, AActor::TouchingActors, Volume.Encompasses,
// ActorEnteredVolume/ActorLeavingVolume, PhysicsVolumeChange,
// SeqEvent_Touch.CheckTouchActivate/CheckUnTouchActivate.
#include "actor_collision.h"

#include "perf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "kismet.h"
#include "linker.h"
#include "names.h"
#include "package.h"
#include "props.h"
#include "stream.h"
#include "world.h"
#include "detmath.h"

namespace amr {
namespace {

constexpr float kTiny = 1e-4f;

float vlen(const Vec3& v) { return detmath::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
Vec3 vsub(const Vec3& a, const Vec3& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vadd(const Vec3& a, const Vec3& b) { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vmul(const Vec3& a, float s) { return Vec3{a.x * s, a.y * s, a.z * s}; }

// Class layouts and ancestry are immutable after linking. Bind the collision
// fields once, but read their values on every query: scripts may change flags,
// components, sizes and transforms between two traces in the same frame.
enum FieldId {
    Location, BlockActors, CollideActors, Hidden, WorldGeometry,
    CollisionComponent, CollisionCylinder, CylinderComponent,
    CollisionRadius, CollisionHeight, BoxExtent, Brush, Touching, FieldCount
};
enum ClassId { StaticMesh, BrushComp, CylinderComp, BoxComp, StreamingVolume, ClassCount };
struct CollisionClass {
    Property* fields[FieldCount]{};
    bool types[ClassCount]{};
};
std::unordered_map<Class*, CollisionClass> g_collision_classes;
Class* g_last_class = nullptr;
const CollisionClass* g_last_access = nullptr;
// Avoid a hash-table bucket division on ARM for alternating actor/component
// classes. Collisions only miss this small front cache; the owning map below
// still compares full class pointers and retains all bindings.
struct ClassEntry { Class* cls = nullptr; const CollisionClass* access = nullptr; };
ClassEntry g_class_cache[128];

uint64_t g_collision_generation = 0;

void clear_collision_classes() {
    g_last_class = nullptr;
    g_last_access = nullptr;
    for (ClassEntry& e : g_class_cache) e = ClassEntry{};
    g_collision_classes.clear();
}

const CollisionClass& collision_class(Class* cls) {
    // A destroyed linker frees its classes; a new one can reuse those
    // addresses with another layout, so its bindings must not survive.
    if (g_collision_generation != linker_generation()) {
        clear_collision_classes();
        g_collision_generation = linker_generation();
    }
    if (cls == g_last_class && g_last_access) return *g_last_access;
    const uintptr_t key = reinterpret_cast<uintptr_t>(cls);
    ClassEntry& entry = g_class_cache[((key >> 4) ^ (key >> 12)) & 127];
    if (entry.cls == cls && entry.access) {
        g_last_class = cls;
        g_last_access = entry.access;
        return *g_last_access;
    }
    auto it = g_collision_classes.find(cls);
    if (it == g_collision_classes.end()) {
        CollisionClass access;
        static const char* const fields[] = {
            "Location", "bBlockActors", "bCollideActors", "bHidden", "bWorldGeometry",
            "CollisionComponent", "CollisionCylinder", "CylinderComponent",
            "CollisionRadius", "CollisionHeight", "BoxExtent", "Brush", "Touching"
        };
        static const char* const classes[] = {
            "StaticMeshComponent", "BrushComponent", "CylinderComponent", "BoxComponent",
            "LevelStreamingVolume"
        };
        for (int i = 0; i < FieldCount; ++i)
            access.fields[i] = cls->find_prop(names().make(fields[i]));
        for (int i = 0; i < ClassCount; ++i) {
            const Name n = names().make(classes[i]);
            for (const Class* k = cls; k; k = k->super_class())
                if (k->name == n) { access.types[i] = true; break; }
        }
        it = g_collision_classes.emplace(cls, access).first;
    }
    g_last_class = cls;
    g_last_access = &it->second; // unordered_map references survive rehash.
    entry = ClassEntry{cls, g_last_access};
    return *g_last_access;
}

Property* own_prop(Object* o, FieldId name) {
    return o && o->cls ? collision_class(o->cls).fields[name] : nullptr;
}

bool bool_prop(Object* o, FieldId name) {
    Property* p = own_prop(o, name);
    return p && p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset);
}

float float_prop(Object* o, FieldId name, float def) {
    Property* p = own_prop(o, name);
    float v = def;
    if (p && p->pk == PropKind::Float && o->props && p->size() >= 4)
        std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

Object* object_prop(Object* o, FieldId name) {
    Property* p = own_prop(o, name);
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

bool has_class(Object* o, Class* c) {
    if (!o || !o->cls || !c) return false;
    for (Class* k = o->cls; k; k = k->super_class())
        if (k == c) return true;
    return false;
}

// Class-name checks preserve the old ancestry/name semantics, bound once.
bool class_contains(Object* o, ClassId type) {
    return o && o->cls && collision_class(o->cls).types[type];
}

// ---------------------------------------------------------------------------
// Model bounds: the FBoxSphereBounds at the start of a UModel's native tail.
// Layout per docs/COLLISION.md: an instance body has [template record]
// [NetIndex][tag list] and then the 28-byte bounds (origin, extent, radius).
// ---------------------------------------------------------------------------
bool finite3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

struct ModelBounds {
    bool ok = false;
    Vec3 origin{0.f, 0.f, 0.f};
    Vec3 extent{0.f, 0.f, 0.f};
    float radius = 0.f;
};

ModelBounds model_bounds(Object* model) {
    ModelBounds out;
    if (!model || !model->package || model->export_index < 0) return out;
    Package& pkg = *model->package;
    Reader r = pkg.export_reader(size_t(model->export_index));
    if (!r.ok() || r.size() < 28) return out;
    std::vector<uint8_t> owned;
    const uint8_t* data = r.data();
    size_t size = r.size();
    if (r.loaded() < r.size()) {
        owned.resize(r.size());
        const auto& ex = pkg.exports()[size_t(model->export_index)];
        if (!pkg.read_range(uint64_t(ex.serial_offset), owned.data(), owned.size())) return out;
        data = owned.data();
        size = owned.size();
    }
    // The subobject template record shifts the NetIndex/tag list; try the
    // aligned candidates the instance layer accepts (4/8/12/16/20/24 bytes)
    // and keep the first whose tag list terminates in a plausible bounds.
    for (size_t base : {size_t(0), size_t(4), size_t(8), size_t(12), size_t(16), size_t(20),
                        size_t(24)}) {
        Reader t(data, size, true);
        if (base + 4 > size) continue;
        t.seek(base + 4);  // NetIndex (4) then the tag list
        size_t end = 0;
        bool terminated = false;
        for (int guard = 0; guard < 512; ++guard) {
            const Name n = pkg.read_name(t);
            if (!t.ok()) break;
            if (n.none() && n.number == 0) {
                end = t.pos();
                terminated = true;
                break;
            }
            const Name type = pkg.read_name(t);
            if (!t.ok()) break;
            const int32_t tsize = t.i32();
            t.i32();  // array index
            if (!t.ok() || tsize < 0) break;
            const std::string tn = names().str(type);
            if (tn == "StructProperty") pkg.read_name(t);
            else if (tn == "BoolProperty") t.u8();
            else if (tn == "ByteProperty") pkg.read_name(t);
            if (!t.ok() || size_t(tsize) > t.remaining()) break;
            t.skip(size_t(tsize));
        }
        if (!terminated || end + 28 > size) continue;
        Reader b(data, size, true);
        b.seek(end);
        Vec3 origin{b.f32(), b.f32(), b.f32()};
        Vec3 extent{b.f32(), b.f32(), b.f32()};
        const float radius = b.f32();
        if (!b.ok() || !finite3(origin) || !finite3(extent)) continue;
        if (!std::isfinite(radius) || radius <= 0.01f || radius > 1e7f) continue;
        const float longest = std::max(std::fabs(extent.x), std::max(std::fabs(extent.y), std::fabs(extent.z)));
        if (radius + 1.f < longest) continue;
        out.ok = true;
        out.origin = origin;
        out.extent = extent;
        out.radius = radius;
        return out;
    }
    return out;
}

// The world-space AABB of a model's bounds under the owning actor transform.
bool bounds_shape(Object* actor, Object* model, ActorShape* out) {
    const ModelBounds mb = model_bounds(model);
    if (!mb.ok) return false;
    float m[16];
    float scale[3];
    collision_actor_transform(actor, m, scale);
    const Vec3 loc = actor ? Vec3{0.f, 0.f, 0.f} : Vec3{0.f, 0.f, 0.f};
    (void)loc;
    const float px = mb.origin.x * scale[0];
    const float py = mb.origin.y * scale[1];
    const float pz = mb.origin.z * scale[2];
    const Vec3 world_center{px * m[0] + py * m[4] + pz * m[8] + m[12],
                            px * m[1] + py * m[5] + pz * m[9] + m[13],
                            px * m[2] + py * m[6] + pz * m[10] + m[14]};
    const float ex = std::max(std::fabs(mb.extent.x), 0.5f) * std::fabs(scale[0]);
    const float ey = std::max(std::fabs(mb.extent.y), 0.5f) * std::fabs(scale[1]);
    const float ez = std::max(std::fabs(mb.extent.z), 0.5f) * std::fabs(scale[2]);
    out->kind = ActorShape::Kind::Bounds;
    out->location = world_center;
    out->half_extent = Vec3{std::fabs(m[0]) * ex + std::fabs(m[4]) * ey + std::fabs(m[8]) * ez,
                            std::fabs(m[1]) * ex + std::fabs(m[5]) * ey + std::fabs(m[9]) * ez,
                            std::fabs(m[2]) * ex + std::fabs(m[6]) * ey + std::fabs(m[10]) * ez};
    if (out->half_extent.x < 1.f && out->half_extent.y < 1.f && out->half_extent.z < 1.f) {
        out->half_extent = Vec3{mb.radius, mb.radius, mb.radius};
    }
    return true;
}

// ---------------------------------------------------------------------------
// Runtime state
// ---------------------------------------------------------------------------
std::map<Object*, std::set<Object*>> g_touching;  // pawn -> actors it touches
std::map<Object*, std::set<Object*>> g_volumes;   // pawn -> volumes it is inside
std::map<Object*, ActorShape> g_volume_shapes;    // static volume primitives
uint64_t g_touch_epoch = 0;
Class* g_volume_class = nullptr;
Class* g_physics_volume_class = nullptr;
Class* g_trigger_volume_class = nullptr;

void touching_add(Object* a, Object* b) {
    if (!a || !b || !a->props) return;
    Property* p = own_prop(a, Touching);
    if (!p || p->pk != PropKind::Array) return;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(a->props + p->offset);
    if (!inner || es <= 0) return;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* v = nullptr;
        if (arr->data) std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                                   sizeof v);
        if (v == b) return;
    }
    array_resize(*arr, arr->num + 1, es);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(es), &b,
                sizeof b);
}

void touching_remove(Object* a, Object* b) {
    if (!a || !b || !a->props) return;
    Property* p = own_prop(a, Touching);
    if (!p || p->pk != PropKind::Array) return;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(a->props + p->offset);
    if (!inner || es <= 0 || !arr->data) return;
    for (int32_t i = 0; i < arr->num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof v);
        if (v != b) continue;
        const int32_t left = arr->num - i - 1;
        if (left > 0)
            std::memmove(static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                         static_cast<uint8_t*>(arr->data) + size_t(i + 1) * size_t(es),
                         size_t(left) * size_t(es));
        array_resize(*arr, arr->num - 1, es);
        return;
    }
}

void fill_object(Function* fn, uint8_t* parms, const char* name, Object* value) {
    Property* p = fn->find_prop(names().make(name));
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component))
        std::memcpy(parms + p->offset, &value, sizeof value);
}

void fill_vec(Function* fn, uint8_t* parms, const char* name, const Vec3& value) {
    Property* p = fn->find_prop(names().make(name));
    if (p && p->pk == PropKind::Struct && p->size() >= 12)
        std::memcpy(parms + p->offset, &value, 12);
}

void send_touch(World& w, Object* actor, Object* other, const Vec3& normal, const char* event_name) {
    if (!actor) return;
    w.event_parms(actor, event_name, [&](Function* fn, uint8_t* p) {
        fill_object(fn, p, "Other", other);
        fill_object(fn, p, "OtherComp", other ? object_prop(other, CollisionComponent) : nullptr);
        fill_vec(fn, p, "HitLocation", other ? w.get_vec(other, "Location") : Vec3{});
        fill_vec(fn, p, "HitNormal", normal);
    });
}

Vec3 contact_normal(const ActorShape& a, const ActorShape& b) {
    // Direction from `a` to `b` on the plane of strongest overlap.
    const Vec3 d = vsub(b.location, a.location);
    const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    if (ax >= ay && ax >= az) return Vec3{d.x < 0 ? -1.f : 1.f, 0.f, 0.f};
    if (ay >= az) return Vec3{0.f, d.y < 0 ? -1.f : 1.f, 0.f};
    return Vec3{0.f, 0.f, d.z < 0 ? -1.f : 1.f};
}

void notify_kismet(Object* originator, Object* instigator, bool begin) {
    if (Kismet* k = kismet_instance()) k->notify_touch(originator, instigator, begin);
}

void touch_begin(World& w, Object* pawn, Object* other, const ActorShape& ps,
                 const ActorShape& os) {
    g_touching[pawn].insert(other);
    touching_add(pawn, other);
    touching_add(other, pawn);
    const Vec3 n = contact_normal(ps, os);
    // The engine sends Touch to the touched actor first, then to the mover.
    send_touch(w, other, pawn, vmul(n, -1.f), "Touch");
    send_touch(w, pawn, other, n, "Touch");
    send_touch(w, other, pawn, vmul(n, -1.f), "PostTouch");
    notify_kismet(other, pawn, true);
    notify_kismet(pawn, other, true);
}

void touch_end(World& w, Object* pawn, Object* other, const ActorShape& ps,
               const ActorShape& os) {
    g_touching[pawn].erase(other);
    touching_remove(pawn, other);
    touching_remove(other, pawn);
    const Vec3 n = contact_normal(ps, os);
    send_touch(w, other, pawn, vmul(n, -1.f), "UnTouch");
    send_touch(w, pawn, other, n, "UnTouch");
    notify_kismet(other, pawn, false);
    notify_kismet(pawn, other, false);
}

bool is_level_streaming_volume(Object* o) {
    return class_contains(o, StreamingVolume);
}

bool is_volume(Object* o) { return has_class(o, g_volume_class); }

// True when the actor's primitive is already in the level collision world: a
// placed StaticMeshComponent or a world-geometry brush. Those are reported by
// the world trace/sweep, not by the actor pass.
bool in_world_geometry(Object* o) {
    if (!o) return true;
    if (Property* p = own_prop(o, WorldGeometry)) {
        if (p->pk == PropKind::Bool && o->props && bool_get(p, o->props + p->offset))
            return true;
    }
    Object* comp = object_prop(o, CollisionComponent);
    if (comp && class_contains(comp, StaticMesh)) return true;
    if (comp && class_contains(comp, BrushComp)) return true;
    return false;
}

// Segment vs axis-aligned box (slab test). `t` is the entry fraction and
// `normal` the face the segment enters through.
bool segment_box(const Vec3& start, const Vec3& end, const Vec3& center, const Vec3& half,
                 float* t, Vec3* normal) {
    const Vec3 d = vsub(end, start);
    float tmin = 0.f, tmax = 1.f;
    int axis = -1;
    float sign = 0.f;
    const float s[3] = {start.x, start.y, start.z};
    const float dir[3] = {d.x, d.y, d.z};
    const float c[3] = {center.x, center.y, center.z};
    const float h[3] = {std::fabs(half.x), std::fabs(half.y), std::fabs(half.z)};
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(dir[i]) < 1e-8f) {
            if (s[i] < c[i] - h[i] || s[i] > c[i] + h[i]) return false;
            continue;
        }
        float t1 = (c[i] - h[i] - s[i]) / dir[i];
        float t2 = (c[i] + h[i] - s[i]) / dir[i];
        float sg = -1.f;
        if (t1 > t2) {
            std::swap(t1, t2);
            sg = 1.f;
        }
        if (t1 > tmin) {
            tmin = t1;
            axis = i;
            sign = sg;
        }
        if (t2 < tmax) tmax = t2;
        if (tmin > tmax) return false;
    }
    if (tmin > 1.f || tmax < 0.f) return false;
    if (t) *t = tmin;
    if (normal) {
        Vec3 n{0.f, 0.f, 0.f};
        if (axis == 0) n.x = sign;
        else if (axis == 1) n.y = sign;
        else if (axis == 2) n.z = sign;
        else if (tmin <= 0.f) n = Vec3{0.f, 0.f, 0.f};
        *normal = n;
    }
    return true;
}

struct ActorHit {
    CollisionHit hit;
};

ActorShape cached_volume_shape(World& w, Object* volume) {
    auto it = g_volume_shapes.find(volume);
    if (it != g_volume_shapes.end()) return it->second;
    const ActorShape s = actor_shape(w, volume);
    g_volume_shapes[volume] = s;
    return s;
}

bool shape_sweep(const ActorShape& shape, const Vec3& start, const Vec3& end,
                 const Vec3& extent, CollisionHit* out) {
    if (!shape.valid()) return false;
    const Vec3 half = vadd(shape.half_extent, extent);
    float t = 0.f;
    Vec3 n{0.f, 0.f, 0.f};
    if (!segment_box(start, end, shape.location, half, &t, &n)) return false;
    if (out) {
        out->hit = true;
        out->time = t;
        out->location = vadd(start, vmul(vsub(end, start), t));
        out->normal = n;
        out->actor = shape.component ? nullptr : nullptr;  // filled by the caller
        out->component = shape.component;
        out->source = CollisionSource::Synthetic;
    }
    return true;
}

}  // namespace

// Index the XY projection. Z and all eligibility rules are still checked by
// the original narrow phase. Bounds with unusual coordinates or a large cell
// footprint go through an always-tested list.
namespace {

struct CellRect {
    int x0 = 0, x1 = -1, y0 = 0, y1 = -1;
    bool empty() const { return x0 > x1; }
    bool operator==(const CellRect& r) const {
        return x0 == r.x0 && x1 == r.x1 && y0 == r.y0 && y1 == r.y1;
    }
};

CellRect shape_cells(const ActorShape& shape) {
    constexpr double cell_size = 512.0;
    constexpr double coordinate_limit = 268435456.0;
    const auto axis = [&](float center, float extent, int& first, int& last) {
        if (!std::isfinite(center) || !std::isfinite(extent) || extent < 0.f) return false;
        // The narrow phase rounds both the center difference and extent sum
        // to float. Round the projected bounds out far enough to include
        // contacts accepted at that precision, even on a cell boundary.
        const double magnitude = std::fabs(double(center)) + extent;
        const double pad = 4.0 * std::numeric_limits<float>::epsilon() * (magnitude + 1.0);
        if (magnitude + pad >= coordinate_limit) return false;
        first = int(std::floor((double(center) - extent - pad) / cell_size));
        last = int(std::floor((double(center) + extent + pad) / cell_size));
        return true;
    };
    CellRect cells;
    if (!axis(shape.location.x, shape.half_extent.x, cells.x0, cells.x1) ||
        !axis(shape.location.y, shape.half_extent.y, cells.y0, cells.y1) ||
        int64_t(cells.x1 - cells.x0 + 1) * (cells.y1 - cells.y0 + 1) > 64)
        return {};
    return cells;
}

class TouchGrid {
public:
    void update(size_t slot, const ActorShape& shape, bool fallback, bool indexed) {
        const CellRect cells = indexed ? shape_cells(shape) : CellRect{};
        fallback |= indexed && cells.empty();
        Entry& old = entries_[slot];
        if (old.fallback == fallback && old.cells == cells) return;

        if (old.fallback) fallback_.erase(slot);
        for_cells(old.cells, [&](uint64_t key) {
            auto bucket = cells_.find(key);
            auto& slots = bucket->second;
            auto at = std::find(slots.begin(), slots.end(), slot);
            *at = slots.back();
            slots.pop_back();
            if (slots.empty()) cells_.erase(bucket);
        });
        old = {cells, fallback};
        if (fallback) fallback_.insert(slot);
        for_cells(cells, [&](uint64_t key) { cells_[key].push_back(slot); });
    }

    void reset(size_t slots) {
        entries_.assign(slots, Entry{});
        cells_.clear();
        fallback_.clear();
    }

    // An unusually large query is cheaper and safer as a full scan.
    bool collect(const ActorShape& shape, std::vector<size_t>& slots) const {
        const CellRect cells = shape_cells(shape);
        if (!shape.valid() || cells.empty()) return false;
        slots.assign(fallback_.begin(), fallback_.end());
        for_cells(cells, [&](uint64_t key) {
            const auto it = cells_.find(key);
            if (it != cells_.end()) slots.insert(slots.end(), it->second.begin(), it->second.end());
        });
        return true;
    }

private:
    template<class F>
    static void for_cells(const CellRect& rect, F visit) {
        for (int x = rect.x0; x <= rect.x1; ++x)
            for (int y = rect.y0; y <= rect.y1; ++y)
                visit((uint64_t(uint32_t(x)) << 32) | uint32_t(y));
    }

    struct Entry { CellRect cells; bool fallback = false; };
    std::vector<Entry> entries_;
    struct CellHash {
        size_t operator()(uint64_t key) const {
            return uint32_t(key >> 32) * 0x9e3779b1u ^ uint32_t(key);
        }
    };
    std::unordered_map<uint64_t, std::vector<size_t>, CellHash> cells_;
    std::set<size_t> fallback_;
};

Object* collision_component(Object* actor) {
    if (Object* comp = object_prop(actor, CollisionComponent)) return comp;
    if (Object* comp = object_prop(actor, CollisionCylinder)) return comp;
    return object_prop(actor, CylinderComponent);
}

bool eligible_touch(World& w, Object* pawn, Object* other) {
    return other && other != pawn && other->props && other->cls && w.is_live(other) &&
           !is_volume(other) && !is_level_streaming_volume(other) &&
           bool_prop(other, CollideActors) && !in_world_geometry(other);
}

bool eligible_volume(World& w, Object* pawn, Object* other) {
    return other && other != pawn && other->props && other->cls && w.is_live(other) &&
           is_volume(other) && !is_level_streaming_volume(other);
}

}  // namespace

class TouchBroadphase {
public:
    explicit TouchBroadphase(TouchBroadphaseMode mode) : mode(mode) {}

    void written(const void* address, bool native_ref) {
        const auto mask = write_bit(address);
        if (!(watch_bits_[mask / 64] & (uint64_t(1) << (mask % 64)))) return;
        const auto range = watches_.equal_range(address);
        for (auto it = range.first; it != range.second; ++it) {
            const size_t slot = it->second;
            Entry& entry = entries_[slot];
            // Native code can retain the out address for the rest of the
            // call, including across nested queries. Treat that slot as
            // uncullable until the next structural rebuild.
            entry.native_ref |= native_ref;
            if (!entry.dirty) {
                entry.dirty = true;
                dirty_.push_back(slot);
            }
        }
    }

    bool collect(World& w, const ActorShape& shape, bool volumes,
                 const std::set<Object*>& touching, std::vector<size_t>& slots) {
        sync(w);
        if (!(volumes ? volumes_ : touch_).collect(shape, slots)) return false;
        if (!volumes) {
            // An eligible existing pair must separate in actor-list order
            // even if its new bounds are nowhere near the pawn.
            for (Object* other : touching) {
                const auto it = slots_.find(other);
                if (it != slots_.end()) slots.push_back(it->second);
            }
        }
        std::sort(slots.begin(), slots.end());
        slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
        return true;
    }

    void learn_volume(World& w, size_t slot) {
        if (revision_ == w.actor_list_revision() && !entries_[slot].cached_volume)
            update_volume(w, slot);
    }

    TouchBroadphaseMode mode;
    uint64_t checks = 0;

private:
    struct Entry {
        Object* component = nullptr;
        bool dirty = false;
        bool native_ref = false;
        bool cached_volume = false;
    };

    static size_t write_bit(const void* address) {
        uintptr_t key = reinterpret_cast<uintptr_t>(address);
        return ((key >> 2) ^ (key >> 18)) & 65535;
    }

    void watch(Object* object, FieldId id, size_t slot, bool add) {
        Property* field = own_prop(object, id);
        if (!field || !object->props) return;
        const int words = (id == Location || id == BoxExtent) && field->size() >= 12 ? 3 : 1;
        for (int word = 0; word < words; ++word) {
            const void* address = object->props + field->offset + 4 * word;
            if (add) {
                const size_t bit = write_bit(address);
                watch_bits_[bit / 64] |= uint64_t(1) << (bit % 64);
                watches_.emplace(address, slot);
            } else {
                const auto range = watches_.equal_range(address);
                const auto at = std::find_if(range.first, range.second,
                    [slot](const auto& entry) { return entry.second == slot; });
                if (at != range.second) watches_.erase(at);
            }
        }
    }

    void update_touch(World& w, size_t slot) {
        Object* actor = w.actors()[slot];
        Entry& entry = entries_[slot];
        // bDeleteMe is checked on every candidate. Keeping its bounds indexed
        // also handles a direct script write that makes it live again.
        const bool eligible = actor && actor->props && actor->cls &&
                              !is_volume(actor) && !is_level_streaming_volume(actor) &&
                              bool_prop(actor, CollideActors) && !in_world_geometry(actor);
        Object* component = eligible ? collision_component(actor) : nullptr;
        if (entry.component != component) {
            for (FieldId id : {CollisionRadius, CollisionHeight, BoxExtent, Brush}) {
                watch(entry.component, id, slot, false);
                watch(component, id, slot, true);
            }
            entry.component = component;
        }
        // Model body availability can change as package data is released.
        // Leave dynamic brush actors on the live narrow-phase path.
        const bool brush = eligible && (object_prop(actor, Brush) || class_contains(component, BrushComp));
        const bool fallback = entry.native_ref || brush;
        const ActorShape shape = eligible && !fallback ? actor_shape(w, actor) : ActorShape{};
        touch_.update(slot, shape, fallback, shape.valid());
    }

    void update_volume(World& w, size_t slot) {
        Object* actor = w.actors()[slot];
        if (!actor || !is_volume(actor) || is_level_streaming_volume(actor)) return;
        const auto cached = g_volume_shapes.find(actor);
        if (cached == g_volume_shapes.end()) {
            // The first legacy visit establishes the shape. A prior enter
            // callback may still change this volume before that visit.
            volumes_.update(slot, {}, true, false);
        } else {
            entries_[slot].cached_volume = true;
            volumes_.update(slot, cached->second, false, cached->second.valid());
        }
    }

    void sync(World& w) {
        if (revision_ != w.actor_list_revision() || epoch_ != g_touch_epoch) {
            revision_ = w.actor_list_revision();
            epoch_ = g_touch_epoch;
            const size_t count = w.actors().size();
            slots_.clear();
            watches_.clear();
            watches_.reserve(count * 8);
            watch_bits_.fill(0);
            dirty_.clear();
            entries_.assign(count, Entry{});
            touch_.reset(count);
            volumes_.reset(count);
            for (size_t slot = 0; slot < count; ++slot) {
                Object* actor = w.actors()[slot];
                if (!actor) continue;
                slots_.emplace(actor, slot);
                if (is_volume(actor)) {
                    update_volume(w, slot);
                    continue;
                }
                if (is_level_streaming_volume(actor)) continue;
                for (FieldId id : {Location, CollideActors, WorldGeometry, CollisionComponent,
                                   CollisionCylinder, CylinderComponent, CollisionRadius,
                                   CollisionHeight, Brush})
                    watch(actor, id, slot, true);
                update_touch(w, slot);
            }
        }
        for (size_t slot : dirty_) {
            update_touch(w, slot);
            entries_[slot].dirty = false;
        }
        dirty_.clear();
    }

    uint64_t revision_ = UINT64_MAX;
    uint64_t epoch_ = 0;
    TouchGrid touch_, volumes_;
    std::vector<Entry> entries_;
    std::unordered_map<Object*, size_t> slots_;
    std::unordered_multimap<const void*, size_t> watches_;
    std::array<uint64_t, 1024> watch_bits_{};
    std::vector<size_t> dirty_;
};

void DeleteTouchBroadphase::operator()(TouchBroadphase* index) const { delete index; }

bool parse_touch_broadphase(std::string_view value, TouchBroadphaseMode& mode) {
    if (value == "0") mode = TouchBroadphaseMode::Off;
    else if (value == "1") mode = TouchBroadphaseMode::On;
    else if (value == "check") mode = TouchBroadphaseMode::Check;
    else return false;
    return true;
}

void World::configure_touch_broadphase(TouchBroadphaseMode mode) {
    touch_broadphase_.reset(mode == TouchBroadphaseMode::Off ? nullptr : new TouchBroadphase(mode));
}

uint64_t World::touch_broadphase_checks() const {
    return touch_broadphase_ ? touch_broadphase_->checks : 0;
}

void World::invalidate_touch_property(const void* address, bool native_ref) {
    touch_broadphase_->written(address, native_ref);
}

const char* actor_shape_kind_name(ActorShape::Kind kind) {
    switch (kind) {
    case ActorShape::Kind::Cylinder: return "cylinder";
    case ActorShape::Kind::Box: return "box";
    case ActorShape::Kind::Bounds: return "bounds";
    default: return "none";
    }
}

ActorShape actor_shape(World& w, Object* actor) {
    if (perf::on) perf::bump(perf::kActorShape);
    ActorShape s;
    if (!actor || !actor->props || !actor->cls) return s;
    if (Property* p = own_prop(actor, Location))
        if (p->pk == PropKind::Struct && p->size() >= 12)
            std::memcpy(&s.location, actor->props + p->offset, 12);
    s.blocks = bool_prop(actor, BlockActors);
    Object* comp = collision_component(actor);
    if (comp && comp->cls) {
        s.component = comp;
        if (class_contains(comp, CylinderComp)) {
            const float r = float_prop(comp, CollisionRadius, 0.f);
            const float h = float_prop(comp, CollisionHeight, 0.f);
            if (r > 0.01f && h > 0.01f) {
                s.kind = ActorShape::Kind::Cylinder;
                s.half_extent = Vec3{r, r, h};
                return s;
            }
        } else if (class_contains(comp, BoxComp)) {
            Property* p = own_prop(comp, BoxExtent);
            if (p && p->pk == PropKind::Struct && p->size() >= 12 && comp->props) {
                Vec3 e{};
                std::memcpy(&e, comp->props + p->offset, 12);
                if (e.x > 0.01f && e.y > 0.01f && e.z > 0.01f) {
                    s.kind = ActorShape::Kind::Box;
                    s.half_extent = e;
                    return s;
                }
            }
        } else if (class_contains(comp, BrushComp)) {
            Object* model = object_prop(comp, Brush);
            if (model && bounds_shape(actor, model, &s)) return s;
        }
    }
    // Some actors store the cylinder size on the actor itself.
    const float r = float_prop(actor, CollisionRadius, 0.f);
    const float h = float_prop(actor, CollisionHeight, 0.f);
    if (r > 0.01f && h > 0.01f) {
        s.kind = ActorShape::Kind::Cylinder;
        s.half_extent = Vec3{r, r, h};
        return s;
    }
    // A volume with a brush but no BrushComponent link still has its Model.
    Object* model = object_prop(actor, Brush);
    if (model && bounds_shape(actor, model, &s)) return s;
    return s;
}

bool shapes_overlap(const ActorShape& a, const ActorShape& b) {
    if (!a.valid() || !b.valid()) return false;
    return std::fabs(a.location.x - b.location.x) <= a.half_extent.x + b.half_extent.x &&
           std::fabs(a.location.y - b.location.y) <= a.half_extent.y + b.half_extent.y &&
           std::fabs(a.location.z - b.location.z) <= a.half_extent.z + b.half_extent.z;
}

void actor_collision_reset() {
    ++g_touch_epoch;
    clear_collision_classes();
    g_touching.clear();
    g_volumes.clear();
    g_volume_shapes.clear();
    g_volume_class = nullptr;
    g_physics_volume_class = nullptr;
    g_trigger_volume_class = nullptr;
}

void actor_collision_bind(Linker& linker) {
    ++g_touch_epoch;
    g_volume_class = linker.find_class("Engine.Volume");
    g_physics_volume_class = linker.find_class("Engine.PhysicsVolume");
    g_trigger_volume_class = linker.find_class("Engine.TriggerVolume");
}

namespace {

// Keep the live actor-list cursor across callbacks, with the original pass
// length as the limit. Recollect the suffix after any callback so earlier
// events can move, spawn, destroy, or change the collision of later actors.
class CollisionPass {
public:
    CollisionPass(World& world, Object* pawn, const ActorShape& shape, bool volumes,
                  const std::set<Object*>& touching, TouchBroadphase* index)
        : world_(world), pawn_(pawn), shape_(shape), volumes_(volumes), touching_(touching),
          index_(index), limit_(world.actors().size()) {}

    bool next(size_t& slot) {
        const size_t end = std::min(limit_, world_.actors().size());
        if (next_ >= end) return false;
        if (index_ && refresh_) {
            if (volumes_) shape_ = actor_shape(world_, pawn_);
            indexed_ = index_->collect(world_, shape_, volumes_, touching_, candidates_);
            candidate_ = indexed_ ? size_t(std::lower_bound(candidates_.begin(), candidates_.end(), next_) -
                                           candidates_.begin()) : 0;
            refresh_ = false;
            if (index_->mode == TouchBroadphaseMode::Check) check(end);
        }
        if (indexed_ && (candidate_ == candidates_.size() || candidates_[candidate_] >= end))
            return false;
        slot = indexed_ ? candidates_[candidate_++] : next_;
        next_ = slot + 1;
        return true;
    }

    void after_callbacks() { refresh_ = true; }

private:
    // Compare the ordered accepted actors and in-pass separations before any
    // callbacks run. The uncached volume probe leaves the legacy lazy cache
    // alone. Subsequent comparisons see the results of actual callbacks.
    void check(size_t end) {
        ++index_->checks;
        if (!indexed_) return;
        const auto accepted = [&](size_t slot) {
            Object* other = world_.actors()[slot];
            if (volumes_) {
                if (!eligible_volume(world_, pawn_, other)) return false;
                const auto cached = g_volume_shapes.find(other);
                const ActorShape shape = cached == g_volume_shapes.end() ?
                    actor_shape(world_, other) : cached->second;
                return shapes_overlap(shape, shape_);
            }
            if (!eligible_touch(world_, pawn_, other)) return false;
            const ActorShape shape = actor_shape(world_, other);
            return shape.valid() && (shapes_overlap(shape_, shape) || touching_.count(other));
        };
        size_t candidate = candidate_;
        for (size_t slot = next_; slot < end; ++slot) {
            if (!accepted(slot)) continue;
            while (candidate < candidates_.size() && candidates_[candidate] < end &&
                   !accepted(candidates_[candidate]))
                ++candidate;
            if (candidate == candidates_.size() || candidates_[candidate] != slot) mismatch(slot);
            ++candidate;
        }
        for (; candidate < candidates_.size() && candidates_[candidate] < end; ++candidate)
            if (accepted(candidates_[candidate])) mismatch(candidates_[candidate]);
    }

    [[noreturn]] void mismatch(size_t slot) const {
        std::fprintf(stderr, "touch_broadphase mismatch at frame %d in %s, slot %zu (%s), pawn %s\n",
                     world_.frame(), volumes_ ? "volumes" : "touch", slot,
                     world_.actors()[slot]->path().c_str(), pawn_->path().c_str());
        std::abort();
    }

    World& world_;
    Object* pawn_;
    ActorShape shape_;
    bool volumes_;
    const std::set<Object*>& touching_;
    TouchBroadphase* index_;
    size_t limit_, next_ = 0, candidate_ = 0;
    bool refresh_ = true, indexed_ = false;
    std::vector<size_t> candidates_;
};

}  // namespace

void tick_actor_collision(World& w, Object* pawn) {
    perf::Zone zone(perf::kActorTouch);
    if (!pawn || !pawn->props || !w.is_live(pawn)) return;

    const ActorShape ps = actor_shape(w, pawn);
    if (!ps.valid()) return;
    std::set<Object*>& touching = g_touching[pawn];

    // 1. Touch pairs: every non-volume collision actor that can take part.
    // The membership lists are vectors: a set node per actor per tick was an
    // allocation for every actor in the level.
    auto* index = w.touch_broadphase_.get();
    std::vector<Object*> seen;
    seen.reserve(index ? touching.size() + 4 : w.actors().size());
    auto in_list = [](const std::vector<Object*>& v, const Object* o) {
        return std::find(v.begin(), v.end(), o) != v.end();
    };
    CollisionPass pairs(w, pawn, ps, false, touching, index);
    size_t slot = 0;
    while (pairs.next(slot)) {
        Object* other = w.actors()[slot];
        if (!eligible_touch(w, pawn, other)) continue;
        const ActorShape os = actor_shape(w, other);
        if (!os.valid()) continue;
        seen.push_back(other);
        const bool overlap = shapes_overlap(ps, os);
        if (overlap && !touching.count(other)) {
            touch_begin(w, pawn, other, ps, os);
            pairs.after_callbacks();
        } else if (!overlap && touching.count(other)) {
            touch_end(w, pawn, other, ps, os);
            pairs.after_callbacks();
        }
    }
    // Pairs that left the actor list or stopped colliding.
    for (auto it = touching.begin(); it != touching.end();) {
        Object* other = *it;
        if (!in_list(seen, other)) {
            const ActorShape os = actor_shape(w, other);
            touch_end(w, pawn, other, ps, os);
            it = touching.begin();
            continue;
        }
        ++it;
    }

    // 2. Volumes: ActorEnteredVolume/ActorLeavingVolume and PhysicsVolume.
    std::set<Object*>& inside = g_volumes[pawn];
    std::vector<Object*> now;
    now.reserve(inside.size() + 4);
    CollisionPass volumes(w, pawn, ps, true, touching, index);
    while (volumes.next(slot)) {
        Object* vol = w.actors()[slot];
        if (!eligible_volume(w, pawn, vol)) continue;
        const bool encompasses = volume_encompasses(w, vol, pawn);
        if (index) index->learn_volume(w, slot);
        if (!encompasses) continue;
        now.push_back(vol);
        if (!inside.count(vol)) {
            w.event_parms(vol, "ActorEnteredVolume", [&](Function* fn, uint8_t* p) {
                fill_object(fn, p, "Other", pawn);
            });
            if (g_physics_volume_class && vol->is_a(g_physics_volume_class)) {
                w.set_object(pawn, "PhysicsVolume", vol);
                w.event_parms(pawn, "PhysicsVolumeChange", [&](Function* fn, uint8_t* p) {
                    fill_object(fn, p, "NewVolume", vol);
                });
            }
            if (g_trigger_volume_class && vol->is_a(g_trigger_volume_class)) {
                touching_add(pawn, vol);
                touching_add(vol, pawn);
                send_touch(w, vol, pawn, Vec3{0.f, 0.f, 1.f}, "Touch");
                notify_kismet(vol, pawn, true);
            }
            volumes.after_callbacks();
        }
    }
    for (Object* vol : inside) {
        if (in_list(now, vol)) continue;
        w.event_parms(vol, "ActorLeavingVolume", [&](Function* fn, uint8_t* p) {
            fill_object(fn, p, "Other", pawn);
        });
        if (g_physics_volume_class && vol->is_a(g_physics_volume_class)) {
            w.set_object(pawn, "PhysicsVolume", nullptr);
            w.event_parms(pawn, "PhysicsVolumeChange", [&](Function* fn, uint8_t* p) {
                fill_object(fn, p, "NewVolume", nullptr);
            });
        }
        if (g_trigger_volume_class && vol->is_a(g_trigger_volume_class)) {
            touching_remove(pawn, vol);
            touching_remove(vol, pawn);
            send_touch(w, vol, pawn, Vec3{0.f, 0.f, 1.f}, "UnTouch");
            notify_kismet(vol, pawn, false);
        }
    }
    g_volumes[pawn] = std::set<Object*>(now.begin(), now.end());
}

bool volume_encompasses(World& w, Object* volume, Object* actor) {
    const ActorShape vs = cached_volume_shape(w, volume);
    const ActorShape as = actor_shape(w, actor);
    if (!vs.valid() || !as.valid()) return false;
    return std::fabs(vs.location.x - as.location.x) <= vs.half_extent.x + as.half_extent.x &&
           std::fabs(vs.location.y - as.location.y) <= vs.half_extent.y + as.half_extent.y &&
           std::fabs(vs.location.z - as.location.z) <= vs.half_extent.z + as.half_extent.z;
}

std::vector<Object*> overlapping_actors(World& w, Object* self, Class* base, float radius,
                                        const Vec3* loc, bool ignore_hidden) {
    std::vector<Object*> out;
    if (!self || !self->props || !self->cls) return out;
    const ActorShape ss = actor_shape(w, self);
    const Vec3 center = loc ? *loc : w.get_vec(self, "Location");
    for (Object* other : w.actors()) {
        if (!other || other == self || !other->props || !other->cls || !w.is_live(other)) continue;
        if (base && !other->is_a(base)) continue;
        if (!bool_prop(other, CollideActors)) continue;
        if (ignore_hidden && bool_prop(other, Hidden)) continue;
        if (in_world_geometry(other)) continue;
        const ActorShape os = actor_shape(w, other);
        if (!os.valid()) continue;
        const bool overlap =
            radius > 0.f
                ? (std::fabs(os.location.x - center.x) <= radius + os.half_extent.x &&
                   std::fabs(os.location.y - center.y) <= radius + os.half_extent.y &&
                   std::fabs(os.location.z - center.z) <= radius + os.half_extent.z)
                : (ss.valid() && shapes_overlap(ss, os));
        if (overlap) out.push_back(other);
    }
    return out;
}

bool actor_blocking_sweep(World& w, Object* self, const Vec3& start, const Vec3& end,
                          float radius, float half_height, CollisionHit* hit) {
    const float r = radius * 0.70710678f;
    const Vec3 extent{r, r, half_height};
    bool found = false;
    CollisionHit best;
    for (Object* other : w.actors()) {
        if (!other || other == self || !other->props || !other->cls || !w.is_live(other)) continue;
        if (!bool_prop(other, BlockActors) || !bool_prop(other, CollideActors)) continue;
        if (in_world_geometry(other) || is_volume(other)) continue;
        const ActorShape os = actor_shape(w, other);
        if (!os.valid() || os.kind == ActorShape::Kind::Bounds) continue;
        CollisionHit h;
        if (!shape_sweep(os, start, end, extent, &h)) continue;
        if (found && h.time >= best.time) continue;
        h.actor = other;
        best = h;
        found = true;
    }
    if (found && hit) *hit = best;
    return found;
}

std::vector<CollisionHit> actor_trace_hits(World& w, Object* self, const Vec3& start,
                                           const Vec3& end, const Vec3& extent,
                                           bool only_blocking) {
    std::vector<CollisionHit> out;
    for (Object* other : w.actors()) {
        if (!other || other == self || !other->props || !other->cls || !w.is_live(other)) continue;
        if (!bool_prop(other, CollideActors)) continue;
        if (only_blocking && !bool_prop(other, BlockActors)) continue;
        if (in_world_geometry(other)) continue;
        const ActorShape os = actor_shape(w, other);
        if (!os.valid()) continue;
        CollisionHit h;
        if (!shape_sweep(os, start, end, extent, &h)) continue;
        h.actor = other;
        out.push_back(h);
    }
    std::sort(out.begin(), out.end(),
              [](const CollisionHit& a, const CollisionHit& b) { return a.time < b.time; });
    return out;
}

bool actor_trace(World& w, Object* self, const Vec3& start, const Vec3& end,
                 const Vec3& extent, bool only_blocking, CollisionHit* hit) {
    perf::Zone zone(perf::kActorTrace);
    // One pass for the earliest hit: the sorted vector this replaced allocated
    // per call and did not change which hit a trace reports.
    bool found = false;
    CollisionHit best;
    for (Object* other : w.actors()) {
        if (perf::on) perf::bump(perf::kTraceCandidate);
        if (!other || other == self || !other->props || !other->cls || !w.is_live(other)) continue;
        if (!bool_prop(other, CollideActors)) continue;
        if (only_blocking && !bool_prop(other, BlockActors)) continue;
        if (in_world_geometry(other)) continue;
        const ActorShape os = actor_shape(w, other);
        if (!os.valid()) continue;
        CollisionHit h;
        if (!shape_sweep(os, start, end, extent, &h)) continue;
        if (found && !(h.time < best.time)) continue;
        h.actor = other;
        best = h;
        found = true;
        // t is the entry fraction of the swept box inside [0, 1] and the loop
        // keeps the first actor at the smallest t (a tie never replaces the
        // earlier one), so nothing after an actor entered at the start can
        // change the answer. The pawn stand/trigger probes hit at t = 0
        // inside the first few hundred actors.
        if (h.time == 0.f) break;
    }
    if (found && hit) *hit = best;
    return found;
}


void actor_collision_remove(World& world, const std::unordered_set<Object*>& removed) {
    const auto touching = g_touching;
    for (const auto& kv : touching)
        for (Object* other : kv.second)
            if (removed.count(kv.first) || removed.count(other))
                touch_end(world, kv.first, other, actor_shape(world, kv.first), actor_shape(world, other));
    for (auto it = g_touching.begin(); it != g_touching.end(); )
        if (removed.count(it->first)) it = g_touching.erase(it); else ++it;
    const auto volumes = g_volumes;
    for (const auto& kv : volumes) {
        Object* pawn = kv.first;
        for (Object* vol : kv.second) {
            if (!removed.count(pawn) && !removed.count(vol)) continue;
            world.event_parms(vol, "ActorLeavingVolume", [&](Function* fn, uint8_t* p) {
                fill_object(fn, p, "Other", pawn);
            });
            if (world.get_object(pawn, "PhysicsVolume") == vol) {
                world.set_object(pawn, "PhysicsVolume", nullptr);
                world.event_parms(pawn, "PhysicsVolumeChange", [&](Function* fn, uint8_t* p) {
                    fill_object(fn, p, "NewVolume", nullptr);
                });
            }
            touching_remove(pawn, vol); touching_remove(vol, pawn);
            g_volumes[pawn].erase(vol);
        }
    }
    for (Object* o : removed) { g_volumes.erase(o); g_volume_shapes.erase(o); }
}

}  // namespace amr
