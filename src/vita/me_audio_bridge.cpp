#include "vita/me_audio_bridge.h"

#include <algorithm>
#include <cmath>

namespace amr::vita {
namespace {
// audio_out retains the last successful open in its diagnostics even after
// close. Track exclusive ownership separately so restarting a world works.
const MeAudioBridge* port_owner = nullptr;
}

bool MeAudioBridge::init(const std::string& bank_dir, void (*log)(const char*)) {
    if (port_owner || bank_dir.empty() || audio_instance()) return false;
    AudioRuntimeOptions options;
    options.asset_dir = bank_dir;
    options.threaded = true;
    options.timing = false;
    previous_ = audio_options();
    if (!audio_out_open(48000, log, false, true)) {
        final_ = audio_out_stats();
        return false;
    }
    port_owner = this;
    audio_set_options(options);
    return true;
}

bool MeAudioBridge::bind() {
    if (port_owner != this || runtime_) return bound();
    auto* audio = audio_instance();
    if (!audio || !audio->ready()) return false;
    // Registration can silently fall back to an inline mixer. Check once at
    // startup; flushing in the frame loop would serialize it with the worker.
    audio->flush_output();
    if (!audio->stats().output_threaded || audio->stats().output_failed) return false;
    audio->set_output_sink(audio_out_push);
    audio->set_group_volume("Master", gain_);
    runtime_ = audio;
    return true;
}

void MeAudioBridge::set_master_volume(float gain) {
    gain_ = std::isfinite(gain) ? std::clamp(gain, 0.f, 1.f) : 0.f;
    if (bound()) runtime_->set_group_volume("Master", gain_);
}

bool MeAudioBridge::pump(float dt) {
    if (!bound() || !std::isfinite(dt) || dt <= 0.f) return false;
    audio_tick(std::min(dt, 0.1f), paused_);
    return true;
}

MeAudioStats MeAudioBridge::stats() const {
    MeAudioStats result;
    result.output = port_owner == this ? audio_out_stats() : final_;
    result.samples_mixed = 2 * result.output.frames_submitted;
    if (bound()) {
        const auto& mix = runtime_->mixer().stats();
        result.active_voices = std::max(0, mix.voices_started - mix.voices_finished - mix.voices_stopped);
    }
    return result;
}

void MeAudioBridge::shutdown() {
    if (port_owner != this) return;
    // The world may already have destroyed its mixer on a startup error.
    // Otherwise drain every queued mix command before stopping the consumer.
    if (bound()) {
        runtime_->shutdown_output();
        runtime_->set_output_sink({});
    }
    runtime_ = nullptr;
    audio_out_close(&final_);
    final_.opened = false;
    audio_set_options(previous_);
    port_owner = nullptr;
    paused_ = false;
}

}  // namespace amr::vita
