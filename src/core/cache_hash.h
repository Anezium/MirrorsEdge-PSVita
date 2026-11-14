// Fast non-cryptographic cache identity: two independently seeded XXH32 lanes.
// Fixed little-endian words, 32-bit arithmetic; not a security signature.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
namespace amr {
class CacheHash {
public:
    CacheHash();
    void update(const void* data, size_t size);
    uint64_t digest() const;
private:
    void block(const uint8_t* p);
    uint32_t state_[2][4];
    uint64_t size_ = 0;
    uint8_t tail_[16]{};
    size_t tail_size_ = 0;
};
bool cache_hash_file(const std::string& path, uint64_t* size, uint64_t* hash);
}  // namespace amr
