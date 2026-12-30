#pragma once
#include "core/mpk2_format.h"
#include "core/cache_hash.h"
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace amr::mpk2 {
namespace fs = std::filesystem;
using Paths = std::vector<std::string>;
struct Options {
    fs::path root, list;
    Partition partition = Common;
    bool compress = false;
    // Optional candidate key projection for collision tests. The on-disk
    // digest and the byte comparisons always use the original data.
    std::function<Sha256Digest(const Sha256Digest&)> candidateKey{};
    bool transpose = false, zstdCold = false, splitVsc = true;
};
struct Stats {
    uint64_t logical = 0, packed = 0, index = 0, files = 0, aliases = 0, aliasBytes = 0;
    uint64_t refs = 0, extents = 0, waves = 0, lz4 = 0;
    uint64_t units[KindCount]{}, reused[KindCount]{}, saved[KindCount]{};
};
void pack(const fs::path& output, const Options& options);
Stats verify(const fs::path& archive, const Options& source = {}, const fs::path& extract = {});
uint32_t crc32(const uint8_t* p, size_t n, uint32_t seed = 0);
std::string key(std::string path);

// The hash selects candidates only. A second distinct value in a bucket
// must remain available for subsequent matches.
class Candidates {
    std::multimap<Sha256Digest, uint32_t> entries;

public:
    template <class Equal> uint32_t intern(const Sha256Digest& hash, uint32_t next, Equal equal) {
        auto range = entries.equal_range(hash);
        for (auto it = range.first; it != range.second; ++it)
            if (equal(it->second)) return it->second;
        entries.emplace_hint(range.second, hash, next);
        return next;
    }
};
} // namespace amr::mpk2
