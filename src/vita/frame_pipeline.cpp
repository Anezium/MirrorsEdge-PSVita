#include "core/native_thread.h"
#include "vita/frame_pipeline.h"
#include "core/detmath.h"
#include <atomic>
#include <exception>
#include <stdexcept>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif
namespace amr { namespace vita {
namespace {
class Signal {
public:
#ifdef __vita__
    Signal() : id(sceKernelCreateSema("amr_frame", 0, 0, 1, nullptr)) {
        if (id < 0) throw std::runtime_error("pipeline semaphore unavailable");
    }
    ~Signal() { sceKernelDeleteSema(id); }
    void post() { sceKernelSignalSema(id, 1); }
    void wait() { sceKernelWaitSema(id, 1, nullptr); }
private:
    SceUID id;
#else
    void post() { std::lock_guard<std::mutex> lock(m); ready = true; cv.notify_one(); }
    void wait() { std::unique_lock<std::mutex> lock(m); cv.wait(lock, [&] { return ready; }); ready = false; }
private:
    std::mutex m;
    std::condition_variable cv;
    bool ready = false;
#endif
};
}
struct FramePipeline::Impl {
    Signal wake, done;
    std::atomic<bool> stop{false}, published{false}, completed{false};
    std::function<void()> work;
    std::exception_ptr error;
    bool pending = false;
#ifdef __vita__
    SceUID thread = -1;
    static int entry(SceSize, void* arg) { NativeThreadScope cleanup; (**static_cast<Impl**>(arg)).loop(); return 0; }
#else
    std::thread thread;
#endif
    Impl() {
#ifdef __vita__
        thread = sceKernelCreateThread("amr_render", entry, 0x10000100,
            256 * 1024, 0, SCE_KERNEL_CPU_MASK_USER_ALL, nullptr);
        if (thread < 0) throw std::runtime_error("pipeline thread unavailable");
        auto self = this;
        if (sceKernelStartThread(thread, sizeof self, &self) < 0) {
            sceKernelDeleteThread(thread);
            throw std::runtime_error("pipeline thread start failed");
        }
#else
        thread = std::thread([this] { loop(); });
#endif
    }
    void loop() {
        detmath::configure_fp();
        for (;;) {
            wake.wait();
            if (stop.load(std::memory_order_acquire)) break;
            if (!published.exchange(false, std::memory_order_acquire)) continue;
            try { work(); } catch (...) { error = std::current_exception(); }
            work = {};
            completed.store(true, std::memory_order_release);
            done.post();
        }
    }
    void wait() {
        if (!pending) return;
        done.wait();
        while (!completed.load(std::memory_order_acquire)) {}
        pending = false;
        auto failure = error; error = nullptr;
        if (failure) std::rethrow_exception(failure);
    }
    ~Impl() {
        try { wait(); } catch (...) {} // explicit wait/call reports failures
        stop.store(true, std::memory_order_release); wake.post();
#ifdef __vita__
        sceKernelWaitThreadEnd(thread, nullptr, nullptr); sceKernelDeleteThread(thread);
#else
        thread.join();
#endif
    }
};
FramePipeline::FramePipeline(bool enabled) { if (enabled) impl_.reset(new Impl); }
FramePipeline::~FramePipeline() = default;
void FramePipeline::wait() { if (impl_) impl_->wait(); }
bool FramePipeline::busy() const {
    return impl_ && impl_->pending && !impl_->completed.load(std::memory_order_acquire);
}
void FramePipeline::submit(std::function<void()> work) {
    if (!impl_) { work(); return; }
    impl_->wait();
    impl_->work = std::move(work); impl_->pending = true;
    impl_->completed.store(false, std::memory_order_relaxed);
    impl_->published.store(true, std::memory_order_release); impl_->wake.post();
}
} }
