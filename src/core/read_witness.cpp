#if defined(ME_READ_WITNESS) && !defined(__vita__) && !defined(_WIN32) && !defined(_FILE_OFFSET_BITS)
#define _FILE_OFFSET_BITS 64
#endif
#include "read_witness.h"
#ifdef ME_WITNESS_ACTIVE
#include "body_blob.h"
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace amr::witness {
namespace {
thread_local const char* caller = nullptr;
thread_local const char* thread_role = nullptr;
thread_local Extent* extent = nullptr;
struct PreserveErrno {
    int value = errno;
    ~PreserveErrno() { errno = value; }
};
struct Stream { std::string path; bool packed, mpk2; };
FILE* create_trace(const char* path) {
#ifdef _WIN32
    int fd = _open(path, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) return nullptr;
    auto* out = _fdopen(fd, "wb");
    if (!out) _close(fd);
#else
    int fd = ::open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) return nullptr;
    auto* out = fdopen(fd, "wb");
    if (!out) ::close(fd);
#endif
    return out;
}

// These guards outlive the stream and map, including calls from late destructors.
std::atomic<bool> active{false};
std::mutex& mutex() {
    static std::mutex lock;
    return lock;
}
struct Recorder {
    std::map<FILE*, Stream> streams;
    const std::thread::id owner = std::this_thread::get_id();
    uint64_t tick = 0;
    uint64_t order = 0;
    uint32_t crc = 0;
    FILE* out = nullptr;
    bool failed = false;
    Recorder() {
        PreserveErrno guard;
        (void)mutex();
        const char* path = std::getenv("ME_READ_WITNESS");
        if (!path || !*path) return;
        out = create_trace(path);
        if (!out) {
            std::fprintf(stderr, "read witness: cannot create new trace %s\n", path);
            std::_Exit(2);
        }
        failed = std::fputs("order\tlayer\tlogical_path\tcaller_tag\tbacking\toffset\tsize\tframe\tthread_role"
                   "\texport_index\texport_class\tdisk_offset\tstored_size\n", out) < 0;
        active.store(true);
    }
    ~Recorder() {
        std::lock_guard<std::mutex> hold(mutex());
        active.store(false);
        if (!out) return;
        if (std::ferror(out) || std::fflush(out)) failed = true;
        if (!failed)
            failed = std::fprintf(out, "#end\t%llu\t%08x\n", (unsigned long long)order, unsigned(crc)) < 0;
        if (std::fclose(out) || failed) std::fputs("read witness: incomplete trace\n", stderr);
        out = nullptr;
    }
};
Recorder& state() {
    static Recorder instance;
    return instance;
}
// Fail fast even if the process never reaches a reader.
[[maybe_unused]] const bool startup = enabled();

} // namespace

bool enabled() {
    // Also cover readers in static constructors that run before startup.
    // Once initialized, late destructors consult only the independent flag.
    static const bool initialized = (state(), true);
    return initialized && active.load();
}
void frame(uint64_t value) {
    if (!enabled()) return;
    std::lock_guard<std::mutex> hold(mutex());
    if (active.load()) state().tick = value;
}
void role(const char* name) { thread_role = name; }
Scope::Scope(const char* tag) : previous(caller) { caller = tag; }
Scope::~Scope() { caller = previous; }

void event(const char* layer, const std::string& path, const char* backing,
           uint64_t offset, uint64_t size, const char* fallback,
           int index, const char* type, uint64_t disk, uint64_t stored) {
    if (!enabled() || path.empty() || (!size && std::strcmp(layer, "publish"))) return;
    PreserveErrno guard;
    std::lock_guard<std::mutex> hold(mutex());
    if (!active.load()) return;
    auto& recorder = state();
    if (recorder.failed || !recorder.out) return;
    const auto* who = thread_role ? thread_role :
        std::this_thread::get_id() == recorder.owner ? "main" : "worker";
    char line[4096];
    using U = unsigned long long;
    const int n = std::snprintf(line, sizeof line,
        "%llu\t%s\t%s\t%s\t%s\t%llu\t%llu\t%llu\t%s\t%d\t%s\t%llu\t%llu\n",
        U(++recorder.order), layer, path.c_str(), caller ? caller : fallback, backing,
        U(offset), U(size), U(recorder.tick), who,
        index, type, U(disk), U(stored));
    if (n <= 0 || size_t(n) >= sizeof line ||
        std::fwrite(line, 1, size_t(n), recorder.out) != size_t(n)) {
        recorder.failed = true;
        return;
    }
    recorder.crc = body_blob_crc32(line, size_t(n), recorder.crc);
}

void opened(FILE* file, const std::string& path, bool is_pack, bool mpk2) {
    if (!file || !enabled()) return;
    PreserveErrno guard;
    std::lock_guard<std::mutex> hold(mutex());
    if (active.load() && !state().failed) state().streams[file] = {path, is_pack, mpk2};
}
void closed(FILE* file) {
    if (!file || !enabled()) return;
    PreserveErrno guard;
    std::lock_guard<std::mutex> hold(mutex());
    if (active.load()) state().streams.erase(file);
}
int close_stdio(FILE* file) {
    closed(file);
    return std::fclose(file);
}
void incomplete_read() {
    PreserveErrno guard;
    std::lock_guard<std::mutex> hold(mutex());
    if (active.load()) state().failed = true;
}
static void stdio_event(const char* tag, FILE* file, int64_t at, uint64_t n) {
    if (!n) return;
    Stream stream;
    {
        std::lock_guard<std::mutex> hold(mutex());
        if (!active.load()) return;
        auto& recorder = state();
        if (recorder.failed) return;
        auto it = recorder.streams.find(file);
        if (it == recorder.streams.end()) { recorder.failed = true; return; }
        stream = it->second;
    }
    event("stdio", stream.path, stream.mpk2 ? "mpk2" : stream.packed ? "mpk1" : "loose", at, n, tag);
    if (!stream.packed) event("physical", stream.path, "loose", at, n, tag, -1, "-", at, n);
}
static int64_t position(FILE* file) {
    PreserveErrno guard;
#ifdef _WIN32
    const auto at = _ftelli64(file);
    if (at == 0) {
        // UCRT can return zero both before and after consuming a pipe.
        struct _stat64 info{};
        if (_fstat64(_fileno(file), &info) || (info.st_mode & _S_IFMT) != _S_IFREG) return -1;
    }
    return at;
#else
    return ftello(file);
#endif
}
int get(const char* tag, FILE* file) {
    if (!enabled()) return std::fgetc(file);
    Scope scope(caller ? caller : tag);
    const auto at = position(file);
    const int c = std::fgetc(file);
    PreserveErrno guard;
    if (at < 0) incomplete_read();
    else if (c != EOF) stdio_event(tag, file, at, 1);
    return c;
}
size_t read(const char* tag, void* dst, size_t width, size_t count, FILE* file) {
    if (!enabled()) return std::fread(dst, width, count, file);
    Scope scope(caller ? caller : tag);
    const auto at = position(file);
    const size_t got = std::fread(dst, width, count, file);
    PreserveErrno guard;
    if (at < 0) {
        incomplete_read();
    } else if (got < count) {
        // fread can consume a partial element even when it returns zero.
        const auto end = position(file);
        if (end < at) incomplete_read();
        else stdio_event(tag, file, at, uint64_t(end - at));
    } else {
        stdio_event(tag, file, at, uint64_t(width) * got);
    }
    return got;
}
Extent::Extent(const std::string& name, uint64_t off, uint64_t n)
    : path(name), offset(off), size(n), previous(extent) { extent = this; }
Extent::~Extent() { extent = previous; }
static thread_local PackedRead* packed_read = nullptr;
PackedRead::PackedRead(const std::string& name, const void* dest, uint64_t at)
    : path(name), dst(static_cast<const uint8_t*>(dest)), offset(at), previous(packed_read) { packed_read = this; }
PackedRead::~PackedRead() { packed_read = previous; }
void packed_bytes(const uint8_t* dst, uint32_t skip, size_t raw, uint64_t disk, size_t stored) {
    if (!packed_read) return;
    const auto at = packed_read->offset + uint64_t(dst - packed_read->dst) - skip;
    event("physical", packed_read->path, "mpk2", at, raw, "vfs", -1, "-", disk, stored);
}
void physical(const std::string& path, uint64_t at, size_t n) {
    if (extent)
        event("physical", extent->path, "mpk1", extent->offset, extent->size, "vfs", -1, "-", at, n);
    else
        event("physical", path, "loose", at, n, "vfs", -1, "-", at, n);
}
} // namespace amr::witness
#endif
