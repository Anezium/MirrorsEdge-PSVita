#include "checkpoint_store.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <sys/stat.h>
#ifndef __vita__
#include <condition_variable>
#include <fcntl.h>
#include <mutex>
#include <thread>
#include <unistd.h>
#else
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#endif

namespace amr {

bool checkpoint_supported_map(const std::string& map) {
    // The snapshots can name a cooked persistent chapter, never an arbitrary
    // package path. The world owner still resolves the stored map from the
    // installed, pack-bound data when restoring.
    if (map.compare(0, 7, "Chapter") != 0) return false;
    size_t i = 7;
    const auto number = [&] {
        if (i >= map.size() || map[i] < '1' || map[i] > '9') return false;
        while (++i < map.size() && map[i] >= '0' && map[i] <= '9') {}
        return true;
    };
    if (!number() || map.size() - i < 2 || map[i] != '_' ||
        (map[i + 1] != 'L' && map[i + 1] != 'W')) return false;
    i += 2;
    return number() && map.compare(i, std::string::npos, "_P") == 0;
}
namespace {

constexpr uint32_t persistent_version = 0x31, companion = 0xF20F, snapshot_version = 3;
constexpr uint32_t amr_magic = 0x43524d41, amr_version = 3; // AMRC. v2 stored two bitmasks, not the REQ-0047 byte tail.
constexpr size_t checksum_pos = 20;
constexpr size_t text_limit = 4096;

[[noreturn]] void malformed(const char* detail) { throw std::runtime_error(detail); }
void check_size(const CheckpointWriter& w, size_t add) {
    if (add > kCheckpointMaxBytes - w.bytes.size()) malformed("checkpoint exceeds size limit");
}
uint32_t checksum(const CheckpointBytes& bytes) {
    // IEEE CRC32. The checksum field itself is treated as zero.
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (unsigned i = 0; i < t.size(); ++i) {
            uint32_t x = i;
            for (int b = 0; b < 8; ++b) x = (x >> 1) ^ (0xedb88320u & (0u - (x & 1u)));
            t[i] = x;
        }
        return t;
    }();
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < bytes.size(); ++i) {
        const uint8_t v = i >= checksum_pos && i < checksum_pos + 4 ? 0 : bytes[i];
        crc = (crc >> 8) ^ table[(crc ^ v) & 255];
    }
    return ~crc;
}
void patch_word(CheckpointBytes& bytes, size_t at, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) bytes[at + i] = uint8_t(v >> (8 * i));
}
bool read_checkpoint_file(const std::string&, CheckpointSnapshot&, std::string&);

bool replace_file(const std::string& dir, const CheckpointBytes& bytes) {
    const std::string path = dir + "/" + kCheckpointFilename;
#ifdef __vita__
    // Only the private app save directory is a valid destination on Vita.
    if (dir != "ux0:data/amr/saves") return false;
    sceIoMkdir(dir.c_str(), 0777);
    const std::string temp = path + ".tmp";
    const auto fd = sceIoOpen(temp.c_str(), SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0600);
    if (fd < 0) return false;
    size_t pos = 0;
    while (pos < bytes.size()) {
        const auto n = sceIoWrite(fd, bytes.data() + pos, bytes.size() - pos);
        if (n <= 0) break;
        pos += size_t(n);
    }
    const bool synced = pos == bytes.size() && sceIoSyncByFd(fd, 0) >= 0;
    const bool closed = sceIoClose(fd) >= 0;
    const CheckpointRenameOps ops{
        [](const std::string& p) { SceIoStat st{}; return sceIoGetstat(p.c_str(), &st) >= 0; },
        [](const std::string& p) { CheckpointSnapshot s; std::string err; return read_checkpoint_file(p, s, err); },
        [](const std::string& p) { return sceIoRemove(p.c_str()) >= 0; },
        [](const std::string& a, const std::string& b) { return sceIoRename(a.c_str(), b.c_str()) >= 0; },
        [] { return sceIoSync("ux0:", 0) >= 0; }
    };
    if (synced && closed && checkpoint_rotate(path, temp, ops)) return true;
    sceIoRemove(temp.c_str());
#else
    if (mkdir(dir.c_str(), 0700) && errno != EEXIST) return false;
    std::string temp = path + ".tmp.XXXXXX";
    const int fd = mkstemp(temp.data());
    if (fd < 0) return false;
    size_t pos = 0;
    while (pos < bytes.size()) {
        const auto n = write(fd, bytes.data() + pos, bytes.size() - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        pos += size_t(n);
    }
    const bool synced = pos == bytes.size() && fsync(fd) == 0;
    const bool closed = close(fd) == 0;
    if (synced && closed && std::rename(temp.c_str(), path.c_str()) == 0) {
        const int parent = open(dir.c_str(), O_RDONLY);
        if (parent >= 0) {
            (void)fsync(parent);
            close(parent);
        }
        return true;
    }
    unlink(temp.c_str());
#endif
    return false;
}

} // namespace

void CheckpointWriter::byte(uint8_t v) {
    check_size(*this, 1);
    bytes.push_back(v);
}
void CheckpointWriter::word(uint32_t v) {
    check_size(*this, 4);
    for (unsigned i = 0; i < 4; ++i) bytes.push_back(uint8_t(v >> (8 * i)));
}
void CheckpointWriter::patch(size_t offset, uint32_t value) {
    if (offset > bytes.size() || bytes.size() - offset < 4) malformed("invalid archive patch");
    patch_word(bytes, offset, value);
}
void CheckpointWriter::real(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    word(bits);
}
void CheckpointWriter::text(const std::string& v) {
    if (v.size() >= text_limit || v.find('\0') != std::string::npos) malformed("invalid archive string");
    if (v.empty()) { word(0); return; }
    word(uint32_t(v.size() + 1));
    check_size(*this, v.size() + 1);
    bytes.insert(bytes.end(), v.begin(), v.end());
    bytes.push_back(0);
}
void CheckpointWriter::blob(const CheckpointBytes& v) {
    word(uint32_t(v.size()));
    check_size(*this, v.size());
    bytes.insert(bytes.end(), v.begin(), v.end());
}

uint8_t CheckpointReader::byte() {
    if (pos >= bytes.size()) malformed("truncated checkpoint");
    return bytes[pos++];
}
uint32_t CheckpointReader::word() {
    uint32_t ret = 0;
    for (unsigned i = 0; i < 4; ++i) ret |= uint32_t(byte()) << (8 * i);
    return ret;
}
float CheckpointReader::real() {
    const uint32_t bits = word();
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
}
uint32_t CheckpointReader::count(uint32_t limit) {
    const auto n = word();
    if (n > limit) malformed("bad archive count");
    return n;
}
std::string CheckpointReader::text() {
    const auto n = count(text_limit);
    if (!n) return {};
    if (n > bytes.size() - pos || bytes[pos + n - 1] ||
        std::memchr(bytes.data() + pos, 0, n - 1)) malformed("bad archive string");
    const auto at = pos;
    pos += n;
    return std::string(reinterpret_cast<const char*>(bytes.data() + at), n - 1);
}
CheckpointBytes CheckpointReader::blob() {
    const auto n = count(kCheckpointMaxBytes);
    if (n > bytes.size() - pos) malformed("truncated archive blob");
    const auto at = pos;
    pos += n;
    return CheckpointBytes(bytes.begin() + at, bytes.begin() + pos);
}
void CheckpointReader::end() const {
    if (pos != bytes.size()) malformed("trailing checkpoint data");
}

CheckpointBytes encode_checkpoint(const CheckpointSnapshot& s) {
    if (!checkpoint_supported_map(s.map) || s.levels.size() > 1024 || s.actors.size() > 16384)
        malformed("invalid checkpoint map or table count");
    CheckpointWriter w;
    w.word(persistent_version);
    w.word(companion);
    w.word(amr_magic);
    w.word(amr_version);
    w.word(0); // whole-file byte count
    w.word(0); // CRC32
    w.text(s.core_revision);
    w.text(s.pack_id);
    w.blob(s.manager);
    w.blob(s.game);
    w.blob(s.controller);
    for (auto v : s.chapter_locks) w.word(v);
    if (w.bytes.size() > kCheckpointOffset) malformed("persistent checkpoint prefix overflow");
    w.bytes.resize(kCheckpointOffset, 0xff);
    w.word(snapshot_version);
    w.word(companion);
    w.text(s.map);
    w.byte(s.difficulty);
    for (auto v : s.date) w.word(v);
    w.real(s.location.x); w.real(s.location.y); w.real(s.location.z);
    w.word(uint32_t(s.levels.size()));
    for (const auto& l : s.levels) {
        w.text(l.name); w.byte(l.load); w.byte(l.visible);
    }
    w.word(uint32_t(s.actors.size()));
    for (const auto& a : s.actors) {
        w.text(a.path); w.text(a.type); w.blob(a.data);
    }
    w.blob(s.kismet);
    w.word(!s.cue.empty());
    if (!s.cue.empty()) w.text(s.cue);
    patch_word(w.bytes, 16, uint32_t(w.bytes.size()));
    patch_word(w.bytes, checksum_pos, checksum(w.bytes));
    return std::move(w.bytes);
}

bool decode_checkpoint(const CheckpointBytes& bytes, CheckpointSnapshot& record, std::string& error) {
    try {
        if (bytes.size() > kCheckpointMaxBytes || bytes.size() < kCheckpointOffset + 8)
            malformed("invalid checkpoint length");
        CheckpointReader r{bytes};
        if (r.word() != persistent_version || r.word() != companion ||
            r.word() != amr_magic || r.word() != amr_version) malformed("unsupported checkpoint header");
        if (r.word() != bytes.size() || r.word() != checksum(bytes)) malformed("checkpoint checksum or length mismatch");
        CheckpointSnapshot s;
        s.core_revision = r.text();
        s.pack_id = r.text();
        s.manager = r.blob(); s.game = r.blob(); s.controller = r.blob();
        for (auto& v : s.chapter_locks) v = r.word();
        if (r.pos > kCheckpointOffset) malformed("persistent checkpoint prefix overflow");
        while (r.pos != kCheckpointOffset) if (r.byte() != 0xff) malformed("invalid prefix padding");
        if (r.word() != snapshot_version || r.word() != companion)
            malformed("unsupported snapshot version");
        s.map = r.text();
        if (!checkpoint_supported_map(s.map)) malformed("unsupported checkpoint map");
        s.difficulty = r.byte();
        for (auto& v : s.date) v = r.word();
        s.location = {r.real(), r.real(), r.real()};
        for (auto n = r.count(1024); n; --n) {
            auto name = r.text();
            const auto load = r.byte(), visible = r.byte();
            if (load > 1 || visible > 1) malformed("invalid level flags");
            s.levels.push_back({std::move(name), load != 0, visible != 0});
        }
        for (auto n = r.count(16384); n; --n)
            s.actors.push_back({r.text(), r.text(), r.blob()});
        s.kismet = r.blob();
        if (r.count(1)) s.cue = r.text();
        r.end();
        record = std::move(s);
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

namespace {
bool read_checkpoint_file(const std::string& path, CheckpointSnapshot& record, std::string& error) {
    std::unique_ptr<FILE, decltype(&fclose)> f(std::fopen(path.c_str(), "rb"), &fclose);
    if (!f) { error = "checkpoint not readable"; return false; }
    if (std::fseek(f.get(), 0, SEEK_END)) { error = "checkpoint seek failed"; return false; }
    const long length = std::ftell(f.get());
    if (length < 0 || size_t(length) > kCheckpointMaxBytes || std::fseek(f.get(), 0, SEEK_SET)) {
        error = "invalid checkpoint length";
        return false;
    }
    CheckpointBytes bytes(static_cast<size_t>(length));
    if (std::fread(bytes.data(), 1, bytes.size(), f.get()) != bytes.size()) {
        error = "checkpoint read failed";
        return false;
    }
    return decode_checkpoint(bytes, record, error);
}

} // namespace

bool read_checkpoint(const std::string& dir, CheckpointSnapshot& record, std::string& error) {
    const auto path = dir + "/" + kCheckpointFilename;
    if (read_checkpoint_file(path, record, error)) return true;
    std::string backup_error;
    return read_checkpoint_file(path + ".bak", record, backup_error) && (error.clear(), true);
}

bool checkpoint_rotate(const std::string& path, const std::string& temp,
                       const CheckpointRenameOps& ops) {
    const auto backup = path + ".bak";
    if (ops.exists(path)) {
        if (ops.valid(path)) {
            if (ops.exists(backup) && !ops.remove(backup)) return false;
            if (!ops.rename(path, backup) || !ops.sync()) return false;
        } else if (!ops.remove(path)) return false;
    }
    return ops.rename(temp, path) && ops.sync();
}

bool checkpoint_can_finish(unsigned pending, float activation, float now, size_t latent) {
    return (pending == 0 || pending == 5) && now > activation && latent == 0;
}

struct CheckpointStore::Worker {
    const std::string dir;
    std::atomic<CheckpointSnapshot*> pending{nullptr};
    std::atomic<std::string*> receipt{nullptr};
    std::atomic<bool> committed{false};
    std::atomic<bool> closing{false};
#ifdef __vita__
    SceUID wake = -1, thread = -1;
    static int entry(SceSize, void* args) {
        (*static_cast<Worker**>(args))->run();
        return 0;
    }
    void post() { sceKernelSignalSema(wake, 1); }
    void wait() { sceKernelWaitSema(wake, 1, nullptr); }
#else
    std::mutex mutex;
    std::condition_variable cv;
    bool signaled = false;
    std::thread thread;
    void post() {
        std::lock_guard<std::mutex> lock(mutex);
        signaled = true;
        cv.notify_one();
    }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&]{ return signaled; });
        signaled = false;
    }
#endif
    explicit Worker(std::string d) : dir(std::move(d)) {
#ifdef __vita__
        wake = sceKernelCreateSema("amr_save", 0, 0, 1, nullptr);
        if (wake < 0) malformed("checkpoint I/O semaphore unavailable");
        thread = sceKernelCreateThread("amr_save", entry, 0x10000110, 64 * 1024, 0,
                                      SCE_KERNEL_CPU_MASK_USER_2, nullptr);
        auto self = this;
        if (thread < 0 || sceKernelStartThread(thread, sizeof self, &self) < 0) {
            if (thread >= 0) sceKernelDeleteThread(thread);
            sceKernelDeleteSema(wake);
            malformed("checkpoint I/O worker unavailable");
        }
#else
        thread = std::thread([this]{ run(); });
#endif
    }
    ~Worker() { join(); delete receipt.exchange(nullptr); }
    void join() {
        if (closing.exchange(true)) return;
        post();
#ifdef __vita__
        sceKernelWaitThreadEnd(thread, nullptr, nullptr);
        sceKernelDeleteThread(thread);
        sceKernelDeleteSema(wake);
#else
        thread.join();
#endif
    }
    void publish(std::string s) { delete receipt.exchange(new std::string(std::move(s))); }
    void run() {
        for (;;) {
            wait();
            while (auto job = std::unique_ptr<CheckpointSnapshot>(pending.exchange(nullptr))) {
                const auto begin = std::chrono::steady_clock::now();
                try {
                    const auto bytes = encode_checkpoint(*job);
                    const bool ok = replace_file(dir, bytes);
                    if (ok) committed.store(true);
                    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - begin).count();
                    publish(std::string(ok ? "checkpoint write OK " : "checkpoint write FAILED ") +
                            std::to_string(bytes.size()) + " bytes " + std::to_string(us) + " us");
                } catch (const std::exception& e) {
                    publish(std::string("checkpoint write FAILED: ") + e.what());
                }
            }
            if (closing.load()) return;
        }
    }
};

CheckpointStore::CheckpointStore(std::string dir) : worker_(new Worker(std::move(dir))) {}
CheckpointStore::~CheckpointStore() = default;
void CheckpointStore::submit(CheckpointSnapshot s) {
    delete worker_->pending.exchange(new CheckpointSnapshot(std::move(s)));
    worker_->post();
}
bool CheckpointStore::report(const Log& log) {
    std::unique_ptr<std::string> s(worker_->receipt.exchange(nullptr));
    if (s && log) log(*s);
    return worker_->committed.load();
}
void CheckpointStore::drain(const Log& log) {
    worker_->join();
    report(log);
}

} // namespace amr
