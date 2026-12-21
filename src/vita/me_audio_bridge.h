#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include "core/audio_runtime.h"
#include "vita/audio_out.h"

namespace amr::vita {

struct MeAudioStats {
    AudioOutStats output;
    uint64_t samples_mixed = 0;  // interleaved s16 samples, including ring drops
    uint64_t extra_frames = 0;   // stereo frames added at output, included in submitted frames
    int active_voices = 0;       // game-side estimate, not the mixer high-water mark
};

// Owned by the mix worker. Only the PCM reaching the hardware clock can be
// stretched. Cue selection, fades, completion callbacks and HUD keep game time.
struct MeLiveAudioSink {
    explicit MeLiveAudioSink(std::atomic<uint64_t>* extra = nullptr) : extra_(extra) {}
    void operator()(const int16_t* stereo, size_t frames);
private:
    std::atomic<uint64_t>* extra_;
    uint32_t filtered_ = 0;
    uint32_t fraction_ = 0;
};

// Game-thread owner of the title's one output port. The mixer worker is the
// sole producer of audio_out's SPSC ring; no port calls on the frame path.
class MeAudioBridge {
public:
    MeAudioBridge() = default;
    ~MeAudioBridge() { shutdown(); }
    MeAudioBridge(const MeAudioBridge&) = delete;
    MeAudioBridge& operator=(const MeAudioBridge&) = delete;

    // init before MeWorld::prepare, bind after prepare and before start.
    // Optional diagnostic storage must outlive the audio runtime.
    bool init(const std::string& bank_dir, void (*log)(const char*) = nullptr,
              AudioContactRing* contacts = nullptr);
    enum class Output { Immediate, Deferred };
    bool bind(Output output = Output::Immediate);
    // Called after offscreen startup, before the first live HUD or pad tick.
    bool start_live_output();
    void set_paused(bool paused) { paused_ = paused; }
    bool paused() const { return paused_; }
    void set_master_volume(float gain);
    float master_volume() const { return gain_; }
    // Only for frames WITHOUT MeWorld::tick_pad (e.g. a paused menu).
    bool pump(float dt);
    MeAudioStats stats() const;
    void shutdown();

private:
    void install_live_sink(AudioRuntime& audio);
    bool bound() const { return runtime_ && runtime_ == audio_instance(); }
    AudioRuntimeOptions previous_;
    AudioRuntime* runtime_ = nullptr;
    AudioOutStats final_;
    std::atomic<uint64_t> extra_frames_{0};
    float gain_ = 1.f;
    bool paused_ = false;
    bool live_output_ = false;
};

}  // namespace amr::vita
