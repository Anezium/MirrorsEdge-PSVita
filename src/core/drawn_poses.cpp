#include "drawn_poses.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <thread>
#endif

namespace amr {

#ifdef __vita__
bool drawn_poses_slow = false;
#else
bool drawn_poses_slow = std::getenv("ME_DRAWN_POSES_SLOW") != nullptr;
DrawnPoses::Check DrawnPoses::check;
DrawnPoses::Check::~Check() {
    if (on) std::printf("ME_CHECK_DRAWN_POSES poses=%llu bones=%llu wrong=%llu on_game_thread=%llu\n",
                        (unsigned long long)poses, (unsigned long long)bones, (unsigned long long)wrong,
                        (unsigned long long)settled);
}
#endif

void DrawnPoses::add(const PosePlan& plan, std::vector<BoneXform>& out) {
    if (done_.load(std::memory_order_acquire) == count_) {
        count_ = 0;
        done_.store(0, std::memory_order_relaxed);
    }
    if (count_ == jobs_.size()) jobs_.push_back(std::make_unique<Job>());
    auto& job = *jobs_[count_++];
    job.plan = plan;
    job.out = &out;
    out.resize(plan.mesh->bones.size());
    job.taken.store(false, std::memory_order_release);
#ifndef __vita__
    if (check.on) {
        game_work_.local.resize(out.size());
        evaluate_pose(plan, BoneSet::first(out.size()), game_work_.pose, game_work_.local.data());
        compose_pose(*plan.mesh, game_work_.local, job.expected);
    }
#endif
}

void DrawnPoses::run(Work& work) {
    if (done_.load(std::memory_order_acquire) == count_) return;
    for (size_t i = 0; i < count_; ++i) {
        auto& job = *jobs_[i];
        if (job.taken.exchange(true, std::memory_order_acq_rel)) continue;
        const auto& mesh = *job.plan.mesh;
        work.local.resize(mesh.bones.size());
        evaluate_pose(job.plan, BoneSet::first(work.local.size()), work.pose, work.local.data());
        compose_pose(mesh, work.local, *job.out);
#ifndef __vita__
        if (check.on) {
            ++check.poses;
            check.bones += job.out->size();
            for (size_t b = 0; b < job.out->size(); ++b)
                check.wrong += std::memcmp(&(*job.out)[b], &job.expected[b], sizeof(BoneXform)) != 0;
            check.settled += &work == &game_work_;
        }
#endif
        done_.fetch_add(1, std::memory_order_release);
    }
    // The other thread is inside its last pose, a fraction of a millisecond.
    while (done_.load(std::memory_order_acquire) != count_) {
#ifdef __vita__
        sceKernelDelayThread(20);
#else
        std::this_thread::yield();
#endif
    }
}

}  // namespace amr
