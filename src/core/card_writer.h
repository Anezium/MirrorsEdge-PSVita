// One thread for what the game writes to the card during play. A write there can take
// many frames, and the game thread must not wait for it.
#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#ifndef __vita__
#include <thread>
#endif

#include "core/audio_worker_sync.h"

namespace amr {

class CardWriter {
public:
    using Job = std::function<void()>;
    static CardWriter& shared();
    CardWriter() = default;
    ~CardWriter();
    CardWriter(const CardWriter&) = delete;
    CardWriter& operator=(const CardWriter&) = delete;

    // Jobs run one at a time, in the order they were posted. Without a thread they run here.
    void post(Job job);
    // Until every job posted so far has ended. False when the card takes longer. Not for a job.
    bool wait(unsigned limit_ms);

private:
    bool start();
    void run();
    AudioWorkerSync sync_{true};
    std::deque<Job> jobs_;
    uint64_t posted_ = 0, ended_ = 0;
    bool started_ = false, closing_ = false;
#ifdef __vita__
    static int entry(unsigned int, void* args);
    int thread_ = -1;
#else
    std::thread thread_;
#endif
};

// Opens a text file whose lines reach the card on the thread of the CardWriter. Print to it as to
// any other file, from any thread. fclose waits until everything is written. Null when it cannot open.
std::FILE* open_card_log(const char* path, const char* mode);
// Until all that was printed is on the card, for a line that may be the last one.
bool finish_card_log(std::FILE* log, unsigned limit_ms);

// An exception that nobody catches, on any thread, and an abort on this one write the lines of `log` before the
// program ends. Null before `log` is closed. A fault of the processor ends the program without a word.
void keep_last_lines(std::FILE* log);

}  // namespace amr
