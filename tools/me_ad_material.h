#pragma once

// Offline evaluation of the two SP00/SP01 billboard graphs. This keeps
// the level shader at one colour sample, plus the usual lighting.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/material.h"
#include "core/package.h"
#include "core/particle_source.h"
#include "core/texture.h"
#include "host/bc1_encode.h"

namespace amr::me {

struct AdMaterial {
    Object* mask = nullptr;
    Object* dirt = nullptr;
    std::array<float, 3> color{}, metal{};
    float dirt_factor = 0.f, emission = 0.f;
    int metal_channel = 0, dirt_channel = 1;
    bool old = false;
};

namespace ads {

inline apt::Value parameter(Object* instance, const char* list, Name key) {
    auto values = apt::property(instance, list);
    for (int i = 0; i < values.array().num; ++i) {
        const auto row = values.element(i);
        if (row.field("ParameterName").as<Name>(PropKind::Name) == key)
            return row.field("ParameterValue");
    }
    return {};
}

// A cooked FStaticParameterSet can occur twice in a v536 instance, once
// for each shader platform. Bind by the expression GUID AND the local
// FName. Do not select a switch by its offset in one particular asset.
inline int static_value(const Object* instance, const std::vector<uint8_t>& data, Object* expression,
                        Name key, bool mask) {
    using Guid = std::array<uint32_t, 4>;
    const auto guid = apt::property(expression, "ExpressionGUID").as<Guid>(PropKind::Struct);
    if (guid == Guid{}) return -1;
    const size_t words = mask ? 4 : 1, bytes = 12 + words * 4;
    int result = -1;
    for (size_t i = bytes; i + sizeof guid <= data.size(); ++i) {
        if (std::memcmp(data.data() + i, guid.data(), sizeof guid)) continue;
        Reader r(data.data() + i - bytes, bytes, false);
        if (instance->package->read_name(r) != key || !r.ok()) continue;
        int value = 0;
        for (size_t k = 0; k < words; ++k) {
            const uint32_t bit = r.u32();
            if (bit > 1) throw std::runtime_error(instance->path() + ": invalid static channel");
            value |= int(bit << k);
        }
        if (r.u32() > 1 || !r.ok() || (result >= 0 && value != result))
            throw std::runtime_error(instance->path() + ": inconsistent static parameter");
        result = value;
    }
    return result;
}

inline int channel(int bits) {
    for (int i = 0; i < 4; ++i) if (bits == (1 << i)) return i;
    throw std::runtime_error("expected a single advertisement mask channel");
}

}  // namespace ads

inline AdMaterial ad_material(const MaterialInfo& info) {
    using apt::property;
    AdMaterial out;
    Object* base = info.material;
    std::vector<Object*> instances;
    for (int depth = 0; depth < 16 && apt::is_a(base, "MaterialInstance"); ++depth) {
        instances.push_back(base);
        base = property(base, "Parent").object();
    }
    if (!base || !base->package || !base->package->summary().is_me()) return out;
    out.old = base->path() == "M_ads.M_Ad_OLD_BaseMat";
    if (!out.old && base->path() != "M_Advertisement.M_Ad_BaseMat") return out;
    if (!info.texture || info.uv_channel != 1 || info.uv_scale[0] != 1.f || info.uv_scale[1] != 1.f)
        throw std::runtime_error(info.name + ": invalid advertisement input");

    const auto expressions = property(base, "Expressions");
    auto find = [&](Name key) -> Object* {
        for (int i = 0; i < expressions.array().num; ++i) {
            Object* e = expressions.element(i).object();
            if (property(e, "ParameterName").as<Name>(PropKind::Name) == key) return e;
        }
        throw std::runtime_error(base->path() + ": missing " + names().str(key));
    };
    auto value = [&](const char* name, const char* list, const char* field = "DefaultValue") {
        const Name key = names().make(name);
        for (Object* instance : instances) {
            const auto v = ads::parameter(instance, list, key);
            if (v.data) return v;
        }
        return property(find(key), field);
    };
    std::vector<std::vector<uint8_t>> permutations(instances.size());
    for (size_t i = 0; i < instances.size(); ++i) {
        auto* obj = instances[i];
        if (!property(obj, "bHasStaticPermutationResource").flag()) continue;
        if (!obj->package || obj->export_index < 0 ||
            !obj->package->read_native_export(obj->export_index, permutations[i]))
            throw std::runtime_error(obj->path() + ": missing static material parameters");
    }
    auto setting = [&](const char* name, bool mask = false) {
        const auto key = names().make(name);
        Object* e = find(key);
        for (size_t i = 0; i < instances.size(); ++i) {
            const int v = ads::static_value(instances[i], permutations[i], e, key, mask);
            if (v >= 0) return v;
        }
        if (!mask) return int(property(e, "DefaultValue").flag());
        int bits = 0;
        for (auto k : {"DefaultA", "DefaultB", "DefaultG", "DefaultR"})
            bits = bits * 2 + int(property(e, k).flag());
        return bits;
    };
    auto scalar = [&](const char* name) {
        return value(name, "ScalarParameterValues").as<float>(PropKind::Float, -1.f);
    };
    if (setting("FullColorTexture") || (!out.old && (!setting("Invert") || scalar("Frame&Dirt On/Off") != 1.f)))
        throw std::runtime_error(info.name + ": unsupported billboard permutation");
    out.metal_channel = ads::channel(setting("MetalMask", true));
    out.dirt_channel = ads::channel(setting("Dirtmask", true));
    out.mask = value("DirtTexture", "TextureParameterValues", "Texture").object();
    auto color = [&](const char* name) {
        const auto c = value(name, "VectorParameterValues")
                           .as<std::array<float, 3>>(PropKind::Struct, {-1.f, -1.f, -1.f});
        for (auto v : c)
            if (!std::isfinite(v) || v < 0.f) throw std::runtime_error(info.name + ": invalid " + name);
        return c;
    };
    out.color = color("AdColor");
    out.metal = color("MetalColor");
    out.dirt_factor = scalar("DirtFactor");
    out.emission = scalar("EmissiveAmount");
    out.dirt = out.mask;
    if (out.old) {
        // The legacy graph samples the dirt at 0.8 times UV1, independently
        // of the override used for its metal mask.
        out.dirt = nullptr;
        for (int i = 0; i < expressions.array().num; ++i) {
            auto* sample = expressions.element(i).object();
            auto* uv = property(sample, "Coordinates").field("Expression").object();
            if (!uv || property(uv, "CoordinateIndex").as<int32_t>(PropKind::Int) != 1 ||
                property(uv, "UTiling").as<float>(PropKind::Float) != .8f ||
                property(uv, "VTiling").as<float>(PropKind::Float) != .8f) continue;
            auto* tex = property(sample, "Texture").object();
            if (tex && tex->name == names().make("T_Ad_Dirt_M")) out.dirt = tex;
        }
    }
    if (!out.mask || !out.dirt || !(out.emission >= 0.f && out.emission <= 1.f) ||
        !(out.dirt_factor >= 0.f && out.dirt_factor <= 1.f))
        throw std::runtime_error(info.name + ": invalid billboard layers");
    return out;
}

namespace ads {

// Source texture flags describe PC sampling. Filter after conversion to
// linear light, with wrapped coordinates at the borders.
struct Plane {
    int w, h;
    std::vector<uint8_t> pixels;
    float linear[256];

    explicit Plane(const TextureData& data) {
        if (data.mips.empty()) throw std::runtime_error(data.name + ": missing billboard mip");
        const auto& m = data.mips.front();
        w = m.width;
        h = m.height;
        std::string why;
        if (w < 1 || h < 1 || !decode_texture_mip(m, data.format, &pixels, &why) ||
            pixels.size() != size_t(w) * h * 4)
            throw std::runtime_error(data.name + ": invalid billboard texture " + why);
        for (int i = 0; i < 256; ++i) linear[i] = data.srgb ? std::pow(i / 255.f, 2.2f) : i / 255.f;
    }
    float at(int x, int y, int c) const {
        const auto byte = pixels[4 * (size_t(y)*w + x) + c];
        return c == 3 ? byte / 255.f : linear[byte];
    }
    float sample(float u, float v, int c) const {
        const float x = u*w - .5f, y = v*h - .5f;
        const int px = int(std::floor(x)), py = int(std::floor(y));
        const int x0 = (px+w)%w, x1 = (px+1)%w, y0 = (py+h)%h, y1 = (py+1)%h;
        const float fx = x-px, fy = y-py;
        return (1.f-fy)*((1.f-fx)*at(x0, y0, c) + fx*at(x1, y0, c)) +
                     fy*((1.f-fx)*at(x0, y1, c) + fx*at(x1, y1, c));
    }
};

inline float diffuse(const AdMaterial& ad, int c, float image, float dirt, float metal) {
    const float t = ad.old ? 1.f - image : image;
    const float logo = t + (1.f - t) * ad.color[c];
    const float aged = logo * (ad.dirt_factor + (1.f - ad.dirt_factor) * dirt);
    return ad.metal[c] + (aged - ad.metal[c]) * metal;
}

}  // namespace ads

template<class Load>
TextureData bake_ad(const AdMaterial& ad, const TextureData& texture, Load load) {
    const ads::Plane source(texture), mask(load(ad.mask));
    std::unique_ptr<ads::Plane> other;
    if (ad.dirt != ad.mask) other = std::make_unique<ads::Plane>(load(ad.dirt));
    const auto& layer = other ? *other : mask;
    const float tile = ad.old ? .8f : 1.f;
    std::vector<float> rgb(size_t(source.w) * source.h * 3);
    for (int y = 0; y < source.h; ++y) {
        for (int x = 0; x < source.w; ++x) {
            const float u = (x + .5f) / source.w, v = (y + .5f) / source.h;
            const float dirt = layer.sample(tile*u, tile*v, ad.dirt_channel);
            const float metal = mask.sample(u, v, ad.metal_channel);
            for (int c = 0; c < 3; ++c) {
                const float t = source.at(x, y, ad.old ? 1 : c);
                rgb[3*(size_t(y)*source.w + x) + c] = ads::diffuse(ad, c, t, dirt, metal);
            }
        }
    }
    return encode_linear_bc1(texture.name, std::move(rgb), source.w, source.h);
}

}  // namespace amr::me
