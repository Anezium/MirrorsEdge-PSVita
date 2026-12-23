#pragma once

#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <chrono>
#include <condition_variable>
#include <mutex>
#endif

namespace amr {

// Host and Vita synchronization for audio workers. Two-way users signal
// work and space separately so a waiter cannot consume its own notification.
class AudioWorkerSync {
public:
#ifdef __vita__
    explicit AudioWorkerSync(bool two_way = false)
        : two_way_(two_way), mutex_(sceKernelCreateMutex("amr_audio_mutex", 0, 0, nullptr)),
          work_(sceKernelCreateSema("amr_audio_work", 0, 0, 1, nullptr)),
          space_(two_way ? sceKernelCreateSema("amr_audio_space", 0, 0, 1, nullptr) : work_) {}
    ~AudioWorkerSync() {
        if (space_ >= 0 && space_ != work_) sceKernelDeleteSema(space_);
        if (work_ >= 0) sceKernelDeleteSema(work_);
        if (mutex_ >= 0) sceKernelDeleteMutex(mutex_);
    }
    bool ok() const { return mutex_ >= 0 && work_ >= 0 && space_ >= 0; }
    void lock() { sceKernelLockMutex(mutex_, 1, nullptr); }
    void unlock() { sceKernelUnlockMutex(mutex_, 1); }
    void signal(bool producer = false) { sceKernelSignalSema(producer ? space_ : work_, 1); }
    bool wait_releasing(bool producer = false, bool timed = false) {
        unlock();
        SceUInt timeout = timed ? 10000 : 20000;
        const int rc = sceKernelWaitSema(producer ? space_ : work_, 1,
                                         two_way_ && !timed ? nullptr : &timeout);
        lock();
        return timed && rc < 0;
    }
private:
    bool two_way_;
    SceUID mutex_, work_, space_;
#else
    explicit AudioWorkerSync(bool = false) {}
    bool ok() const { return true; }
    void lock() { mutex_.lock(); }
    void unlock() { mutex_.unlock(); }
    void signal(bool producer = false) { (producer ? space_ : work_).notify_all(); }
    bool wait_releasing(bool producer = false, bool timed = false) {
        std::unique_lock<std::mutex> guard(mutex_, std::adopt_lock);
        auto& cv = producer ? space_ : work_;
        if (!timed) cv.wait(guard);
        const bool timeout = timed && cv.wait_for(guard, std::chrono::milliseconds(10)) ==
                                      std::cv_status::timeout;
        guard.release();
        return timeout;
    }
private:
    std::mutex mutex_;
    std::condition_variable work_, space_;
#endif
};

}  // namespace amr
