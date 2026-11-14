// PS Vita audio output (audio_out.h). sceAudioOut is only linked in the Vita
// build; the host never compiles this file.
#include "vita/audio_out.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#include <psp2/audioout.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>

namespace amr {
namespace vita {
namespace {

constexpr int kGrain = 1024;          // frames per sceAudioOutOutput call
constexpr size_t kRingFrames = 16384; // stereo frames, 341 ms at 48 kHz
constexpr int kThreadPriority = 0x40;
constexpr int kThreadStack = 0x4000;

int16_t g_ring[kRingFrames * 2];
std::atomic<size_t> g_read{0};
std::atomic<size_t> g_write{0};
std::atomic<size_t> g_count{0};
std::atomic<bool> g_running{false};
SceUID g_thread = -1;
int g_port = -1;
int g_rate = 48000;
AudioOutStats g_stats;
void (*g_log)(const char*) = nullptr;

void logf(const char* text) {
    if (g_log) g_log(text);
}

void update_count_wait() {
    // The producer increments g_count after writing; the consumer only reads.
    while (g_running.load(std::memory_order_relaxed) && g_count.load(std::memory_order_acquire) == 0)
        sceKernelDelayThread(2000);
}

int drain_thread(SceSize, void*) {
    int16_t grain[kGrain * 2];
    while (g_running.load(std::memory_order_relaxed)) {
        const size_t have = g_count.load(std::memory_order_acquire);
        if (have < kGrain) {
            if (have == 0) {
                update_count_wait();
                continue;
            }
            std::memset(grain, 0, sizeof grain);
            const size_t n = have;
            size_t r = g_read.load(std::memory_order_relaxed);
            for (size_t i = 0; i < n * 2; ++i) grain[i] = g_ring[(r * 2 + i) % (kRingFrames * 2)];
            g_read.store((r + n) % kRingFrames, std::memory_order_relaxed);
            g_count.fetch_sub(n, std::memory_order_release);
            ++g_stats.underruns;
            if (sceAudioOutOutput(g_port, grain) < 0) ++g_stats.output_errors;
            g_stats.frames_played += n;
            continue;
        }
        size_t r = g_read.load(std::memory_order_relaxed);
        for (size_t i = 0; i < size_t(kGrain) * 2; ++i)
            grain[i] = g_ring[(r * 2 + i) % (kRingFrames * 2)];
        g_read.store((r + size_t(kGrain)) % kRingFrames, std::memory_order_relaxed);
        g_count.fetch_sub(kGrain, std::memory_order_release);
        if (sceAudioOutOutput(g_port, grain) < 0) ++g_stats.output_errors;
        g_stats.frames_played += kGrain;
    }
    return 0;
}

}  // namespace

bool audio_out_open(int rate, void (*log)(const char*)) {
    g_log = log;
    g_rate = rate > 0 ? rate : 48000;
    g_stats = AudioOutStats();
    g_stats.rate = g_rate;
    g_stats.grain = kGrain;
    g_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, kGrain, g_rate,
                                 SCE_AUDIO_OUT_MODE_STEREO);
    if (g_port < 0) {
        g_stats.open_error = g_port;
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceAudioOutOpenPort failed rc %d",
                      g_stats.open_error);
        logf(buf);
        g_port = -1;
        return false;
    }
    g_read.store(0);
    g_write.store(0);
    g_count.store(0);
    g_running.store(true);
    g_thread = sceKernelCreateThread("amr_audio_out", drain_thread, kThreadPriority, kThreadStack,
                                     0, SCE_KERNEL_CPU_MASK_USER_ALL, nullptr);
    if (g_thread < 0) {
        g_stats.open_error = int(g_thread);
        sceAudioOutReleasePort(g_port);
        g_port = -1;
        g_running.store(false);
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceKernelCreateThread failed rc %d",
                      g_stats.open_error);
        logf(buf);
        return false;
    }
    const int rc = sceKernelStartThread(g_thread, 0, nullptr);
    if (rc < 0) {
        g_stats.open_error = rc;
        g_running.store(false);
        sceKernelWaitThreadEnd(g_thread, nullptr, nullptr);
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
        sceAudioOutReleasePort(g_port);
        g_port = -1;
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceKernelStartThread failed rc %d", rc);
        logf(buf);
        return false;
    }
    g_stats.opened = true;
    g_stats.port = g_port;
    char buf[160];
    std::snprintf(buf, sizeof buf,
                  "audio out: port %d, %d Hz stereo, grain %d frames (%.1f ms), ring %llu frames "
                  "(%.1f ms)",
                  g_port, g_rate, kGrain, 1000.0 * double(kGrain) / double(g_rate),
                  static_cast<unsigned long long>(kRingFrames),
                  1000.0 * double(kRingFrames) / double(g_rate));
    logf(buf);
    return true;
}

void audio_out_push(const int16_t* frames, size_t count) {
    if (!frames || count == 0 || !g_stats.opened || !g_running.load(std::memory_order_relaxed))
        return;
    for (size_t i = 0; i < count; ++i) {
        if (g_count.load(std::memory_order_relaxed) >= kRingFrames) {
            // Drop the oldest frame: the guest is ahead of the audio clock.
            const size_t r = g_read.load(std::memory_order_relaxed);
            g_read.store((r + 1) % kRingFrames, std::memory_order_relaxed);
            g_count.fetch_sub(1, std::memory_order_release);
            ++g_stats.overruns;
        }
        const size_t w = g_write.load(std::memory_order_relaxed);
        g_ring[w * 2] = frames[i * 2];
        g_ring[w * 2 + 1] = frames[i * 2 + 1];
        g_write.store((w + 1) % kRingFrames, std::memory_order_release);
        g_count.fetch_add(1, std::memory_order_release);
        ++g_stats.frames_pushed;
    }
}

void audio_out_close(AudioOutStats* stats) {
    if (g_thread >= 0) {
        g_running.store(false);
        sceKernelWaitThreadEnd(g_thread, nullptr, nullptr);
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
    }
    if (g_port >= 0) {
        sceAudioOutReleasePort(g_port);
        g_port = -1;
    }
    if (stats) *stats = g_stats;
}

const AudioOutStats& audio_out_stats() { return g_stats; }

}  // namespace vita
}  // namespace amr
