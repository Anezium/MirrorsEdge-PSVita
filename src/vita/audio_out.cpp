#include "core/native_thread.h"
// PS Vita audio output (audio_out.h). sceAudioOut is only linked in the Vita
// build; the host never compiles this file.
#include "vita/audio_out.h"

#include <atomic>
#include <cstdio>

#include <psp2/audioout.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/threadmgr.h>

#include "core/audio_ring.h"
#include "core/audio_pcm.h"

namespace amr {
namespace vita {
namespace {

constexpr int kGrain = 1024;           // frames per sceAudioOutOutput call
constexpr size_t kRingFrames = 16384;  // stereo frames, 341 ms at 48 kHz
constexpr int kThreadPriority = 0x40;
constexpr int kThreadStack = 0x4000;
constexpr unsigned kEmptyWaitUs = 2000;

// The ring is the only shared sample buffer. The producer owns push(); the
// drain thread is the only caller of pop() and therefore the only writer of
// the read index. Port state and counters below are atomics because a stats
// snapshot may run while the drain thread is live.
AudioRing<kRingFrames> g_ring;
std::atomic<bool> g_opened{false};
std::atomic<bool> g_running{false};
std::atomic<int> g_port{-1};
std::atomic<int> g_last_port{-1};
std::atomic<int> g_rate{48000};
std::atomic<int> g_open_error{0};
std::atomic<int> g_output_errors{0};
std::atomic<uint64_t> g_frames_discarded{0};
bool g_test_tone = false; // configured before the thread starts
SceUID g_thread = -1;
void (*g_log)(const char*) = nullptr;

void logf(const char* text) {
    if (g_log) g_log(text);
}

int drain_thread(SceSize, void*) {
    amr::NativeThreadScope cleanup;
    // sceAudioOutOutput returns while the device may still read the buffer it
    // was just given; it only guarantees the PREVIOUS buffer is done. A single
    // buffer refilled right after the call overwrote samples still playing,
    // which warbled a pure test tone on hardware. Alternate two buffers.
    int16_t grains[2][kGrain * 2];
    int which = 0;
    bool primed = false;
    uint64_t tone_cursor = 0;
    while (g_running.load(std::memory_order_acquire)) {
        if (g_test_tone) {
            // Bypass assets, mixer and producer scheduling, preserving the exact
            // port, conversion, grain storage and blocking output call.
            int16_t* grain = grains[which];
            which ^= 1;
            audio_test_tone(grain, kGrain, tone_cursor);
            tone_cursor += kGrain;
            if (sceAudioOutOutput(g_port.load(std::memory_order_relaxed), grain) < 0)
                g_output_errors.fetch_add(1, std::memory_order_relaxed);
            if (tone_cursor >= 240000) break;
            continue;
        }
        if (!primed) {
            // Prefill one whole grain so the first device submission is not a
            // truncated tick. The wait is a sleep, not a spin.
            if (g_ring.queued_frames() < size_t(kGrain)) {
                sceKernelDelayThread(kEmptyWaitUs);
                continue;
            }
            primed = true;
        }
        // With no queued content, do not submit an endless stream of silent
        // grains or poll without sleeping. After the initial prefill, the next
        // available content may resume as a partial, explicitly padded grain.
        if (g_ring.queued_frames() == 0) {
            sceKernelDelayThread(kEmptyWaitUs);
            continue;
        }
        size_t padded = 0;
        int16_t* grain = grains[which];
        which ^= 1;
        g_ring.pop(grain, size_t(kGrain), &padded);
        if (sceAudioOutOutput(g_port.load(std::memory_order_relaxed), grain) < 0)
            g_output_errors.fetch_add(1, std::memory_order_relaxed);
    }
    // Finish playback before the stack-backed grains are released.
    if (sceAudioOutOutput(g_port.load(std::memory_order_relaxed), nullptr) < 0)
        g_output_errors.fetch_add(1, std::memory_order_relaxed);
    if (g_test_tone) {
        char line[128];
        std::snprintf(line, sizeof line, "audio test: %s %llu frames, 1 kHz stereo, peak 8192",
            tone_cursor >= 240000 ? "completed" : "interrupted",
            static_cast<unsigned long long>(tone_cursor));
        logf(line);
    }
    return 0;
}

AudioOutStats snapshot() {
    AudioOutStats s;
    s.opened = g_opened.load(std::memory_order_acquire);
    s.port = g_last_port.load(std::memory_order_relaxed);
    s.rate = g_rate.load(std::memory_order_relaxed);
    s.grain = kGrain;
    s.open_error = g_open_error.load(std::memory_order_relaxed);
    s.output_errors = g_output_errors.load(std::memory_order_relaxed);
    s.capacity_frames = kRingFrames;
    s.capacity_samples = kRingFrames * AudioRing<kRingFrames>::kChannels;

    const AudioRingStats r = g_ring.stats();
    s.frames_submitted = r.submitted_frames;
    s.frames_pushed = r.accepted_frames;
    s.frames_played = r.consumed_frames;
    s.frames_dropped = r.dropped_frames;
    s.overruns = r.dropped_frames;
    s.silence_frames = r.silence_frames;
    s.frames_queued = r.queued_frames;
    s.queued_samples = r.queued_frames * AudioRing<kRingFrames>::kChannels;
    s.underruns = r.underrun_grains;
    s.frames_discarded = g_frames_discarded.load(std::memory_order_relaxed);
    return s;
}

}  // namespace

bool audio_out_open(int rate, void (*log)(const char*), bool test_tone) {
    if (g_running.load(std::memory_order_acquire)) {
        logf("audio out: already open");
        return true;
    }
    g_log = log;
    g_test_tone = test_tone;
    g_rate.store(rate > 0 ? rate : 48000, std::memory_order_relaxed);
    g_open_error.store(0, std::memory_order_relaxed);
    g_output_errors.store(0, std::memory_order_relaxed);
    g_frames_discarded.store(0, std::memory_order_relaxed);
    g_opened.store(false, std::memory_order_relaxed);
    g_port.store(-1, std::memory_order_relaxed);
    g_last_port.store(-1, std::memory_order_relaxed);

    // Reset only here: the drain thread does not exist yet. close() never
    // resets, so its final snapshot includes residual queued frames.
    g_ring.reset();

    const int port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, kGrain,
                                         g_rate.load(std::memory_order_relaxed),
                                         SCE_AUDIO_OUT_MODE_STEREO);
    if (port < 0) {
        g_open_error.store(port, std::memory_order_relaxed);
        g_port.store(-1, std::memory_order_relaxed);
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceAudioOutOpenPort failed rc %d", port);
        logf(buf);
        return false;
    }
    // Explicitly bind unity volume and log the device's actual interpretation.
    int volumes[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
    const int volume_rc = sceAudioOutSetVolume(port,
        static_cast<SceAudioOutChannelFlag>(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH), volumes);
    char config[192];
    std::snprintf(config, sizeof config, "audio port config: len %d freq %d mode %d volume %d/%d rc %d",
        sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_LEN),
        sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_FREQ),
        sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_MODE), volumes[0], volumes[1], volume_rc);
    logf(config);
    if (volume_rc < 0) {
        g_open_error.store(volume_rc, std::memory_order_relaxed);
        sceAudioOutReleasePort(port);
        return false;
    }
    g_port.store(port, std::memory_order_relaxed);
    g_last_port.store(port, std::memory_order_relaxed);
    g_running.store(true, std::memory_order_release);
    g_thread = sceKernelCreateThread("amr_audio_out", drain_thread, kThreadPriority, kThreadStack,
                                     0, SCE_KERNEL_CPU_MASK_USER_ALL, nullptr);
    if (g_thread < 0) {
        g_open_error.store(int(g_thread), std::memory_order_relaxed);
        g_running.store(false, std::memory_order_release);
        sceAudioOutReleasePort(port);
        g_port.store(-1, std::memory_order_relaxed);
        g_last_port.store(-1, std::memory_order_relaxed);
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceKernelCreateThread failed rc %d",
                      g_open_error.load(std::memory_order_relaxed));
        logf(buf);
        return false;
    }
    const int rc = sceKernelStartThread(g_thread, 0, nullptr);
    if (rc < 0) {
        g_open_error.store(rc, std::memory_order_relaxed);
        g_running.store(false, std::memory_order_release);
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
        sceAudioOutReleasePort(port);
        g_port.store(-1, std::memory_order_relaxed);
        g_last_port.store(-1, std::memory_order_relaxed);
        char buf[128];
        std::snprintf(buf, sizeof buf, "audio out: sceKernelStartThread failed rc %d", rc);
        logf(buf);
        return false;
    }
    g_opened.store(true, std::memory_order_release);
    char buf[288];
    std::snprintf(buf, sizeof buf,
                  "audio out: port %d, %d Hz stereo, grain %d frames (%.1f ms), ring %llu frames "
                  "(%llu samples, %.1f ms), policy drop-new, prefill %d frames",
                  port, g_rate.load(std::memory_order_relaxed), kGrain,
                  1000.0 * double(kGrain) / double(g_rate.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(kRingFrames),
                  static_cast<unsigned long long>(kRingFrames * AudioRing<kRingFrames>::kChannels),
                  1000.0 * double(kRingFrames) / double(g_rate.load(std::memory_order_relaxed)),
                  kGrain);
    logf(buf);
    return true;
}

void audio_out_push(const int16_t* frames, size_t count) {
    if (!frames || count == 0) return;
    if (!g_opened.load(std::memory_order_acquire) ||
        !g_running.load(std::memory_order_acquire))
        return;
    g_ring.push(frames, count);
}

void audio_out_close(AudioOutStats* stats) {
    if (g_thread >= 0) {
        g_running.store(false, std::memory_order_release);
        sceKernelWaitThreadEnd(g_thread, nullptr, nullptr);
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
    }
    if (g_port.load(std::memory_order_relaxed) >= 0) {
        sceAudioOutReleasePort(g_port.load(std::memory_order_relaxed));
        g_port.store(-1, std::memory_order_relaxed);
    }
    // The producer must be stopped before close(): this is where the remaining
    // queued frames become residual rather than being silently replayed.
    g_frames_discarded.store(g_ring.queued_frames(), std::memory_order_relaxed);
    const AudioOutStats s = snapshot();
    char buf[384];
    std::snprintf(buf, sizeof buf,
                  "audio out final: capacity %llu frames (%llu samples), submitted %llu, accepted "
                  "%llu, played %llu, dropped %llu, silence %llu, queued %llu frames (%llu "
                  "samples), discarded %llu, underrun grains %llu, output errors %d",
                  static_cast<unsigned long long>(s.capacity_frames),
                  static_cast<unsigned long long>(s.capacity_samples),
                  static_cast<unsigned long long>(s.frames_submitted),
                  static_cast<unsigned long long>(s.frames_pushed),
                  static_cast<unsigned long long>(s.frames_played),
                  static_cast<unsigned long long>(s.frames_dropped),
                  static_cast<unsigned long long>(s.silence_frames),
                  static_cast<unsigned long long>(s.frames_queued),
                  static_cast<unsigned long long>(s.queued_samples),
                  static_cast<unsigned long long>(s.frames_discarded),
                  static_cast<unsigned long long>(s.underruns), s.output_errors);
    logf(buf);
    if (stats) *stats = s;
}

AudioOutStats audio_out_stats() { return snapshot(); }

}  // namespace vita
}  // namespace amr
