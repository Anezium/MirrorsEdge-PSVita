#pragma once

// Keep the default and console builds free of both checks and argument evaluation.
#if defined(ME_READ_WITNESS) && !defined(__vita__)
#define ME_WITNESS_ACTIVE 1
#include <cstdint>
#include <cstdio>
#include <string>

namespace amr::witness {
bool enabled();
void frame(uint64_t value);
void role(const char* name);
struct Scope {
    explicit Scope(const char* caller);
    ~Scope();
    const char* previous;
};
void event(const char* layer, const std::string& path, const char* backing,
           uint64_t offset, uint64_t size, const char* fallback,
           int index = -1, const char* type = "-", uint64_t disk = 0, uint64_t stored = 0);
void opened(FILE* file, const std::string& path, bool packed, bool mpk2 = false);
void closed(FILE* file);
int close_stdio(FILE* file);
int get(const char* tag, FILE* file);
size_t read(const char* tag, void* dst, size_t width, size_t count, FILE* file);

// The MPK1 byte range is not a UPK range. Carry the corresponding uncompressed
// extent down to pread, including full block fills but excluding cache hits.
struct Extent {
    Extent(const std::string& path, uint64_t offset, uint64_t size);
    ~Extent();
    const std::string& path;
    uint64_t offset, size;
    Extent* previous;
};
void incomplete_read();
void physical(const std::string& path, uint64_t at, size_t n);
struct PackedRead {
    PackedRead(const std::string& path, const void* dst, uint64_t offset);
    ~PackedRead();
    const std::string& path;
    const uint8_t* dst;
    uint64_t offset;
    PackedRead* previous;
};
void packed_bytes(const uint8_t* dst, uint32_t skip, size_t raw, uint64_t disk, size_t stored);
} // namespace amr::witness
#define ME_WITNESS(...) do { if (::amr::witness::enabled()) { __VA_ARGS__; } } while (false)
#define ME_WITNESS_CAT_INNER(a, b) a##b
#define ME_WITNESS_CAT(a, b) ME_WITNESS_CAT_INNER(a, b)
#define ME_WITNESS_SCOPE(tag) ::amr::witness::Scope ME_WITNESS_CAT(me_witness_scope_, __LINE__)(tag)
// Only register streams whose owners also unregister them before fclose.
#define ME_WITNESS_OPEN(path) ::amr::vfs::open_stdio(path, true)
#define ME_WITNESS_FCLOSE ::amr::witness::close_stdio
#define ME_WITNESS_GET(tag, file) ::amr::witness::get(tag, file)
#define ME_WITNESS_FREAD(tag, ...) ::amr::witness::read(tag, __VA_ARGS__)
#else
#define ME_WITNESS(...) ((void)0)
#define ME_WITNESS_SCOPE(tag) ((void)0)
#define ME_WITNESS_OPEN(path) ::amr::vfs::open_stdio(path)
#define ME_WITNESS_FCLOSE std::fclose
#define ME_WITNESS_GET(tag, file) std::fgetc(file)
#define ME_WITNESS_FREAD(tag, ...) std::fread(__VA_ARGS__)
#endif
