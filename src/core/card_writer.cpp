#if defined(__vita__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE  // funopen
#endif
#include "core/card_writer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <string>

#include "core/engine_clock.h"
#include "core/host_checks.h"
#include "core/thread_layout.h"

namespace amr {

CardWriter& CardWriter::shared() {
    static CardWriter writer;
    return writer;
}

CardWriter::~CardWriter() {
    if (!started_) return;
    sync_.lock();
    closing_ = true;
    sync_.unlock();
    sync_.signal();
#ifdef __vita__
    sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
    sceKernelDeleteThread(thread_);
#else
    thread_.join();
#endif
}

#ifdef __vita__
int CardWriter::entry(unsigned int, void* args) {
    (*static_cast<CardWriter**>(args))->run();
    return 0;
}
#endif

// Under the lock.
bool CardWriter::start() {
    if (started_) return true;
    if (!sync_.ok()) return false;
#ifdef __vita__
    thread_ = create_thread(ThreadRole::CardWrite, entry, 64 * 1024);
    auto* self = this;
    if (thread_ < 0) return false;
    if (sceKernelStartThread(thread_, sizeof self, &self) < 0) {
        sceKernelDeleteThread(thread_);
        return false;
    }
#else
    thread_ = std::thread([this] { run(); });
#endif
    return started_ = true;
}

void CardWriter::post(Job job, unsigned later_ms) {
    sync_.lock();
    const bool ready = start();
    if (ready) {
        jobs_.push_back({std::move(job), later_ms ? engine_clock_us() + uint64_t(later_ms) * 1000 : 0});
        ++posted_;
    }
    sync_.unlock();
    if (ready) sync_.signal();
    else job();
}

bool CardWriter::wait(unsigned limit_ms) {
    const auto end = engine_clock_us() + uint64_t(limit_ms) * 1000;
    sync_.lock();
    const uint64_t last = posted_;
    awaited_ = last;
    if (ended_ < last) sync_.signal();
    while (ended_ < last && engine_clock_us() < end) sync_.wait_releasing(true, true);
    const bool done = ended_ >= last;
    sync_.unlock();
    return done;
}

void CardWriter::run() {
    sync_.lock();
    for (;;) {
        while (!closing_) {
            if (jobs_.empty()) {
                sync_.wait_releasing();
                continue;
            }
            const uint64_t due = jobs_.front().due_us, now = due ? engine_clock_us() : 0;
            if (now >= due || jobs_.size() > 1 || awaited_ > ended_) break;
            sync_.wait_releasing(false, true, unsigned(due - now));
        }
        if (jobs_.empty()) break;
        {
            Job job = std::move(jobs_.front().job);
            jobs_.pop_front();
            sync_.unlock();
#if ME_HOST_CHECKS
            // A slow card, for the tests of what the game does meanwhile.
            if (const char* delay = std::getenv("AMR_CARD_DELAY_MS")) std::this_thread::sleep_for(std::chrono::milliseconds(std::min(20000, std::max(0, std::atoi(delay)))));
#endif
            try { job(); } catch (const std::exception&) {}  // a job reports its own failures
        }
        sync_.lock();
        ++ended_;
        sync_.signal(true);
    }
    sync_.unlock();
}

namespace {
// The game side fills `waiting`. The card side swaps it out, so both strings keep their room.
class CardLog {
public:
    CardLog(std::FILE* card, bool gather) : card_(card), gather_(gather) {}

    bool print(const char* text, size_t size) {
        bool first = false, block = false, full = false;
        sync_.lock();
        try {
            waiting_.append(text, size);
            first = !posted_;
            posted_ = true;
            block = !blocked_ && waiting_.size() >= kBlock;
            blocked_ |= block;
            full = waiting_.size() > kMost;
        } catch (const std::exception&) {
            sync_.unlock();
            return false;
        }
        sync_.unlock();
        // A second job behind the first ends its wait.
        if (first) CardWriter::shared().post([this] { write(); }, block || !gather_ ? 0 : card_log_gather_ms);
        if (block && !first) CardWriter::shared().post([] {});
        // A card that stopped must not fill the memory.
        if (full) CardWriter::shared().wait(kCloseMs);
        return true;
    }
    static int close(CardLog* log) {
        // The thread can still hold a log that the card did not take in time.
        if (!CardWriter::shared().wait(kCloseMs)) return -1;
        const bool lost = std::fclose(log->card_) || log->failed_;
        delete log;
        return lost ? -1 : 0;
    }

private:
    static constexpr size_t kBlock = 16 << 10, kMost = 1 << 20;
    static constexpr unsigned kCloseMs = 10000;
    void write() {
        sync_.lock();
        writing_.clear();
        writing_.swap(waiting_);
        posted_ = blocked_ = false;
        sync_.unlock();
        if (std::fwrite(writing_.data(), 1, writing_.size(), card_) != writing_.size() || std::fflush(card_)) failed_ = true;
    }
    std::FILE* card_;
    const bool gather_;
    bool failed_ = false;  // of the thread of the card until close has waited for it
    WorkerSync sync_{true};
    std::string waiting_, writing_;
    bool posted_ = false, blocked_ = false;
};
}  // namespace

std::FILE* open_card_log(const char* path, const char* mode, bool gather) {
    std::FILE* card = std::fopen(path, mode);
#ifdef _WIN32
    (void)gather;
    return card;
#else
    if (!card) return nullptr;
    auto* log = new CardLog(card, gather);
#if defined(__APPLE__) || defined(__vita__)
    std::FILE* file = funopen(log, nullptr, [](void* to, const char* text, int size) {
        return static_cast<CardLog*>(to)->print(text, size_t(size)) ? size : -1;
    }, nullptr, [](void* to) { return CardLog::close(static_cast<CardLog*>(to)); });
#else
    cookie_io_functions_t io{};
    io.write = [](void* to, const char* text, size_t size) -> ssize_t {
        return static_cast<CardLog*>(to)->print(text, size) ? ssize_t(size) : 0;
    };
    io.close = [](void* to) { return CardLog::close(static_cast<CardLog*>(to)); };
    std::FILE* file = fopencookie(log, "w", io);
#endif
    if (!file) CardLog::close(log);
    else std::setvbuf(file, nullptr, _IOLBF, 1024);
    return file;
#endif
}

bool finish_card_log(std::FILE* log, unsigned limit_ms) {
    std::fflush(log);
    return CardWriter::shared().wait(limit_ms);
}

namespace {
std::atomic<std::FILE*> last_log{nullptr};
void write_last_lines() {
    if (auto* log = last_log.exchange(nullptr)) finish_card_log(log, 2000);
}
}  // namespace

void keep_last_lines(std::FILE* log) {
    last_log = log;
    static const bool once = [] {
        std::set_terminate([] {
            write_last_lines();
            std::abort();
        });
        // The C library of the Vita keeps signals per thread: this is the game thread.
        std::signal(SIGABRT, [](int) { write_last_lines(); });
        return true;
    }();
    (void)once;
}

}  // namespace amr
