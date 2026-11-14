// PS Vita audio output for the shared mixer.
//
// sceAudioOut is fed from a dedicated thread that drains a lock-free single
// producer / single consumer ring written by the scenario tick. The port is
// opened at 48 kHz stereo with 1024-frame grains: one grain is 21.3 ms, the
// ring holds 16384 frames (341 ms), so a slow frame or a short stall does not
// click. The 900-tick first-level run mixes 1600 frames per 1/30 s tick;
// normal play keeps the ring near empty.
//
// Vita3K runs the guest much faster than real time; the producer then
// overwrites the oldest queued frames (counted as overruns) instead of growing
// memory. A console run is paced by the display and does not overrun.
#pragma once

#include <cstddef>
#include <cstdint>

namespace amr {
namespace vita {

struct AudioOutStats {
    bool opened = false;
    int port = -1;
    int rate = 48000;
    int grain = 1024;
    uint64_t frames_pushed = 0;
    uint64_t frames_played = 0;
    uint64_t overruns = 0;   // frames dropped because the ring was full
    uint64_t underruns = 0;  // silent grains submitted with no queued data
    int open_error = 0;
    int output_errors = 0;
};

// Opens the main audio port and starts the drain thread. `log` may be null.
bool audio_out_open(int rate, void (*log)(const char*));
// Queues interleaved stereo s16 frames. Never blocks.
void audio_out_push(const int16_t* frames, size_t count);
// Stops the thread and releases the port; fills `stats` when given.
void audio_out_close(AudioOutStats* stats);
const AudioOutStats& audio_out_stats();

}  // namespace vita
}  // namespace amr
