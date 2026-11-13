// Bounds-checked byte reader for UE3 package data (big-endian on Xbox 360).
// Errors are sticky: after the first out-of-range read every value is 0 and
// ok() stays false, so a parser can check once at the end of a block.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>

namespace amr {

class Reader {
public:
    Reader() = default;
    Reader(const uint8_t* data, size_t size, bool big_endian = true)
        : d_(data), n_(size), be_(big_endian) {}

    bool ok() const { return ok_; }
    size_t pos() const { return p_; }
    size_t size() const { return n_; }
    size_t remaining() const { return p_ <= n_ ? n_ - p_ : 0; }
    const uint8_t* data() const { return d_; }
    const uint8_t* here() const { return d_ + p_; }
    void seek(size_t p) {
        if (p > n_) { fail(); return; }
        p_ = p;
    }
    void skip(size_t k) { seek(p_ + k); }
    void fail() { ok_ = false; p_ = n_; }

    uint8_t u8() {
        if (!need(1)) return 0;
        return d_[p_++];
    }
    uint16_t u16() {
        if (!need(2)) return 0;
        uint16_t v = be_ ? uint16_t(d_[p_] << 8 | d_[p_ + 1]) : uint16_t(d_[p_ + 1] << 8 | d_[p_]);
        p_ += 2;
        return v;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        const uint8_t* b = d_ + p_;
        uint32_t v = be_ ? (uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3])
                         : (uint32_t(b[3]) << 24 | uint32_t(b[2]) << 16 | uint32_t(b[1]) << 8 | b[0]);
        p_ += 4;
        return v;
    }
    int32_t i32() { return int32_t(u32()); }
    uint64_t u64() {
        uint64_t a = u32(), b = u32();
        return be_ ? (a << 32 | b) : (b << 32 | a);
    }
    float f32() {
        uint32_t v = u32();
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    void bytes(void* out, size_t k) {
        if (!need(k)) { std::memset(out, 0, k); return; }
        std::memcpy(out, d_ + p_, k);
        p_ += k;
    }
    // FString: int32 length including the terminator; negative means UTF-16.
    // UTF-16 is narrowed to Latin-1 with '?' for anything above 0xFF; the
    // runtime keeps script strings as 8-bit (see docs/KNOWN_DIVERGENCES.md).
    std::string fstring() {
        int32_t n = i32();
        std::string s;
        if (n > 0) {
            if (!need(size_t(n))) return s;
            s.assign(reinterpret_cast<const char*>(d_ + p_), size_t(n));
            p_ += size_t(n);
        } else if (n < 0) {
            if (n < -(1 << 24) || !need(size_t(-n) * 2)) { fail(); return s; }
            s.reserve(size_t(-n));
            for (int32_t i = 0; i < -n; ++i) {
                uint16_t c = u16();
                s.push_back(c < 0x100 ? char(c) : '?');
            }
        }
        while (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }

private:
    bool need(size_t k) {
        if (!ok_ || k > n_ || p_ > n_ - k) { fail(); return false; }
        return true;
    }
    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    size_t p_ = 0;
    bool be_ = true;
    bool ok_ = true;
};

}  // namespace amr
