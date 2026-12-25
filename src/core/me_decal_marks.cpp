#include "me_decal_marks.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "detmath.h"
#include "field_row.h"
#include "movement.h"
#include "particle_source.h"
#include "pc_placement.h"
#include "props.h"
#include "ue_math.h"
#include "world.h"

namespace amr {
namespace {
float dot(const Vec3& a, const Vec3& b) { return (a.z * b.z + a.y * b.y) + a.x * b.x; }
Vec3 minus(const Vec3& a) { return {-0.f - a.x, -0.f - a.y, -0.f - a.z}; }

// The six planes of 0x00fc4ef0, each with its inner side behind it.
struct Plane {
    Vec3 out;
    float w;
};
std::array<Plane, 6> planes(const DecalFrame& f) {
    const float t = dot(f.location, f.tangent), b = dot(f.location, f.binormal), n = dot(f.location, f.normal);
    return {{{minus(f.tangent), f.width * .5f - t}, {f.tangent, f.width * .5f + t}, {minus(f.binormal), f.height * .5f - b},
             {f.binormal, f.height * .5f + b}, {f.normal, n - f.near_plane}, {minus(f.normal), f.far_plane - n}}};
}

// FPoly::Split, 0x00e05080 with 0x00e046e0: what is left behind the plane. Within a quarter of a unit nothing is cut.
bool split(std::vector<Vec3>& poly, const Plane& p) {
    const Vec3 way = minus(p.out), base{p.out.x * p.w, p.out.y * p.w, p.out.z * p.w};
    const float at = (way.y * base.y + way.z * base.z) + way.x * base.x;
    std::vector<float> far(poly.size());
    bool front = false, back = false;
    for (size_t i = 0; i < poly.size(); ++i) {
        far[i] = ((poly[i].y * way.y + poly[i].z * way.z) + way.x * poly[i].x) - at;
        front = front || far[i] > .25f;
        back = back || far[i] < -.25f;
    }
    if (!back) return true;
    if (!front) return false;
    std::vector<Vec3> kept;
    for (size_t i = 0; i < poly.size(); ++i) {
        const size_t before = i ? i - 1 : poly.size() - 1;
        const Vec3 &a = poly[before], &b = poly[i];
        if ((far[before] < 0.f) != (far[i] < 0.f)) {
            const float s = (at - ((a.x * way.x + a.z * way.z) + a.y * way.y)) /
                            ((way.y * (b.y - a.y) + way.z * (b.z - a.z)) + way.x * (b.x - a.x));
            kept.push_back({a.x + (b.x - a.x) * s, a.y + (b.y - a.y) * s, a.z + (b.z - a.z) * s});
        }
        if (!(far[i] < 0.f)) kept.push_back(b);
    }
    poly = std::move(kept);
    return !poly.empty();
}

Vec3 through(const PcMatrix& m, const Vec3& p) {
    return {p.x * m.m[0][0] + p.y * m.m[1][0] + p.z * m.m[2][0] + m.m[3][0], p.x * m.m[0][1] + p.y * m.m[1][1] + p.z * m.m[2][1] + m.m[3][1],
            p.x * m.m[0][2] + p.y * m.m[1][2] + p.z * m.m[2][2] + m.m[3][2]};
}

std::array<float, 16> kept(const PcMatrix& m) {
    std::array<float, 16> out;
    std::memcpy(out.data(), m.m, sizeof m.m);
    return out;
}
PcMatrix matrix(const std::array<float, 16>& a) {
    PcMatrix out;
    std::memcpy(out.m, a.data(), sizeof out.m);
    return out;
}

enum { Place, Turn, Scale, Scale3, Pivot, Hidden, Static };
FieldRows<7> actor_rows{{{{"Location", PropKind::Struct}, {"Rotation", PropKind::Struct}, {"DrawScale", PropKind::Float}, {"DrawScale3D", PropKind::Struct},
                           {"PrePivot", PropKind::Struct}, {"bHidden", PropKind::Bool}, {"bStatic", PropKind::Bool}}}};
enum { OwnPlace, OwnTurn, OwnScale, OwnScale3, FreePlace, FreeTurn, FreeScale, Attached, HiddenGame, OwnerOf };
FieldRows<10> part_rows{{{{"Translation", PropKind::Struct}, {"Rotation", PropKind::Struct}, {"Scale", PropKind::Float}, {"Scale3D", PropKind::Struct},
                           {"AbsoluteTranslation", PropKind::Bool}, {"AbsoluteRotation", PropKind::Bool}, {"AbsoluteScale", PropKind::Bool},
                           {"bAttached", PropKind::Bool}, {"HiddenGame", PropKind::Bool}, {"Owner", PropKind::Object}}}};

PcMatrix place_of(World& w, Object* owner, Object* component) {
    const FieldView<7> a(actor_rows, w, owner, false);
    const FieldView<10> c(part_rows, w, component, false);
    return pc_component_matrix(pc_actor_matrix(a.place(Place), a.turn(Turn), a.number(Scale), a.place(Scale3), a.place(Pivot)),
                               {c.place(OwnPlace), c.turn(OwnTurn), c.number(OwnScale), c.place(OwnScale3),
                                {c.flag(FreePlace), c.flag(FreeTurn), c.flag(FreeScale)}});
}
}  // namespace

DecalFrame me_decal_frame(const Vec3& location, const Rot3& orientation, float degrees, float width, float height,
                          float near_plane, float far_plane, bool mirrored) {
    DecalFrame out;
    const float side = mirrored ? -1.f : 1.f;
    float x[3], y[3], z[3];
    matrix_axes(orientation.pitch, orientation.yaw, orientation.roll, x, y, z);  // FRotator::Vector is its first row, 0x01172060
    out.location = location;
    out.normal = {(-0.f - x[0]) * side, (-0.f - x[1]) * side, (-0.f - x[2]) * side};
    // A turn about the first axis, before the rotation: rows of (1 0 0), (0 cos sin), (0 -sin cos).
    const double angle = double(degrees) * 0.017453292519943295;
    const float c = float(detmath::sin_double(angle + 1.5707963267948966)), s = float(detmath::sin_double(angle)), back = -0.f - s;
    const auto row = [&](float b, float d) {
        return Vec3{((0.f * x[0] + b * y[0]) + d * z[0]) + 0.f, ((0.f * x[1] + b * y[1]) + d * z[1]) + 0.f, ((0.f * x[2] + b * y[2]) + d * z[2]) + 0.f};
    };
    out.tangent = minus(row(c, s));
    out.binormal = row(back, c);
    out.width = width, out.height = height, out.near_plane = near_plane, out.far_plane = far_plane;
    return out;
}

bool me_decal_meets(const DecalFrame& frame, const Vec3 corner[3]) {
    std::vector<Vec3> poly(corner, corner + 3);
    for (const auto& plane : planes(frame))
        if (!split(poly, plane)) return false;
    return true;
}

bool me_decal_faces(const DecalFrame& frame, const Vec3& normal, float backface_angle, bool both_sides) {
    const float along = dot(normal, frame.normal);
    return along > backface_angle || (both_sides && std::fabs(along) > backface_angle);
}

void me_decal_cut(const DecalFrame& f, const Vec3 corner[3], std::vector<DecalCorner>& out) {
    // The picture of 0x00fc60c0: turned by half a turn, its middle at the place of the decal.
    std::vector<DecalCorner> poly, kept;
    for (int i = 0; i < 3; ++i) {
        const Vec3 d{corner[i].x - f.location.x, corner[i].y - f.location.y, corner[i].z - f.location.z};
        poly.push_back({corner[i], .5f - dot(d, f.tangent) / f.width, .5f - dot(d, f.binormal) / f.height});
    }
    const auto inside = [](const DecalCorner& c, int side) {
        const float v = side < 2 ? c.u : c.v;
        return side & 1 ? 1.f - v : v;
    };
    for (int side = 0; side < 4 && !poly.empty(); ++side) {
        kept.clear();
        for (size_t i = 0; i < poly.size(); ++i) {
            const auto &a = poly[i ? i - 1 : poly.size() - 1], &b = poly[i];
            const float p = inside(a, side), q = inside(b, side);
            if ((p < 0.f) != (q < 0.f)) {
                const float s = p / (p - q);
                kept.push_back({{a.at.x + (b.at.x - a.at.x) * s, a.at.y + (b.at.y - a.at.y) * s, a.at.z + (b.at.z - a.at.z) * s},
                                a.u + (b.u - a.u) * s, a.v + (b.v - a.v) * s});
            }
            if (!(q < 0.f)) kept.push_back(b);
        }
        poly.swap(kept);
    }
    for (size_t i = 2; i < poly.size(); ++i) out.insert(out.end(), {poly[0], poly[i - 1], poly[i]});
}

bool DecalMarks::lies(const Object* component) const {
    return std::any_of(marks_.begin(), marks_.end(), [&](const auto& m) { return m.component == component; });
}

void DecalMarks::detached(const Object* component) {
    const auto gone = std::remove_if(marks_.begin(), marks_.end(), [&](const auto& m) { return m.component == component || m.receiver == component; });
    if (gone == marks_.end()) return;
    marks_.erase(gone, marks_.end());
    ++revision_;
}

void DecalMarks::remove(const ObjectSet& removed) {
    const auto gone = std::remove_if(marks_.begin(), marks_.end(), [&](const auto& m) {
        return removed.count(m.component) || (m.receiver && removed.count(m.receiver));
    });
    if (gone == marks_.end()) return;
    marks_.erase(gone, marks_.end());
    ++revision_;
}

// UDecalComponent::Attach, 0x00fc79a0 with 0x00fc73f0 and 0x00fc72a0.
void DecalMarks::attached(Object* component) {
    if (no_bullet_marks || !apt::is_a(component, "DecalComponent")) return;
    detached(component);
    auto& w = world_;
    auto* material = w.get_object(component, "DecalMaterial");
    auto* geometry = collision_world();
    if (!material || !geometry || w.get_bool(component, "bStaticDecal")) return;
    const auto frame = me_decal_frame(w.get_vec(component, "Location"), w.get_rot(component, "Orientation"), w.get_float(component, "DecalRotation"),
                                      w.get_float(component, "Width"), w.get_float(component, "Height"), w.get_float(component, "NearPlane"),
                                      w.get_float(component, "FarPlane"));
    w.set_vec(component, "HitLocation", frame.location);
    w.set_vec(component, "HitNormal", frame.normal);
    w.set_vec(component, "HitTangent", frame.tangent);
    w.set_vec(component, "HitBinormal", frame.binormal);

    DecalMark mark;
    mark.component = component;
    mark.receiver = w.get_object(component, "HitComponent");
    mark.order = ++order_;
    const float angle = w.get_float(component, "BackfaceAngle");
    const bool both = w.get_bool(component, "bProjectOnBackfaces"), whole = w.get_bool(component, "bNoClip");
    const auto face = [&](const Vec3 (&corner)[3], const Vec3& normal) {
        if (me_decal_faces(frame, normal, angle, both) && (whole || me_decal_meets(frame, corner))) me_decal_cut(frame, corner, mark.corners);
    };
    const Vec3 &at = frame.location, &n = frame.normal;
    if (mark.receiver) {
        const FieldView<10> part(part_rows, w, mark.receiver, false);
        auto* owner = part.link(OwnerOf) ? part.link(OwnerOf) : mark.receiver->outer;
        const FieldView<7> actor(actor_rows, w, owner, false);
        const bool hidden = part.flag(HiddenGame) || (owner && actor.flag(Hidden));
        // Of a skeletal mesh the PC asks bProjectOnSkeletalMeshes, which no script sets, and terrain is not in the game.
        if (!w.get_bool(component, "bProjectOnStaticMeshes") || !w.get_bool(mark.receiver, "bAcceptsDecals") ||
            !w.get_bool(mark.receiver, "bAcceptsDecalsDuringGameplay") || (hidden && !w.get_bool(component, "bProjectOnHidden"))) return;
        const float deep = std::max(std::fabs(frame.near_plane), std::fabs(frame.far_plane));
        const auto reach = [&](float Vec3::*k) {
            return std::fabs(frame.tangent.*k) * frame.width * .5f + std::fabs(frame.binormal.*k) * frame.height * .5f + std::fabs(n.*k) * deep + .25f;
        };
        const Vec3 span{reach(&Vec3::x), reach(&Vec3::y), reach(&Vec3::z)};
        geometry->mesh_faces(mark.receiver, {at.x - span.x, at.y - span.y, at.z - span.z}, {at.x + span.x, at.y + span.y, at.z + span.z}, face);
        mark.moves = owner && !actor.flag(Static);
        if (mark.moves) mark.birth = mark.place = kept(place_of(w, owner, mark.receiver)), mark.born = mark.corners;
    } else if (w.get_bool(component, "bProjectOnBSP")) {
        // The PC takes HitNodeIndex, the polygon that the shot met. Our traces do not say it, so a short line finds it again.
        geometry->bsp_faces({at.x + n.x * 4, at.y + n.y * 4, at.z + n.z * 4}, {at.x - n.x * 4, at.y - n.y * 4, at.z - n.z * 4}, face);
    }
    if (mark.corners.empty()) return;  // no receiver: the manager takes it back in its next tick
    if (const auto known = pictures.find(material->path()); known != pictures.end()) mark.picture = known->second;
    else ++without_picture_;
    marks_.push_back(std::move(mark));
    ++revision_;
}

// A mark goes with its thing and hides with it.
void DecalMarks::follow() {
    auto& w = world_;
    for (size_t i = 0; i < marks_.size();) {
        auto& mark = marks_[i];
        if (!mark.receiver) {
            ++i;
            continue;
        }
        const FieldView<10> part(part_rows, w, mark.receiver, false);
        auto* owner = part.link(OwnerOf) ? part.link(OwnerOf) : mark.receiver->outer;
        if (mark.moves && (!part.flag(Attached) || !w.is_live(owner))) {
            marks_.erase(marks_.begin() + ptrdiff_t(i));
            ++revision_;
            continue;
        }
        const FieldView<7> actor(actor_rows, w, owner, false);
        const bool shown = !part.flag(HiddenGame) && !actor.flag(Hidden) && w.actor_render_visible(owner);
        if (shown != mark.shown) mark.shown = shown, ++revision_;
        if (mark.moves) {
            const auto now = kept(place_of(w, owner, mark.receiver));
            PcMatrix back;
            if (now != mark.place && pc_inverse(matrix(mark.birth), &back)) {
                const auto turn = pc_product(back, matrix(now));
                for (size_t k = 0; k < mark.corners.size(); ++k) mark.corners[k].at = through(turn, mark.born[k].at);
                mark.place = now;
                ++revision_;
            }
        }
        ++i;
    }
}

void DecalMarks::tick(Object* manager, float dt) {
    if (no_bullet_marks) return;
    follow();
    auto& w = world_;
    if (bullet_mark_limit >= 0 && limited_ != manager) {
        limited_ = manager;
        if (auto* p = w.prop_of(manager, "MaxActiveDecals")) std::memcpy(manager->props + p->offset, &bullet_mark_limit, sizeof(int32_t));
    }
    static FieldRows<1> rows{{{{"ActiveDecals", PropKind::Array}}}};
    const auto* at = rows.of(w, manager, false);
    if (!at || !at[0].read<ScriptArray>(manager).num) return;
    const auto* row = prop_inner(at[0].prop);
    const auto* type = prop_struct_type(row);
    const auto* decal_at = apt::find_property(type, "Decal");
    const auto* life_at = apt::find_property(type, "LifetimeRemaining");
    const int stride = prop_element_stride(row);
    static const Name finished = names().make("DecalFinished");
    // The event can add to the list, so it is read again after each one.
    auto& list = *reinterpret_cast<ScriptArray*>(manager->props + at[0].offset);
    const auto entry = [&](int i) { return static_cast<uint8_t*>(list.data) + size_t(i) * stride; };
    for (int i = 0; i < list.num;) {
        Object* decal = nullptr;
        std::memcpy(&decal, entry(i) + decal_at->offset, sizeof decal);
        if (decal && decal->props) {
            bool over = !lies(decal);
            if (!over) {
                float life = 0.f;
                std::memcpy(&life, entry(i) + life_at->offset, sizeof life);
                life -= dt;
                std::memcpy(entry(i) + life_at->offset, &life, sizeof life);
                over = life <= 0.f;
            }
            if (!over) {
                ++i;
                continue;
            }
            w.call_with_object(manager, finished, decal, "DecalFinished");
            if (!w.is_live(manager)) return;
            if (i >= list.num) return;
        }
        std::memmove(entry(i), entry(i + 1), size_t(list.num - i - 1) * stride);
        array_resize(list, list.num - 1, stride);
    }
}

}  // namespace amr
