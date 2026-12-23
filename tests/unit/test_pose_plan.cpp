// The plan of a pose gives the same bytes for a few bones as for all of them.
#include <cstring>
#include <thread>

#include "core/animtree.h"
#include "core/detmath.h"
#include "core/drawn_poses.h"
#include "core/pose_plan.h"
#include "test.h"

using namespace amr;

namespace {
constexpr int kBones = 70;  // more than one word of a BoneSet

struct Rig {
    SkelMesh mesh;
    AnimSequence sequences[3];
    std::vector<SeqBinding> clips;
    std::vector<float> aim_poses;
    BoneMask mask;
    PosePlan plan;
    uint32_t seed = 7;

    float number() {
        seed = seed * 1664525u + 1013904223u;
        return float(int(seed >> 16) - 32768) / 32768.f;
    }
    Quat turn() { return quat_normalize({number(), number(), number(), number() + 2.f}); }

    int clip(int which, float time) {
        ClipPose pose;
        pose.clip = &clips[size_t(which)];
        pose.mesh = pose.reference = &mesh;
        pose.time = time;
        pose.length = 1.f;
        pose.looping = true;
        if (which == 1) pose.options[0] = pose.options[1] = 1;
        plan.clips.push_back(pose);
        return int(plan.clips.size()) - 1;
    }
    PosePlan::Step& step(PosePlan::Do what, int into, float weight, int index = 0) {
        plan.steps.push_back({what, int16_t(into)});
        plan.steps.back().weight = weight;
        plan.steps.back().index = int16_t(index);
        return plan.steps.back();
    }

    Rig() {
        for (int b = 0; b < kBones; ++b) {
            SkelBone bone;
            bone.name = "b" + std::to_string(b);
            bone.parent = b ? (b - 1) / 2 : -1;
            bone.ref = {turn(), {number(), number(), number()}};
            mesh.bones.push_back(bone);
        }
        for (auto& sequence : sequences) {
            sequence.pc_keys = true;
            sequence.tracks.resize(kBones);
            for (auto& track : sequence.tracks)
                for (int key = 0; key < 4; ++key) {
                    track.pos.push_back({number(), number(), number()});
                    track.rot.push_back(turn());
                }
            auto& entry = clips.emplace_back(sequence);
            for (int b = 0; b <= kBones; ++b) entry.bone_track_offsets.push_back(b);
            for (int b = 0; b < kBones; ++b) entry.bone_tracks.push_back(b);
        }
        for (int b = 0; b < kBones; ++b) {
            mask.weight.push_back(b % 3 == 0 ? 0.f : b % 3 == 1 ? 1.f : .4f);
            if (b % 3 == 0) mask.none.set(size_t(b));
            if (b % 3 == 1) mask.all.set(size_t(b));
        }
        plan.mesh = plan.reference = &mesh;
        plan.poses = 4;
        plan.legs.push_back({0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 5, 6, 7, 1});
        // The base, turned by an aim, under a mask that keeps bone 4 at rest.
        step(PosePlan::Do::Clip, 2, .25f, clip(0, .3f)).link = 0;
        step(PosePlan::Do::Clip, 2, .75f, clip(1, .6f));
        for (int i = 0; i < 9 * 7; ++i) aim_poses.push_back(i % 7 == 3 ? .9f : number() * .2f);
        for (int x = 0; x < 3; ++x)
            for (int y = 0; y < 3; ++y) plan.aim_layout.pose[x][y] = (x * 3 + y) * 7 * int(sizeof(float));
        plan.aim_layout.move = 4 * int(sizeof(float));
        auto bones = std::make_shared<std::vector<AimBone>>();
        const auto* poses = reinterpret_cast<const uint8_t*>(aim_poses.data());
        *bones = {{0, -1, nullptr}, {1, 0, poses}, {4, 1, poses}, {9, 2, poses}};
        AimPose aim;
        aim.at[0] = -.3f;
        aim.at[1] = .6f;
        aim.bones = bones;
        plan.aims.push_back(aim);
        step(PosePlan::Do::Aim, 1, 1.f).a = 2;
        const size_t hide = plan.steps.size();
        step(PosePlan::Do::Hide, 3, 0.f, 4);
        step(PosePlan::Do::Clip, 3, 1.f, clip(2, .9f));
        plan.steps[hide].link = int16_t(plan.steps.size());
        step(PosePlan::Do::Bind, 3, 1.f, 4);
        auto& both = step(PosePlan::Do::Mask, 0, .5f);
        both.a = 1;
        both.b = 3;
        both.child2 = 1.f;
        both.mask = &mask;
        step(PosePlan::Do::Clip, 0, .5f, clip(0, .8f));
    }
};
}  // namespace

TEST(pose_plan_gives_a_bone_alone_the_bytes_of_the_whole_pose) {
    Rig rig;
    PoseWork whole_work, work;
    std::vector<BoneXform> whole(kBones), alone(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), whole_work, whole.data());
    for (size_t b = 0; b < kBones; ++b) {
        BoneSet one;
        one.set(b);
        evaluate_pose(rig.plan, one, work, alone.data());
        CHECK(!std::memcmp(&whole[b], &alone[b], sizeof alone[b]));
    }
    // Two halves, the second after the first has used the same memory.
    BoneSet half;
    for (size_t b = 0; b < kBones; b += 2) half.set(b);
    std::fill(alone.begin(), alone.end(), BoneXform{});
    evaluate_pose(rig.plan, half, work, alone.data());
    evaluate_pose(rig.plan, BoneSet::first(kBones).without(half), work, alone.data());
    CHECK(!std::memcmp(whole.data(), alone.data(), kBones * sizeof(BoneXform)));
}

// 00CF8D40: the bones at the edge of a mask turn in the space of the body, so
// the chest of an aiming guard does not swing with the hips of his run.
TEST(pose_plan_mask_mixes_rotations_in_the_space_of_the_body) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> local(kBones), run, aim, both;
    const auto body = [&](std::vector<BoneXform>& out) {
        evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
        compose_pose(rig.mesh, local, out);
    };
    const auto same = [](const Quat& a, const Quat& b) {
        return std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) > 1.f - 1e-5f;
    };
    const auto only = [&](int which) {
        rig.plan.clear();
        rig.plan.poses = 1;
        rig.step(PosePlan::Do::Clip, 0, 1.f, rig.clip(which, .3f));
    };
    only(0);
    body(run);
    only(2);
    body(aim);
    // Bone 5 is the spine: everything below it, from the second clip.
    BoneMask mask;
    std::vector<bool> chest(kBones);
    for (int b = 0; b < kBones; ++b) {
        chest[size_t(b)] = b == 5 || (b && chest[size_t(rig.mesh.bones[size_t(b)].parent)]);
        mask.weight.push_back(chest[size_t(b)] ? 1.f : 0.f);
        (chest[size_t(b)] ? mask.all : mask.none).set(size_t(b));
    }
    rig.plan.clear();
    rig.plan.poses = 3;
    rig.step(PosePlan::Do::Clip, 1, 1.f, rig.clip(0, .3f));
    rig.step(PosePlan::Do::Clip, 2, 1.f, rig.clip(2, .3f));
    auto& mix = rig.step(PosePlan::Do::Mask, 0, 1.f);
    mix.a = 1;
    mix.b = 2;
    mix.mask = &mask;
    for (const float child2 : {1.f, .4f}) {
        mix.child2 = child2;
        mask.body.clear();
        body(both);
        CHECK(!same(both[5].rot, anim_rotation(run[5].rot, aim[5].rot, child2, true)));  // bForceLocalSpaceBlend
        CHECK(mask.set_body({0, 2, 5}, rig.mesh));
        CHECK(!mask.turned.has(0) && !mask.turned.has(2) && mask.turned.has(5));
        body(both);
        for (size_t b = 0; b < kBones; ++b) {
            if (!chest[b]) CHECK(same(both[b].rot, run[b].rot));
            else if (child2 == 1.f) CHECK(same(both[b].rot, aim[b].rot));
        }
        CHECK(same(both[5].rot, anim_rotation(run[5].rot, aim[5].rot, child2, true)));
    }
    // The place of the bone is still mixed against its parent.
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
    PoseSampler sampler{.3f, 1.f, true, true};
    BoneXform from, to;
    sampler.sample(rig.sequences[0].tracks[5], 5, from);
    sampler.sample(rig.sequences[2].tracks[5], 5, to);
    CHECK_NEAR(local[5].pos.x, from.pos.x + (to.pos.x - from.pos.x) * .4f, 1e-5);
    // A list that lacks a parent, or a bone of another skeleton, is refused whole.
    CHECK(!mask.set_body({0, 5}, rig.mesh) && mask.body.empty() && !mask.turned.any());
    CHECK(!mask.set_body({0, 200}, rig.mesh) && mask.body.empty());
}

TEST(pose_plan_gives_a_bone_alone_the_same_bytes_in_the_space_of_the_body) {
    Rig rig;
    CHECK(rig.mask.set_body({0, 1, 2, 4, 9}, rig.mesh));
    PoseWork whole_work, work;
    std::vector<BoneXform> whole(kBones), alone(kBones);
    for (auto& step : rig.plan.steps) {
        if (step.what != PosePlan::Do::Mask) continue;
        for (const float child2 : {1.f, .7f, 1e-6f, 0.f}) {
            step.child2 = child2;
            evaluate_pose(rig.plan, BoneSet::first(kBones), whole_work, whole.data());
            for (size_t b = 0; b < kBones; ++b) {
                BoneSet one;
                one.set(b);
                evaluate_pose(rig.plan, one, work, alone.data());
                CHECK(!std::memcmp(&whole[b], &alone[b], sizeof alone[b]));
            }
        }
    }
}

TEST(pose_plan_hides_only_the_branch_behind_the_node) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> before(kBones), after(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, before.data());
    for (auto& key : rig.sequences[2].tracks[4].pos) key = {9, 9, 9};  // hidden, bone 4 of clip 2
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, after.data());
    CHECK(!std::memcmp(before.data(), after.data(), kBones * sizeof(BoneXform)));
    for (auto& key : rig.sequences[2].tracks[7].pos) key = {9, 9, 9};  // seen through the mask
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, after.data());
    for (size_t b = 0; b < kBones; ++b)
        CHECK_EQ(std::memcmp(&before[b], &after[b], sizeof(BoneXform)) != 0, b == 7);
}

TEST(pose_plan_discards_the_root_and_swings_the_first_bone) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> plain(kBones), out(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, plain.data());
    rig.plan.discard_root = true;
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, out.data());
    CHECK(!std::memcmp(&out[0], &rig.mesh.bones[0].ref, sizeof out[0]));
    CHECK(!std::memcmp(&out[1], &plain[1], sizeof out[1] * (kBones - 1)));
    rig.plan.swings = true;
    rig.plan.swing.grip = 1.f;
    rig.plan.swing.grip_shift = {0, 0, 3};
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, out.data());
    const auto& ref = rig.mesh.bones[0].ref;
    const auto shift = quat_rotate(ref.rot, {0, 0, 3});
    CHECK_EQ(out[0].pos.z, ref.pos.z + shift.z);
    CHECK(!std::memcmp(&out[1], &plain[1], sizeof out[1] * (kBones - 1)));
}

TEST(pose_plan_turns_one_bone_in_the_order_of_the_controls) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> plain(kBones), out(kBones), alone(kBones);
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, plain.data());
    const Quat first = quat_from_rot({0, 4000, 0}), second = quat_from_rot({0, 0, 9000});
    rig.plan.turns = {{2, first, 1.f}, {2, second, 1.f}};
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, out.data());
    const auto want = quat_mul(quat_mul(plain[2].rot, first), second);
    CHECK(!std::memcmp(&out[2].rot, &want, sizeof want));
    CHECK(!std::memcmp(&out[2].pos, &plain[2].pos, sizeof out[2].pos));
    for (size_t b = 0; b < kBones; ++b) CHECK(b == 2 || !std::memcmp(&out[b], &plain[b], sizeof out[b]));
    // Asked alone it is the same bone, and a question about another bone leaves it.
    BoneSet one;
    one.set(2);
    evaluate_pose(rig.plan, one, work, alone.data());
    CHECK(!std::memcmp(&alone[2], &out[2], sizeof out[2]));
    BoneSet other;
    other.set(1);
    evaluate_pose(rig.plan, other, work, alone.data());
    CHECK(!std::memcmp(&alone[2], &out[2], sizeof out[2]));
    rig.plan.clear();
    CHECK(rig.plan.turns.empty());
}

// The poses of a picture, taken by the render job and by a game thread that needs them done.
TEST(drawn_poses_are_the_same_on_whichever_thread) {
    Rig rig;
    PoseWork work;
    std::vector<BoneXform> local(kBones), pose;
    const auto now = [&] {
        evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
        compose_pose(rig.mesh, local, pose);
        return pose;
    };
    DrawnPoses drawn;
    constexpr size_t kCast = 5;
    for (int picture = 0; picture < 200; ++picture) {
        std::vector<BoneXform> out[kCast], want[kCast];
        const size_t cast = size_t(picture) % (kCast + 1);
        for (size_t i = 0; i < cast; ++i) {
            rig.plan.clips[0].time = float(picture * 7 + int(i)) * .003f;
            want[i] = now();
            drawn.add(rig.plan, out[i]);
            CHECK_EQ(out[i].size(), size_t(kBones));
        }
        std::thread render([&] {
            detmath::configure_fp();
            drawn.finish();
        });
        rig.plan.clips[0].time = 0.f;  // the tree goes on
        if (picture % 3) PlanReader::settle_all();
        if (picture % 3 == 1)
            for (size_t i = 0; i < cast; ++i) CHECK(!std::memcmp(out[i].data(), want[i].data(), kBones * sizeof(BoneXform)));
        render.join();
        for (size_t i = 0; i < cast; ++i) CHECK(!std::memcmp(out[i].data(), want[i].data(), kBones * sizeof(BoneXform)));
    }
}

TEST(drawn_poses_never_wait_for_a_render_job) {
    Rig rig;
    std::vector<BoneXform> out;
    {
        DrawnPoses drawn;
        drawn.add(rig.plan, out);
        const PosePlan before = rig.plan;
        rig.plan.clear();
        drawn.settle();
        rig.plan = before;
    }
    PoseWork work;
    std::vector<BoneXform> local(kBones), want;
    evaluate_pose(rig.plan, BoneSet::first(kBones), work, local.data());
    compose_pose(rig.mesh, local, want);
    CHECK(!std::memcmp(out.data(), want.data(), kBones * sizeof(BoneXform)));
    PlanReader::settle_all();  // the reader is gone
}
