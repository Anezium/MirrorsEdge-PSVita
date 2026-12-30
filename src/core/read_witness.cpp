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

namespace amr::witness {
namespace {
thread_local const char* caller = nullptr;
thread_local const char* thread_role = nullptr;
thread_local Extent* extent = nullptr;
struct PreserveErrno {
    int value = errno;
    ~PreserveErrno() { errno = value; }
};
struct Stream { std::string path; bool packed; };
struct Recorder {
    std::mutex lock;
    std::map<FILE*, Stream> streams;
    const std::thread::id owner = std::this_thread::get_id();
    std::atomic<uint64_t> tick{0};
    uint64_t order = 0;
    uint32_t crc = 0;
    FILE* out = nullptr;
    bool failed = false;
    Recorder() {
        PreserveErrno guard;
        const char* path = std::getenv("ME_READ_WITNESS");
        if (!path || !*path) return;
        out = std::fopen(path, "wbx");
        if (!out) {
            std::fprintf(stderr, "read witness: cannot create new trace %s\n", path);
            return;
        }
        std::fputs("order\tlayer\tlogical_path\tcaller_tag\tbacking\toffset\tsize\tframe\tthread_role"
                   "\texport_index\texport_class\tdisk_offset\tstored_size\n", out);
    }
    ~Recorder() {
        if (!out) return;
        if (!failed && !std::ferror(out))
            std::fprintf(out, "#end\t%llu\t%08x\n", (unsigned long long)order, unsigned(crc));
        if (std::fclose(out) || failed) std::fputs("read witness: incomplete trace\n", stderr);
    }
};
Recorder recorder;
} // namespace

bool enabled() { return recorder.out != nullptr; }
void frame(uint64_t value) { recorder.tick.store(value, std::memory_order_relaxed); }
void role(const char* name) { thread_role = name; }
Scope::Scope(const char* tag) : previous(caller) { caller = tag; }
Scope::~Scope() { caller = previous; }

void event(const char* layer, const std::string& path, const char* backing,
           uint64_t offset, uint64_t size, const char* fallback,
           int index, const char* type, uint64_t disk, uint64_t stored) {
    if (!enabled() || path.empty() || (!size && std::strcmp(layer, "publish"))) return;
    PreserveErrno guard;
    std::lock_guard<std::mutex> hold(recorder.lock);
    const auto* who = thread_role ? thread_role :
        std::this_thread::get_id() == recorder.owner ? "main" : "worker";
    char line[4096];
    using U = unsigned long long;
    const int n = std::snprintf(line, sizeof line,
        "%llu\t%s\t%s\t%s\t%s\t%llu\t%llu\t%llu\t%s\t%d\t%s\t%llu\t%llu\n",
        U(++recorder.order), layer, path.c_str(), caller ? caller : fallback, backing,
        U(offset), U(size), U(recorder.tick.load(std::memory_order_relaxed)), who,
        index, type, U(disk), U(stored));
    if (n <= 0 || size_t(n) >= sizeof line ||
        std::fwrite(line, 1, size_t(n), recorder.out) != size_t(n)) {
        recorder.failed = true;
        return;
    }
    recorder.crc = body_blob_crc32(line, size_t(n), recorder.crc);
}

void opened(FILE* file, const std::string& path, bool is_pack) {
    if (!file) return;
    PreserveErrno guard;
    std::lock_guard<std::mutex> hold(recorder.lock);
    recorder.streams[file] = {path, is_pack};
}
static void stdio_event(const char* tag, FILE* file, long at, uint64_t n) {
    if (!n) return;
    Stream stream;
    {
        std::lock_guard<std::mutex> hold(recorder.lock);
        auto it = recorder.streams.find(file);
        if (it == recorder.streams.end() || at < 0) { recorder.failed = true; return; }
        stream = it->second;
    }
    event("stdio", stream.path, stream.packed ? "mpk1" : "loose", at, n, tag);
    if (!stream.packed) event("physical", stream.path, "loose", at, n, tag, -1, "-", at, n);
}
static long position(FILE* file) {
    PreserveErrno guard;
    return std::ftell(file);
}
int get(const char* tag, FILE* file) {
    if (!enabled()) return std::fgetc(file);
    Scope scope(caller ? caller : tag);
    const auto at = position(file);
    const int c = std::fgetc(file);
    PreserveErrno guard;
    if (c != EOF) stdio_event(tag, file, at, 1);
    return c;
}
size_t read(const char* tag, void* dst, size_t width, size_t count, FILE* file) {
    if (!enabled()) return std::fread(dst, width, count, file);
    Scope scope(caller ? caller : tag);
    const auto at = position(file);
    const size_t got = std::fread(dst, width, count, file);
    PreserveErrno guard;
    const auto end = got < count ? std::ftell(file) : -1;
    stdio_event(tag, file, at, end >= at ? uint64_t(end - at) : uint64_t(width) * got);
    return got;
}
Extent::Extent(const std::string& name, uint64_t off, uint64_t n)
    : path(name), offset(off), size(n), previous(extent) { extent = this; }
Extent::~Extent() { extent = previous; }
void physical(const std::string& path, uint64_t at, size_t n) {
    if (extent)
        event("physical", extent->path, "mpk1", extent->offset, extent->size, "vfs", -1, "-", at, n);
    else
        event("physical", path, "loose", at, n, "vfs", -1, "-", at, n);
}
} // namespace amr::witness
#endif
