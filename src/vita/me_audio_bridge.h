#pragma once

#include <cstdint>
#include <string>

#include "core/audio_runtime.h"
#include "vita/audio_out.h"

namespace amr::vita {

struct MeAudioStats {
    AudioOutStats output;
    uint64_t samples_mixed = 0;  // interleaved s16 samples, including ring drops
    int active_voices = 0;       // game-side estimate, not the mixer high-water mark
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
    bool init(const std::string& bank_dir, void (*log)(const char*) = nullptr);
    bool bind();
    void set_paused(bool paused) { paused_ = paused; }
    bool paused() const { return paused_; }
    void set_master_volume(float gain);
    float master_volume() const { return gain_; }
    // Only for frames WITHOUT MeWorld::tick_pad (e.g. a paused menu).
    bool pump(float dt);
    MeAudioStats stats() const;
    void shutdown();

private:
    bool bound() const { return runtime_ && runtime_ == audio_instance(); }
    AudioRuntimeOptions previous_;
    AudioRuntime* runtime_ = nullptr;
    AudioOutStats final_;
    float gain_ = 1.f;
    bool paused_ = false;
};

}  // namespace amr::vita
