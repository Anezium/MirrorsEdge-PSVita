#pragma once
#include "vfs.h"
#include <map>
#include <mutex>
#include <string_view>

namespace amr::vfs {
struct Source {
    int fd = -1;
#ifdef _WIN32
    mutable std::mutex position;
#endif
    Source() = default;
    Source(const Source&) = delete;
    ~Source();
    bool open_fd(const std::string& path);
    bool version(FileVersion& v) const;
    bool read(uint64_t at, void* dst, size_t n) const;
};

struct PagePool;
struct Mpk2Reader {
    explicit Mpk2Reader(const Source& main) : data(main) {}
    ~Mpk2Reader();
    bool mount(const uint8_t* header, uint64_t size, const std::string& path, bool& settings);
    enum class Lookup { Found, Missing, Error };
    Lookup find(std::string_view key, MpkPayload& file) const;
    bool list(std::string_view dir, std::map<std::string, std::string>& names) const;
    bool slice(const MpkPayload& file, uint64_t at, uint64_t len, uint64_t& base) const;
    bool read(const MpkPayload& file, uint64_t at, uint8_t* dst, size_t n) const;

  private:
    struct Part;
    const Source& data;
    Source audio;
    std::shared_ptr<PagePool> pool;
    uint64_t features = 0, identity = 0, directory = 0;
    uint32_t files = 0, refs = 0, extents = 0, bytes = 0;
    bool record(uint32_t pos, uint8_t* dst, uint32_t size, bool bank = false) const;
    bool lower(std::string_view key, uint32_t& index) const;
    bool locate(const MpkPayload& file, uint64_t at, uint32_t& index) const;
    bool resolve(const MpkPayload& file, uint32_t index, uint64_t at, Part& part) const;
};
} // namespace amr::vfs
