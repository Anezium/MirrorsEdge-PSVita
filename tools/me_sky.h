#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/mesh.h"
#include "core/props.h"
#include "core/texture.h"

namespace amr::me {

// The vertical transform is 4V + offset. Integer offsets disappear only
// on wrapping axes. Each output row covers one source texel centre.
inline int dome_cloud_row(int y, int height, float offset, bool clamp) {
    if (!clamp) return y % height;
    return int(std::clamp(y + offset * height, 0.f, float(height - 1)));
}

inline bool dome_clamps(Object* texture, const char* axis) {
    const auto* p = texture->cls->find_prop(names().make(axis));
    if (p && p->pk == PropKind::Byte && p->ref && p->ref->kind == ObjKind::Enum && texture->props) {
        const auto& values = static_cast<const Enum*>(p->ref)->values;
        const auto i = texture->props[p->offset];
        if (i < values.size()) {
            if (values[i] == names().make("TA_Clamp")) return true;
            if (values[i] == names().make("TA_Wrap")) return false;
        }
    }
    throw std::runtime_error(texture->path() + ": unsupported sky address " + axis);
}

// The supplied dome has constant FColor along each latitude. Bake the
// emissive expression in UV space, preserving its HDR range until resolve.
inline TextureData bake_dome(Object* material, const RenderMesh& mesh, Object* texture,
                             const TextureData& clouds) {
    auto link = [](Object* node, const char* port, const char* kind) {
        const auto* input = node->cls->find_prop(names().make(port));
        auto* type = input && input->pk == PropKind::Struct ? prop_struct_type(input) : nullptr;
        const auto* ref = type ? type->find_prop(names().make("Expression")) : nullptr;
        Object* value = nullptr;
        if (node->props && ref && ref->pk == PropKind::Object)
            std::memcpy(&value, node->props + input->offset + ref->offset, sizeof value);
        if (!value || !value->cls || value->cls->name != names().make(kind))
            throw std::runtime_error(node->path() + ": unexpected sky input " + port);
        return value;
    };
    auto number = [](Object* node, const char* key) {
        const auto* p = node->cls->find_prop(names().make(key));
        if (!node->props || !p || p->pk != PropKind::Float)
            throw std::runtime_error(node->path() + ": missing sky constant");
        float v;
        std::memcpy(&v, node->props + p->offset, sizeof v);
        if (!std::isfinite(v)) throw std::runtime_error("nonfinite sky constant");
        return v;
    };
    auto* product = link(material, "EmissiveColor", "MaterialExpressionMultiply");
    const float gain = number(link(product, "A", "MaterialExpressionConstant"), "R");
    auto* blend = link(product, "B", "MaterialExpressionLinearInterpolate");
    auto* sample = link(blend, "A", "MaterialExpressionTextureSample");
    auto* tint = link(blend, "B", "MaterialExpressionMultiply");
    link(tint, "A", "MaterialExpressionVertexColor");
    auto* rgb = link(tint, "B", "MaterialExpressionConstant3Vector");
    const float color[] = {number(rgb, "R"), number(rgb, "G"), number(rgb, "B")};
    auto* shift = link(sample, "Coordinates", "MaterialExpressionAdd");
    const float offset = number(link(shift, "A", "MaterialExpressionConstant"), "R");
    auto* uv = link(shift, "B", "MaterialExpressionMultiply");
    link(uv, "B", "MaterialExpressionTextureCoordinate");
    auto* tile = link(uv, "A", "MaterialExpressionConstant2Vector");
    const auto* tp = sample->cls->find_prop(names().make("Texture"));
    Object* source = nullptr;
    if (tp && tp->pk == PropKind::Object && sample->props)
        std::memcpy(&source, sample->props + tp->offset, sizeof source);
    if (source != texture || !texture || link(blend, "Alpha", "MaterialExpressionTextureSample") != sample ||
        offset != std::floor(offset) || number(tile, "R") != 1.f || number(tile, "G") != 4.f)
        throw std::runtime_error("unsupported dome sampling graph");

    if (dome_clamps(texture, "AddressX") && offset != 0.f)
        throw std::runtime_error("expected a wrapping sky longitude");
    const bool clamp_y = dome_clamps(texture, "AddressY");
    std::map<float, std::array<float, 3>> rings;
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto packed = mesh.vertex_colors.at(i);
        auto& ring = rings[mesh.vertices[i].v];
        for (int c = 0; c < 3; ++c)
            ring[c] = color[c] * float((packed >> (16 - 8 * c)) & 255) / 255.f;
    }
    if (rings.size() < 2) throw std::runtime_error("missing dome color gradient");
    const auto it = std::find_if(clouds.mips.begin(), clouds.mips.end(),
                                 [](const auto& m) { return m.width <= 1024; });
    if (it == clouds.mips.end() || it->width < 1 || it->height < 1 || it->height > 512)
        throw std::runtime_error("invalid dome cloud texture");
    std::string why;
    std::vector<uint8_t> rgba;
    if (!decode_texture_mip(*it, clouds.format, &rgba, &why)) throw std::runtime_error(why);
    TextureData sky;
    sky.name = "OscarSky";
    sky.clamp_v = true;  // the poles are distinct even with wrapping source clouds
    sky.format = TextureFormat::RGB9E5;
    auto& mip = sky.mips.emplace_back();
    sky.width = mip.width = it->width;
    sky.height = mip.height = it->height * 4;
    mip.data.resize(size_t(mip.width) * mip.height * 4);
    for (int y = 0; y < mip.height; ++y) {
        const int row = dome_cloud_row(y, it->height, offset, clamp_y);
        const float v = (y + .5f) / mip.height;
        auto hi = rings.lower_bound(v);
        if (hi == rings.end()) --hi;
        const auto lo = hi == rings.begin() ? hi : std::prev(hi);
        const float t = hi == lo ? 0.f : std::clamp((v - lo->first) / (hi->first - lo->first), 0.f, 1.f);
        for (int x = 0; x < mip.width; ++x) {
            const auto* src = rgba.data() + (row * it->width + x) * 4;
            const float alpha = src[3] / 255.f;
            float result[3];
            for (int k = 0; k < 3; ++k) {
                const float background = lo->second[k] + t * (hi->second[k] - lo->second[k]);
                const float cloud = std::pow(src[k] / 255.f, clouds.srgb ? 2.2f : 1.f);
                result[k] = gain * (cloud + alpha * (background - cloud));
            }
            const auto pixel = encode_rgb9e5(result[0], result[1], result[2]);
            std::memcpy(mip.data.data() + size_t(y * mip.width + x) * 4, &pixel, 4);
        }
    }
    return sky;
}
}  // namespace amr::me
