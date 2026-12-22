#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace amr {

// Scalar parameters that Kismet or script set on a material instance, by the
// path of the instance. Renderers copy values, never VM pointers.
class MeMaterialParams {
public:
    // Parameter names have no case.
    static std::string key(const std::string& material, std::string parameter) {
        for (auto& c : parameter) if (c >= 'A' && c <= 'Z') c = char(c + 32);
        return material + ':' + parameter;
    }
    void set(const std::string& material, const std::string& parameter, float value) {
        auto [it, fresh] = values_.emplace(key(material, parameter), value);
        if (!fresh && it->second == value) return;
        it->second = value;
        ++revision_;
    }
    float get(const std::string& full_key, float fallback) const {
        const auto it = values_.find(full_key);
        return it == values_.end() ? fallback : it->second;
    }
    uint64_t revision() const { return revision_; }

private:
    std::unordered_map<std::string, float> values_;
    uint64_t revision_ = 1;
};

}  // namespace amr
