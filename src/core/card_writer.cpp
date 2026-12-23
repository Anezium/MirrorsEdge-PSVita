#if defined(__vita__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE  // funopen
#endif
#include "core/card_writer.h"

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <string>

#include "core/engine_clock.h"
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

void CardWriter::post(Job job) {
    sync_.lock();
    const bool ready = start();
    if (ready) {
        jobs_.push_back(std::move(job));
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
    while (ended_ < last && engine_clock_us() < end) sync_.wait_releasing(true, true);
    const bool done = ended_ >= last;
    sync_.unlock();
    return done;
}

void CardWriter::run() {
    sync_.lock();
    for (;;) {
        while (jobs_.empty() && !closing_) sync_.wait_releasing();
        if (jobs_.empty()) break;
        {
            Job job = std::move(jobs_.front());
            jobs_.pop_front();
            sync_.unlock();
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
    explicit CardLog(std::FILE* card) : card_(card) {}
    ~CardLog() { std::fclose(card_); }

    bool print(const char* text, size_t size) {
        bool first = false, full = false;
        sync_.lock();
        try {
            waiting_.append(text, size);
            first = !posted_;
            posted_ = true;
            full = waiting_.size() > kMost;
        } catch (const std::exception&) {
            sync_.unlock();
            return false;
        }
        sync_.unlock();
        if (first) CardWriter::shared().post([this] { write(); });
        // A card that stopped must not fill the memory.
        if (full) CardWriter::shared().wait(kCloseMs);
        return true;
    }
    static int close(CardLog* log) {
        // The thread can still hold a log that the card did not take in time.
        if (!CardWriter::shared().wait(kCloseMs)) return -1;
        delete log;
        return 0;
    }

private:
    static constexpr size_t kMost = 1 << 20;
    static constexpr unsigned kCloseMs = 10000;
    void write() {
        sync_.lock();
        writing_.clear();
        writing_.swap(waiting_);
        posted_ = false;
        sync_.unlock();
        std::fwrite(writing_.data(), 1, writing_.size(), card_);
        std::fflush(card_);
    }
    std::FILE* card_;
    AudioWorkerSync sync_{true};
    std::string waiting_, writing_;
    bool posted_ = false;
};
}  // namespace

std::FILE* open_card_log(const char* path, const char* mode) {
    std::FILE* card = std::fopen(path, mode);
#ifdef _WIN32
    return card;
#else
    if (!card) return nullptr;
    auto* log = new CardLog(card);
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
    if (!file) delete log;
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
