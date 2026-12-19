#include "vita/me_characters.h"
#include "vita/skin_neon.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "core/animtree.h"
#include "core/linker.h"
#include "core/me_matinee.h"
#include "core/me_world.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "core/world.h"

namespace amr::vita {
namespace {
Object* first_person(World& w) {
    auto* player = w.local_player();
    auto* pawn = player ? w.get_object(player->controller(), "Pawn") : nullptr;
    if (!w.is_live(pawn)) return nullptr;
    auto* p = w.prop_of(pawn, "Mesh1p");
    Object* mesh = nullptr;
    if (p && p->pk == PropKind::Component) std::memcpy(&mesh, pawn->props + p->offset, sizeof mesh);
    return mesh && mesh->outer == pawn ? mesh : nullptr;
}

bool mesh_matrix(World& w, Object* component, Vec3 origin, Rot3 angles, Mat4& out) {
    const auto basis = quat_from_rot(angles);
    Vec3 columns[] = {{1,0,0}, {0,1,0}, {0,0,1}, origin};
    for (int i = 0; i < 4; ++i) {
        auto v = quat_rotate(basis, columns[i]);
        if (!animtree_component_to_world(w, component, component->outer, &v, i != 3)) return false;
        out.m[i*4] = v.x;
        out.m[i*4+1] = v.y;
        out.m[i*4+2] = v.z;
    }
    return true;
}

constexpr float kNpcNearSq = 1500.f * 1500.f;
constexpr float kNpcFarRate = 20.f;

void build_palette(const AliceMesh& mesh, const std::vector<BoneXform>& pose, const Mat4& world,
                   std::vector<Mat4>& palette, std::vector<float>& normals) {
    palette.resize(pose.size());
    for (size_t i = 0; i < pose.size(); ++i)
        palette[i] = mat4_mul(world, mat4_mul(mat4_from_xform(pose[i]), mesh.bones[i].inv_bind));
    alice_normal_palette(palette, &normals);
    normals.push_back(0.f);  // sentinel for the last four-lane load in skin_segment
}

struct SkinSegment {
    const AliceMesh* mesh;
    const std::vector<Mat4>* palette;
    const std::vector<float>* normals;
    AliceDrawVertex* out;
    size_t count;
};

// Copy exactly the fields the skinner owns (position, UV, normal bytes).
void copy_skinned(const AliceDrawVertex* src, AliceDrawVertex* dst, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        std::memcpy(static_cast<void*>(dst + i), src + i, 16);
        std::memcpy(&dst[i].nx, &src[i].nx, 3);
    }
}

// Only 256 input values are possible for a packed bind-normal channel.
constexpr auto kBindComponents = [] {
    std::array<float, 256> values{};
    for (size_t i = 0; i < values.size(); ++i)
        values[i] = float(i) * (1.f / 127.5f) - 1.f;
    return values;
}();

// Load each influence once for both the position and the packed normal.
// Unlike a general skin job, these VSK streams always update both. The
// extra float at the end of the nine-float palette keeps the final vector
// load in bounds. Its fourth lane is never used.
void skin_segment(const SkinSegment& s, size_t lo, size_t hi) {
    const auto& mesh = *s.mesh;
    const auto& palette = *s.palette;
    const auto& rot = *s.normals;
    if (skin_impl() != SkinImpl::Neon || mesh.skin_stream.size() != s.count ||
        mesh.bones.size() != palette.size() || mesh.bind_normals.size() < s.count * 4 ||
        rot.size() != palette.size() * 9 + 1) {
        alice_skin_vertices_range(mesh, palette, rot, s.out, lo, hi);
        return;
    }
    constexpr size_t kBlock = 64;
    AliceDrawVertex block[kBlock];
    for (size_t base = lo; base < hi; base += kBlock) {
        const size_t count = std::min(kBlock, hi - base);
        for (size_t j = 0; j < count; ++j) {
            const size_t i = base + j;
            const auto& v = mesh.skin_stream[i];
            const uint8_t* bind = mesh.bind_normals.data() + 4 * i;
            auto& out = block[j];
            out.u = v.u;
            out.v = v.v;
            if (!v.total) {
                out.x = v.pos.x; out.y = v.pos.y; out.z = v.pos.z;
                std::memcpy(&out.nx, bind, 3);
                continue;
            }
            const float bx = kBindComponents[bind[0]];
            const float by = kBindComponents[bind[1]];
            const float bz = kBindComponents[bind[2]];
            auto position = vdupq_n_f32(0.f);
            auto normal = vdupq_n_f32(128.f);
            int left = v.total;
            for (int k = 0; k < 4 && left; ++k) {
                const unsigned weight = v.weight[k];
                if (!weight) continue;
                left -= weight;
                const size_t bone = v.bone[k];  // validated by load_alice_mesh
                const float* m = rot.data() + 9 * bone;
                const auto point = skin_transform4(palette[bone], v.pos);
                auto n = vaddq_f32(vmulq_n_f32(vld1q_f32(m), bx), vmulq_n_f32(vld1q_f32(m + 3), by));
                n = vaddq_f32(n, vmulq_n_f32(vld1q_f32(m + 6), bz));
                if (weight != v.total)
                    n = vmulq_n_f32(n, kWeights.weight[weight] * kWeights.recip[v.total]);
                position = vaddq_f32(position, vmulq_n_f32(point, v.factor[k]));
                normal = vaddq_f32(normal, n);
            }
            float xyz[4], n[4];
            vst1q_f32(xyz, position);
            vst1q_f32(n, normal);
            out.x = xyz[0]; out.y = xyz[1]; out.z = xyz[2];
            const float x = n[0] - 128.f, y = n[1] - 128.f, z = n[2] - 128.f;
            if (x*x + y*y + z*z < .25f * 127.5f * 127.5f * kNormalHeadroom * kNormalHeadroom) {
                alice_pack_normal(x, y, z, &out.nx, &out.ny, &out.nz);
            } else {
                out.nx = uint8_t(n[0]);
                out.ny = uint8_t(n[1]);
                out.nz = uint8_t(n[2]);
            }
        }
        // Write the uncached GXM stream sequentially. Preserve UV2 and the reserved byte.
        copy_skinned(block, s.out + base, count);
    }
}

// Skin [lo, hi) of the concatenated segment vertex list.
void skin_span(const SkinSegment* segments, size_t count, size_t lo, size_t hi) {
    size_t base = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& s = segments[i];
        const size_t b = std::max(lo, base), e = std::min(hi, base + s.count);
        if (b < e) skin_segment(s, b - base, e - base);
        base += s.count;
    }
}
}  // namespace

void MeCharacters::bind_celeste(World& w) {
    revision_ = w.actor_list_revision();
    celeste_ = nullptr;
    const auto* cast = w.vm().me_state ? w.vm().me_state->matinee_cast : nullptr;
    const auto* runner = cast ? cast->celeste() : nullptr;
    if (runner && w.is_live(runner->component()->outer)) celeste_ = runner->component();
}

bool MeCharacters::load(World& w, const std::string& dir, std::string& error) {
    parts.resize(1);
    npcs.resize(1);
    visible.assign(1, 0);
    if (!load_alice_mesh(dir + "/faith-upper.vsk", &upper, &error) ||
        !load_alice_mesh(dir + "/faith-lower.vsk", &parts[0], &error) ||
        !load_alice_mesh(dir + "/celeste.vsk", &npcs[0], &error) ||
        !load_alice_anim(dir + "/celeste-stand.van", &stand_, &error)) return false;
    bind_celeste(w);
    auto* component = first_person(w);
    auto* tree = component ? animtree_runtime(w, component) : nullptr;
    const auto* mesh = tree ? tree->mesh() : nullptr;
    if (!celeste_ || !mesh || mesh->bones.size() != upper.bones.size() ||
        parts[0].bones.size() != upper.bones.size() ||
        npcs[0].bones.size() != w.vm().me_state->matinee_cast->celeste()->mesh().bones.size() ||
        stand_.tracks.size() != npcs[0].bones.size()) {
        error = "SP00 character rig or actor mismatch";
        return false;
    }
    const auto& skeleton = w.vm().me_state->matinee_cast->celeste()->mesh().bones;
    for (size_t i = 0; i < skeleton.size(); ++i) {
        if (npcs[0].bones[i].name != skeleton[i].name || npcs[0].bones[i].parent != skeleton[i].parent) {
            error = "incompatible Celeste bone " + std::to_string(i);
            return false;
        }
    }
    for (size_t i = 0; i < mesh->bones.size(); ++i) {
        for (const auto* m : {&upper, &parts[0]}) {
            if (m->bones[i].name != mesh->bones[i].name || m->bones[i].parent != mesh->bones[i].parent) {
                error = "incompatible first-person bone " + std::to_string(i);
                return false;
            }
        }
    }
    // Populate fixed-size buffers before either character first appears.
    pose_.reserve(upper.bones.size());
    next_pose_.reserve(upper.bones.size());
    palette_.reserve(upper.bones.size());
    normals_.reserve(upper.bones.size() * 9 + 1);
    npc_pose_.reserve(npcs[0].bones.size());
    npc_composed_.reserve(npcs[0].bones.size());
    npc_palette_.reserve(npcs[0].bones.size());
    npc_normals_.reserve(npcs[0].bones.size() * 9 + 1);
    npc_stage_.resize(npcs[0].vertices.size());
    workers_ = std::make_unique<SkinWorkers>(2);
    return true;
}

bool MeCharacters::capture(World& w) {
    auto* component = first_person(w);
    auto* tree = component ? animtree_runtime(w, component) : nullptr;
    const auto* mesh = tree ? tree->mesh() : nullptr;
    // UnPossess and the first tick of a new mesh can both lack live bones.
    // Publish a complete pose and transform together, keeping the previous
    // pair available for the skin workers while the draw is hidden.
    first_person_visible_ = false;
    if (mesh && tree->live_render_bones(&next_pose_) && next_pose_.size() == upper.bones.size()) {
        const auto* r = mesh->rot_origin;
        Mat4 placement;
        if (mesh_matrix(w, component, mesh->mesh_origin, {r[0],r[1],r[2]}, placement)) {
            placement_ = placement;
            pose_.swap(next_pose_);
            first_person_visible_ = true;
        }
    }
    if (pose_.empty()) return false;
    if (revision_ != w.actor_list_revision()) bind_celeste(w);
    // Kismet hides the placed runner and spawns a possessed tutorial pawn
    // for combat. Both actors use the same cooked Celeste rig and draw slot.
    npc_component_pose_ = false;
    auto* game = w.get_object(w.world_info(), "Game");
    auto* ai = w.get_object(game, "AiTutorialController");
    auto* partner = w.get_object(ai, "Pawn");
    if (w.is_live(partner) && w.actor_render_visible(partner) && !w.get_bool(partner, "bHidden")) {
        visible[0] = false;
        auto* body = apt::property(partner, "Mesh3p").object();
        if (!body || w.get_bool(body, "HiddenGame")) return true;
        if (w.get_object(body, "SkeletalMesh") != w.get_object(celeste_, "SkeletalMesh")) return false;
        const auto* live = w.find_animtree_runtime(body);
        if (!live || !live->live_render_bones(&npc_pose_)) return true;
        const auto& rig = w.vm().me_state->matinee_cast->celeste()->mesh();
        const auto* r = rig.rot_origin;
        if (npc_pose_.size() != npcs[0].bones.size() ||
            !mesh_matrix(w, body, rig.mesh_origin, {r[0],r[1],r[2]}, npc_placement_)) return false;
        npc_component_pose_ = true;
        npc_clip_ = partner->id;
        npc_time_ = float(w.time());
        visible[0] = true;
        // MaintainEnemyList only admits recently rendered pawns. A hidden
        // or unposed factory spawn must not become a snatch target.
        w.set_float(partner, "LastRenderTime", npc_time_);
        return true;
    }
    visible[0] = celeste_ && w.actor_render_visible(celeste_->outer) &&
                 !w.get_bool(celeste_->outer, "bHidden") && !w.get_bool(celeste_, "HiddenGame");
    if (!visible[0]) return true;
    const auto& runner = *w.vm().me_state->matinee_cast->celeste();
    const auto& rig = runner.mesh();
    const auto* r = rig.rot_origin;
    if (!mesh_matrix(w, celeste_, rig.mesh_origin, {r[0],r[1],r[2]}, npc_placement_)) return false;
    // The render owner sees only this completed snapshot. The actor remains
    // at its level transform while the root track travels between roofs.
    const auto* clip = runner.sequence();
    npc_clip_ = clip ? clip->object->id : 0;
    npc_time_ = clip ? runner.time() : float(w.time());
    if (clip) npc_pose_ = runner.local_pose();
    return true;
}

bool MeCharacters::skin(AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc) {
    if (!arms || !legs || !npc || pose_.empty()) return false;
    // The live tree already composed parents. Re-composing them here would
    // double every joint rotation, including the camera's EyeJoint.
    build_palette(upper, pose_, placement_, palette_, normals_);
    SkinSegment segments[3] = {
        {&upper, &palette_, &normals_, arms, upper.vertices.size()},
        {&parts[0], &palette_, &normals_, legs, parts[0].vertices.size()},
        {},
    };
    size_t count = 2;
    NpcSlot* slot = nullptr;
    if (visible[0]) {
        // A distant idle Celeste samples her clip at a fixed rate; near the
        // player (or after any placement change) every frame gets a new pose.
        float key = npc_time_;
        const auto root = mat4_point(npc_placement_, npc_clip_ ? npc_pose_.front().pos : Vec3{});
        const float dx = root.x - placement_.m[12];
        const float dy = root.y - placement_.m[13];
        const float dz = root.z - placement_.m[14];
        const bool distant = dx*dx + dy*dy + dz*dz > kNpcNearSq;
        if (distant) key = std::floor(npc_time_ * kNpcFarRate) / kNpcFarRate;
        if (!stage_serial_ || npc_clip_ != stage_clip_ || key != stage_time_ ||
            std::memcmp(&npc_placement_, &stage_placement_, sizeof(Mat4))) {
            // The partner has component-space bones. Matinee and idle
            // supply local transforms, composed in a reusable buffer.
            if (!npc_component_pose_) {
                if (!npc_clip_) alice_pose(npcs[0], stand_, key, true, false, &npc_pose_);
                npc_composed_.resize(npcs[0].bones.size());
                for (size_t i = 0; i < npc_composed_.size(); ++i) {
                    const int parent = npcs[0].bones[i].parent;
                    npc_composed_[i] = parent < 0 ? npc_pose_[i] : xform_mul(npc_composed_[parent], npc_pose_[i]);
                }
            }
            build_palette(npcs[0], npc_component_pose_ ? npc_pose_ : npc_composed_,
                          npc_placement_, npc_palette_, npc_normals_);
            // Full-rate poses normally expire before the next ring slot.
            // Retain the palette for repeated keys, and cache the actual
            // vertices only when several frames can share a distant pose.
            stage_direct_ = !distant;
            if (!stage_direct_) {
                npc_stage_.resize(npcs[0].vertices.size());
                segments[count++] = {&npcs[0], &npc_palette_, &npc_normals_, npc_stage_.data(), npc_stage_.size()};
            }
            stage_time_ = key;
            stage_clip_ = npc_clip_;
            stage_placement_ = npc_placement_;
            ++stage_serial_;
        }
        slot = &npc_slots_[npc_slots_[0].dst == npc ? 0 : npc_slots_[1].dst == npc ? 1 :
                           npc_slots_[0].use <= npc_slots_[1].use ? 0 : 1];
        if (stage_direct_ && (slot->dst != npc || slot->serial != stage_serial_))
            segments[count++] = {&npcs[0], &npc_palette_, &npc_normals_, npc, npcs[0].vertices.size()};
    }
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) total += segments[i].count;
    const size_t half = total / 2;
    // The vertex ranges are disjoint and the palettes are read-only.
    // The render owner joins before submitting this slot to GXM, including on
    // worker failure or the single-lane fallback.
    // Capture one pointer per std::function to fit the inline buffer.
    const auto run = [&](bool first) {
        skin_span(segments, count, first ? 0 : half, first ? half : total);
    };
    workers_->run_auxiliary([&run] { run(true); }, [&run] { run(false); });
    if (slot) {
        if (slot->dst != npc || slot->serial != stage_serial_) {
            if (!stage_direct_) copy_skinned(npc_stage_.data(), npc, npc_stage_.size());
            slot->dst = npc;
            slot->serial = stage_serial_;
        }
        slot->use = ++use_clock_;
    }
    return true;
}
}  // namespace amr::vita
