#include "pose_plan.h"

#include <algorithm>
#include <cstring>

#include "animtree.h"

namespace amr {

namespace {
// Never destroyed: a static owner can go after it.
std::vector<PlanReader*>& readers() {
    static auto& list = *new std::vector<PlanReader*>;
    return list;
}
}  // namespace
PlanReader::PlanReader() { readers().push_back(this); }
PlanReader::~PlanReader() {
    auto& list = readers();
    list.erase(std::remove(list.begin(), list.end(), this), list.end());
}
void PlanReader::settle_all() {
    for (auto* reader : readers()) reader->settle();
}

BoneXform ClipPose::root_at(float t) const {
    const size_t root_bone = size_t(mesh->root_motion_bone);
    BoneXform r = root_bone < mesh->bones.size() ? reference->bones[root_bone].ref : BoneXform{};
    if (root_bone + 1 < clip->bone_track_offsets.size())
        for (int ti = clip->bone_track_offsets[root_bone]; ti < clip->bone_track_offsets[root_bone + 1]; ++ti) {
            const int track = clip->bone_tracks[size_t(ti)];
            if (size_t(track) < clip->seq.tracks.size())
                sample_track(clip->seq.tracks[size_t(track)], t, length, looping, &r.pos, &r.rot,
                             clip->seq.basis(root_bone));
        }
    return r;
}

BoneXform ClipPose::bone(size_t b, PoseSampler& sampler, const float (*m)[4]) const {
    BoneXform x = reference->bones[b].ref;
    if (b + 1 >= clip->bone_track_offsets.size()) return x;
    for (int ti = clip->bone_track_offsets[b]; ti < clip->bone_track_offsets[b + 1]; ++ti) {
        const int t = clip->bone_tracks[size_t(ti)];
        if (size_t(t) >= clip->seq.tracks.size()) continue;
        sampler.sample(clip->seq.tracks[size_t(t)], b, x);
    }
    // UAnimNodeSequence root bone handling: RBA_Default (0) keeps the
    // animated root, RBA_Discard (1) and RBA_Translate (2) lock that axis
    // to the first frame, and RBA_Translate also extracts the delta from
    // PreviousTime to CurrentTime as root motion (in component axes,
    // through the mesh RotOrigin). The root-motion bone is RefBox on a
    // mesh with bUseRefBoxBone (SPEC-W1-vorpal-slide-and-pose), else 0.
    if (b == size_t(mesh->root_motion_bone) && still) x.rot = root_at(0.0f).rot;
    if (b == size_t(mesh->root_motion_bone) && (options[0] || options[1] || options[2])) {
        const auto initial = root_at(0.0f);
        const Vec3 first = quat_rotate(mesh_to_comp, initial.pos);
        Vec3 current = quat_rotate(mesh_to_comp, x.pos);
        if (options[0]) current.x = first.x;
        if (options[1]) current.y = first.y;
        if (options[2]) current.z = first.z;
        x.pos = quat_rotate(comp_to_mesh, current);
    }
    if (b == 1 && m)  // 00D053D0: the hips, only their place
        x.pos = {x.pos.x * m[0][0] + x.pos.y * m[1][0] + x.pos.z * m[2][0] + m[3][0],
                 x.pos.x * m[0][1] + x.pos.y * m[1][1] + x.pos.z * m[2][1] + m[3][1],
                 x.pos.x * m[0][2] + x.pos.y * m[1][2] + x.pos.z * m[2][2] + m[3][2]};
    return x;
}

void AimPose::apply(const AimLayout& layout, const SkelMesh& reference, const BoneSet* wanted, PoseAcc& pose,
                    std::vector<BoneXform>& comp) const {
    const int column = at[0] >= 0.f, row = at[1] >= 0.f;
    const float across = at[0] >= 0.f ? at[0] : at[0] + 1.f, up = at[1] >= 0.f ? at[1] : at[1] + 1.f;
    const auto mix = [](const BoneXform& a, const BoneXform& b, float t) {
        const float s = 1.f - t;
        const float k = a.rot.x*b.rot.x + a.rot.y*b.rot.y + a.rot.z*b.rot.z + a.rot.w*b.rot.w < 0.f ? -s : s;
        BoneXform m;
        m.rot = {a.rot.x*k + b.rot.x*t, a.rot.y*k + b.rot.y*t, a.rot.z*k + b.rot.z*t, a.rot.w*k + b.rot.w*t};
        m.pos = {a.pos.x*s + b.pos.x*t, a.pos.y*s + b.pos.y*t, a.pos.z*s + b.pos.z*t};
        return m;
    };
    const auto& list = *bones;
    comp.resize(list.size());
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& entry = list[i];
        if (wanted && !wanted->has(entry.bone)) continue;
        const auto local = pose.bone(entry.bone, reference.bones[entry.bone].ref);
        const auto* parent = entry.parent >= 0 ? &comp[size_t(entry.parent)] : nullptr;
        comp[i] = parent ? xform_mul(*parent, local) : local;
        if (!entry.poses) continue;
        const auto corner = [&](int x, int y) {
            const uint8_t* from = entry.poses + layout.pose[x][y];
            BoneXform one;
            std::memcpy(&one.rot, from + layout.turn, sizeof one.rot);
            std::memcpy(&one.pos, from + layout.move, sizeof one.pos);
            return one;
        };
        const auto change = mix(mix(corner(column, row), corner(column + 1, row), across),
                                mix(corner(column, row + 1), corner(column + 1, row + 1), across), up);
        if (change.rot.w * change.rot.w < 1.f)
            comp[i].rot = quat_normalize(quat_mul(quat_normalize(change.rot), comp[i].rot));
        comp[i].pos = {comp[i].pos.x + change.pos.x, comp[i].pos.y + change.pos.y, comp[i].pos.z + change.pos.z};
        BoneXform to = comp[i];
        if (parent) {
            const Quat back{-parent->rot.x, -parent->rot.y, -parent->rot.z, parent->rot.w};
            to.rot = quat_mul(back, comp[i].rot);
            to.pos = quat_rotate(back, {comp[i].pos.x - parent->pos.x, comp[i].pos.y - parent->pos.y,
                                        comp[i].pos.z - parent->pos.z});
        }
        pose.pos[entry.bone] = to.pos;
        pose.rot[entry.bone] = to.rot;
        pose.weight[entry.bone] = 1.f;
    }
}

BoneXform mask_bone(const PoseAcc& a, const PoseAcc& b, size_t bone, const BoneXform& reference, float child2,
                    const std::vector<float>& weight, bool pc) {
    float per = child2;
    if (bone < weight.size()) per = child2 * weight[bone];
    if (pc && (per == 0.f || per == 1.f)) return (per == 0.f ? a : b).bone(bone, reference);
    const BoneXform xa = a.bone(bone, reference);
    const BoneXform xb = b.bone(bone, reference);
    BoneXform x;
    x.pos = Vec3{xa.pos.x + (xb.pos.x - xa.pos.x) * per,
                 xa.pos.y + (xb.pos.y - xa.pos.y) * per,
                 xa.pos.z + (xb.pos.z - xa.pos.z) * per};
    x.rot = quat_slerp(xa.rot, xb.rot, per);
    return x;
}

void BoneTurn::apply(BoneXform& bone) const {
    // GOG D134C0, D1B74C: space 4 inverts the current SpaceBase.
    // The non-additive branch multiplies BoneRotation by its
    // inverse (UE row vectors), preserving the bone origin.
    const auto target = quat_mul(bone.rot, turn);
    // D1ECE6..D1EE9D blends along the short arc and normalizes.
    bone.rot = strength >= 1.f ? target : anim_rotation(bone.rot, target, strength, true);
}

void SwingPose::apply(BoneXform& bone, const Quat& comp_to_mesh) const {
    auto add_translation = [&](Vec3 offset, float alpha) {
        bone.pos.x += offset.x * alpha;
        bone.pos.y += offset.y * alpha;
        bone.pos.z += offset.z * alpha;
    };
    if (strength > 0.f) {
        BoneTurn{0, quat_from_rot(turn), strength}.apply(bone);
        // D1361A..D1375C adds a direction (w=0). D1B6D0..D1B7B8
        // cancels the owner transform and strips scale. Undo the
        // component rotation, then the import basis, in that order.
        if (shift.x || shift.y || shift.z) {
            Vec3 local = shift;
            if (component.pitch || component.yaw || component.roll) {
                const auto q = quat_from_rot(component);
                local = quat_rotate({-q.x, -q.y, -q.z, q.w}, shift);
            }
            add_translation(quat_rotate(comp_to_mesh, local), std::min(strength, 1.f));
        }
    }
    // TdMove_Swing.StartMove @38 sets the grip in bone space. The next
    // control uses the resulting root rotation and its own blend weight.
    if (grip > 0.f) add_translation(quat_rotate(bone.rot, grip_shift), std::min(grip, 1.f));
}

void PosePlan::clear() {
    steps.clear();
    clips.clear();
    aims.clear();
    legs.clear();
    turns.clear();
    poses = 0;
    discard_root = swings = false;
}

namespace {
// Which bones each step has to give. A mask passes a bone it takes whole to one
// side only, so the other side never samples it.
void ask_steps(const PosePlan& plan, const BoneSet& bones, PoseWork& work) {
    work.wanted.assign(size_t(plan.poses), {});
    work.steps.resize(plan.steps.size());
    work.wanted[0] = bones;
    for (size_t s = plan.steps.size(); s-- > 0;) {
        const auto& step = plan.steps[s];
        auto& result = work.wanted[size_t(step.into)];
        auto& wanted = work.steps[s];
        wanted = result;
        switch (step.what) {
        case PosePlan::Do::Clip:
            break;
        case PosePlan::Do::Mask: {
            auto &a = work.wanted[size_t(step.a)], &b = work.wanted[size_t(step.b)];
            if (step.child2 != 0.f) b.add(wanted.without(step.mask->none));
            a.add(step.child2 == 1.f ? wanted.without(step.mask->all) : wanted);
            break;
        }
        case PosePlan::Do::Aim: {
            auto from = wanted;
            const auto& list = *plan.aims[size_t(step.index)].bones;
            for (size_t i = list.size(); i-- > 0;)
                if (list[i].parent >= 0 && from.has(list[i].bone)) from.set(list[size_t(list[i].parent)].bone);
            work.wanted[size_t(step.a)] = from;
            break;
        }
        // Between the two, what the branch gives to this bone is thrown away.
        case PosePlan::Do::Bind:
            result.clear(size_t(step.index));
            break;
        case PosePlan::Do::Hide:
            if (step.link >= 0 && work.steps[size_t(step.link)].has(size_t(step.index))) result.set(size_t(step.index));
            break;
        }
    }
}
}  // namespace

void evaluate_pose(const PosePlan& plan, const BoneSet& bones, PoseWork& work, BoneXform* out) {
    ask_steps(plan, bones, work);
    const auto& reference = plan.reference->bones;
    while (work.poses.size() < size_t(plan.poses)) work.poses.push_back(std::make_unique<PoseAcc>());
    for (size_t i = 0; i < size_t(plan.poses); ++i)
        if (work.wanted[i].any() || !i) work.poses[i]->reset(reference.size());
    for (size_t s = 0; s < plan.steps.size(); ++s) {
        const auto& step = plan.steps[s];
        const auto& wanted = work.steps[s];
        if (!wanted.any()) continue;
        auto& into = *work.poses[size_t(step.into)];
        switch (step.what) {
        case PosePlan::Do::Clip: {
            const auto& clip = plan.clips[size_t(step.index)];
            auto sampler = clip.sampler();
            const float (*legs)[4] = step.link < 0 ? nullptr :
                reinterpret_cast<const float (*)[4]>(plan.legs[size_t(step.link)].data());
            wanted.each([&](size_t b) {
                const auto x = clip.bone(b, sampler, legs);
                into.add_bone(b, x.pos, x.rot, step.weight);
            });
            break;
        }
        case PosePlan::Do::Mask: {
            const auto &a = *work.poses[size_t(step.a)], &other = *work.poses[size_t(step.b)];
            wanted.each([&](size_t b) {
                const auto x = mask_bone(a, other, b, reference[b].ref, step.child2, step.mask->weight, true);
                into.add_bone(b, x.pos, x.rot, step.weight);
            });
            break;
        }
        case PosePlan::Do::Aim: {
            auto& from = *work.poses[size_t(step.a)];
            plan.aims[size_t(step.index)].apply(plan.aim_layout, *plan.reference, &work.wanted[size_t(step.a)], from, work.aim);
            wanted.each([&](size_t b) {
                const auto x = from.bone(b, reference[b].ref);
                into.add_bone(b, x.pos, x.rot, step.weight);
            });
            break;
        }
        case PosePlan::Do::Bind:
            if (wanted.has(size_t(step.index))) {
                const auto& x = reference[size_t(step.index)].ref;
                into.add_bone(size_t(step.index), x.pos, x.rot, step.weight);
            }
            break;
        case PosePlan::Do::Hide:
            break;
        }
    }
    const auto& result = *work.poses[0];
    const size_t root = size_t(plan.mesh->root_motion_bone);
    bones.each([&](size_t b) {
        out[b] = plan.discard_root && b == root ? reference[b].ref : result.bone(b, reference[b].ref);
        if (!b && plan.swings) plan.swing.apply(out[b], plan.comp_to_mesh);
    });
    for (const auto& turn : plan.turns)
        if (bones.has(turn.bone)) turn.apply(out[turn.bone]);
}

void compose_pose(const SkelMesh& mesh, const std::vector<BoneXform>& local, std::vector<BoneXform>& out) {
    out.assign(local.size(), BoneXform{});
    for (size_t i = 0; i < local.size(); ++i) {
        const int parent = mesh.bones[i].parent;
        out[i] = parent >= 0 && size_t(parent) < i ? xform_mul(out[size_t(parent)], local[i]) : local[i];
    }
}

}  // namespace amr
