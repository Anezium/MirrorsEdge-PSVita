#pragma once

#include <cstdint>
#include <unordered_set>
#include <vector>

namespace amr {
struct Object;

// Most membership checks during an unload concern survivors. Use a 4 KiB
// bit table to reject misses before probing the hash set. Only the exact set
// may confirm a removal. Some VM objects have already been freed, so hash
// the pointer values without reading the objects or their IDs.
class RemovalFilter {
public:
    explicit RemovalFilter(const std::unordered_set<Object*>& objects)
        : objects_(objects) {
        if (objects_.size() < 16) return;
        bits_.resize((1u << kSlotBits) / 32);
        for (Object* o : objects_) {
            const uint32_t i = slot(o);
            bits_[i >> 5] |= 1u << (i & 31);
        }
    }

    bool contains(Object* o) const {
        if (bits_.empty()) return objects_.count(o) != 0;
        const uint32_t i = slot(o);
        return (bits_[i >> 5] & (1u << (i & 31))) && objects_.count(o);
    }

private:
    static constexpr unsigned kSlotBits = 15;
    static uint32_t slot(const Object* o) {
        const uint32_t key = uint32_t(reinterpret_cast<uintptr_t>(o));
        return (key * 0x9e3779b1u) >> (32 - kSlotBits);
    }

    const std::unordered_set<Object*>& objects_;
    std::vector<uint32_t> bits_;
};

}  // namespace amr
