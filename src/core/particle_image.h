#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "stream.h"

namespace amr {
class Package;

namespace apt {

// APT1 uses little-endian records with section-local, one-based IDs (zero
// means absent). Each section is an indexed array of byte spans. Export IDs
// are one-based package indices. See docs/PARTICLE_COOK.md for record layouts.
enum Section {
    Omitted, Strings, Assets, Tables, Parameters, Operations, Materials,
    Textures, Lods, Slots, Templates, SectionCount
};

enum class Completion : uint32_t {
    TimeBound, KillHeight, SiblingRead, ParameterSpawn, Inconclusive
};

const char* completion_name(Completion completion);

using Bytes = std::vector<uint8_t>;
using Records = std::array<std::vector<Bytes>, SectionCount>;

struct Writer {
    Bytes bytes;
    void u8(uint8_t value) { bytes.push_back(value); }
    void u32(uint32_t value);
    void f32(float value);
    void append(const Bytes& data) { bytes.insert(bytes.end(), data.begin(), data.end()); }
};

uint64_t source_key(const Package& package);
Bytes encode(uint64_t source, const Records& sections);

class Image {
public:
    bool open(const std::string& path, const Package& package, std::string* error);
    bool decode(Bytes bytes, uint64_t expected_source, std::string* error);
    uint32_t count(Section section) const { return sections_[section].count; }
    Reader record(Section section, uint32_t id) const;
    std::string string(uint32_t id) const;
    // One encoded value list (including its dimension), with the class
    // default block searched when the override block omits this field.
    Reader parameter(uint32_t block, const std::string& field) const;
    size_t resident() const { return bytes_.capacity(); }
    bool omits(uint32_t export_id) const;

private:
    struct Span { uint32_t index = 0, count = 0; };
    std::array<Span, SectionCount> sections_{};
    Bytes bytes_;
};

} // namespace apt
} // namespace amr
