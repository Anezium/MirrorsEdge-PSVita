#include "core/native_thread.h"
#include "async_package_loader.h"
#include "body_blob.h"
#include "activation_bundle.h"
#include "detmath.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <stdexcept>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace amr {
namespace {
uint64_t now() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
class Signal {
public:
#ifdef __vita__
    Signal() {
        id = sceKernelCreateSema("amr_pkg", 0, 0, 1, nullptr);
        if (id < 0) throw std::runtime_error("package loader semaphore");
    }
    ~Signal() { sceKernelDeleteSema(id); }
    void post() { sceKernelSignalSema(id, 1); }
    void wait() { sceKernelWaitSema(id, 1, nullptr); }
    SceUID id;
#else
    void post() { std::lock_guard<std::mutex> lock(mutex); ready = true; changed.notify_one(); }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [&] { return ready; }); ready = false;
    }
    std::mutex mutex;
    std::condition_variable changed;
    bool ready = false;
#endif
};
bool safe(const std::string& s) {
    return !s.empty() && s.find_first_not_of(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
}
}
struct AsyncPackageLoader::Impl {
    Signal wake, done;
    std::atomic<bool> stop{false}, published{false}, completed{false};
    bool pending = false, cancelled = false;
    std::string directory, pack_id, level;
    size_t window;
    bool blobs;
    BundleConfig bundles=bundle_config();
    std::unique_ptr<NameTable> local_names;
    Result result;
    uint64_t previous_finish=0, busy_declines=0;
#ifdef __vita__
    SceUID thread = -1;
    static int entry(SceSize, void* arg) { NativeThreadScope cleanup; (**static_cast<Impl**>(arg)).loop(); return 0; }
#else
    std::thread thread;
    unsigned delay_us = 0;
#endif
    Impl(std::string dir, std::string id)
        : directory(std::move(dir)), pack_id(std::move(id)),
          window(package_read_window_bytes()), blobs(package_body_blob_enabled()) {
#ifdef __vita__
        // Default160 +16 =176, within the supported user range 64..191.
        thread = sceKernelCreateThread("amr_package", entry, 0x10000110, 256*1024,
                                       0, SCE_KERNEL_CPU_MASK_USER_2, nullptr);
        if (thread < 0) throw std::runtime_error("package loader create rc " + std::to_string(int(thread)));
        auto self = this;
        if (sceKernelStartThread(thread, sizeof self, &self) < 0) {
            sceKernelDeleteThread(thread); throw std::runtime_error("package loader start");
        }
#else
        if (const char* delay = std::getenv("AMR_ASYNC_DELAY_US"))
            delay_us = unsigned(std::min(500000, std::max(0, std::atoi(delay))));
        thread = std::thread([this] { loop(); });
#endif
    }
    void wait() {
        if (!pending) return;
        done.wait();
        if (!completed.load(std::memory_order_acquire)) throw std::runtime_error("package publication");
        pending = false;
    }
    ~Impl() {
        wait(); stop.store(true, std::memory_order_release); wake.post();
#ifdef __vita__
        sceKernelWaitThreadEnd(thread, nullptr, nullptr); sceKernelDeleteThread(thread);
#else
        thread.join();
#endif
    }
    void read() {
        local_names = std::make_unique<NameTable>();
        PrivateNames scope(*local_names);
        const auto io = io_counters();
        const auto bytes = package_disk_bytes(), reads = package_disk_reads(), begin = now();
        result.package = Package::load_file(directory + "/" + level + ".upk", Package::Mode::kStream, &result.error);
        const auto opened = now(); result.open_us = opened - begin;
        if (result.package && !result.package->prepare_tags(&result.error, kBudget)) result.package.reset();
        result.tags_us = now() - opened;
        result.read_us = io_delta(io).read_us;
        result.parse_us = result.open_us + result.tags_us - std::min(result.open_us + result.tags_us, result.read_us);
        result.bytes = package_disk_bytes() - bytes; result.reads = package_disk_reads() - reads;
        if (result.package) result.resident = result.package->memory().total() + local_names->memory().total();
    }
    void loop() {
        detmath::configure_fp();
        // All diagnostics and names below are thread-confined. In particular,
        // none of the package/blob timers may update game perf counters.
        perf::private_loader = true;
        bundle_config(bundles);
        package_read_window(window); package_body_pack_id(pack_id); package_body_blob_enabled(blobs);
        for (;;) {
            wake.wait(); if (stop.load(std::memory_order_acquire)) break;
            if (!published.exchange(false, std::memory_order_acquire)) continue;
#ifndef __vita__
            if (delay_us) std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
#endif
            result.start_us=now(); result.idle_us=previous_finish ? result.start_us-previous_finish : 0;
            try { read(); }
            catch (const std::exception& e) { result.package.reset(); result.error = e.what(); }
            catch (...) { result.package.reset(); result.error = "package worker exception"; }
            result.finish_us=now(); previous_finish=result.finish_us;
            completed.store(true, std::memory_order_release); done.post();
        }
    }
};
AsyncPackageLoader::AsyncPackageLoader(std::string directory, std::string pack_id)
    : impl_(std::make_unique<Impl>(std::move(directory), std::move(pack_id))) {}
AsyncPackageLoader::~AsyncPackageLoader() = default;
bool AsyncPackageLoader::prefetch(const std::string& level, bool demand) {
#ifndef __vita__
    if (!demand) if (const char* enabled = std::getenv("AMR_ASYNC_PREFETCH"))
        if (std::string(enabled) == "0") return false;
#endif
    if (impl_->pending && impl_->cancelled && impl_->completed.load(std::memory_order_acquire)) {
        impl_->wait(); impl_->result = {}; impl_->local_names.reset();
    }
    if (impl_->pending) { ++impl_->busy_declines; return false; }
    if (!safe(level)) return false;
    impl_->result = {}; impl_->result.request_us=now(); impl_->level = level; impl_->pending = true; impl_->cancelled = false;
    impl_->completed.store(false, std::memory_order_relaxed);
    impl_->published.store(true, std::memory_order_release); impl_->wake.post(); return true;
}
AsyncPackageLoader::Result AsyncPackageLoader::take(const std::string& level) {
    const uint64_t begin = now();
    if (impl_->pending && (impl_->level != level || impl_->cancelled)) {
        impl_->wait(); impl_->result = {}; impl_->local_names.reset();
    }
    if (!impl_->pending && !prefetch(level, true)) { Result r; r.error = "unsafe package name"; return r; }
    impl_->wait(); Result result = std::move(impl_->result); result.take_us=begin; result.overlap_us=begin > result.start_us ? std::min(begin,result.finish_us)-result.start_us : 0; result.busy_declines=impl_->busy_declines; impl_->busy_declines=0; result.wait_us = now() - begin;
    if (result.package) {
        const uint64_t relocation = now();
        result.package->relocate_names(*impl_->local_names);
        result.relocate_us = now() - relocation;
    }
    impl_->local_names.reset(); return result;
}
void AsyncPackageLoader::cancel(const std::string& level) {
    if (impl_->pending && impl_->level == level) impl_->cancelled = true;
}
} // namespace amr
