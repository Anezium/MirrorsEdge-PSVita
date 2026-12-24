#include "host/ui_picture.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>

#include "core/texture.h"

namespace amr {
namespace {

struct Pixels {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

Pixels read(Object* object, TextureCacheSet& caches) {
    Pixels out;
    TextureData data;
    if (object->cls && std::string(object->cls->path()).find("Material") != std::string::npos) {
        std::fprintf(stderr, "material\t%s\tnot drawn\n", object->cls->path().c_str());
        out.w = -1;
        return out;
    }
    std::string error;
    if (load_texture(object, caches, 0, &data, &error) && !data.mips.empty() &&
        decode_texture_mip(data.mips.front(), data.format, &out.rgba, &error)) {
        out.w = data.mips.front().width;
        out.h = data.mips.front().height;
    } else {
        std::fprintf(stderr, "texture\t%s\t%s\n", object->path().c_str(), error.c_str());
    }
    return out;
}

// Bilinear, the edge repeated.
void sample(const Pixels& p, float u, float v, float* out) {
    const float x = u * float(p.w) - .5f, y = v * float(p.h) - .5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    for (int c = 0; c < 4; ++c) out[c] = 0.f;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) {
            const auto* t = &p.rgba[4 * size_t(std::clamp(y0 + j, 0, p.h - 1) * p.w + std::clamp(x0 + i, 0, p.w - 1))];
            const float part = (i ? fx : 1.f - fx) * (j ? fy : 1.f - fy);
            for (int c = 0; c < 4; ++c) out[c] += part * float(t[c]) / 255.f;
        }
}

}  // namespace

bool write_ui_picture(const ui::DrawList& list, int width, int height, const std::string& game, const std::string& file) {
    TextureCacheSet caches(game + "/TdGame/CookedPC", TexturePlatform::GogPC);
    std::error_code ignored;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(game + "/TdGame/CookedPC/UI", ignored))
        if (entry.path().extension() == ".upk") caches.add_pc_owner(entry.path().stem().string(), entry.path().string());
    std::map<const Object*, Pixels> textures;
    std::vector<float> image(size_t(width * height) * 3, .25f);
    for (const auto& q : list.quads) {
        const Pixels* texture = nullptr;
        if (q.texture) {
            auto [it, fresh] = textures.try_emplace(q.texture);
            if (fresh) it->second = read(q.texture, caches);
            texture = &it->second;
            if (texture->w < 0) continue;
        }
        // The rectangles of the interface are upright. A pixel belongs to one when its middle is inside.
        const float w = q.x[1] - q.x[0], h = q.y[2] - q.y[0];
        if (!(w > 0.f) || !(h > 0.f)) continue;
        const int x0 = std::max(0, int(std::ceil(q.x[0] - .5f))), x1 = std::min(width, int(std::ceil(q.x[1] - .5f)));
        const int y0 = std::max(0, int(std::ceil(q.y[0] - .5f))), y1 = std::min(height, int(std::ceil(q.y[2] - .5f)));
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                float t[4] = {1.f, 1.f, 1.f, 1.f};
                if (texture && texture->w)
                    sample(*texture, q.u0 + (q.u1 - q.u0) * (float(x) + .5f - q.x[0]) / w,
                           q.v0 + (q.v1 - q.v0) * (float(y) + .5f - q.y[0]) / h, t);
                else if (texture)
                    t[1] = 0.f, t[3] = .5f;
                const float a = std::clamp(t[3] * q.color[3], 0.f, 1.f);
                auto* to = &image[3 * size_t(y * width + x)];
                for (int c = 0; c < 3; ++c) to[c] = to[c] * (1.f - a) + std::clamp(t[c] * q.color[c], 0.f, 1.f) * a;
            }
    }
    std::ofstream out(file, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (const float v : image) out.put(char(uint8_t(std::lround(std::clamp(v, 0.f, 1.f) * 255.f))));
    return bool(out);
}

}  // namespace amr
