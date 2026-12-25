// Draws a cooked scene from a camera that moves, with the geometry that the
// console would send to its GPU at that moment: the same vertices
// (batch_irradiance_scene), the same draw list and indices (SceneLodStream),
// the same mip and bilinear filters. A still camera at full detail cannot show
// a fault that comes with a level of detail or a mip.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "core/me_beam.h"
#include "core/me_waves.h"
#include "core/mesh.h"
#include "core/texture.h"
#include "host/me_aircraft.h"
#include "vita/beam_sides.h"
#include "vita/decal.h"
#include "vita/mirror_file.h"
#include "vita/scene_batch.h"
#include "vita/scene_file.h"
#include "vita/scene_lod_stream.h"

namespace amr::me::path_view {

struct View {
    std::string zone, name;
    float eye[3]{}, yaw = 0, pitch = 0;  // radians
    float fov = 85.424f;                 // horizontal, degrees
    float exposure = 1, gamma = 2;
    bool true_depth = false;  // beams of light fade before the surface behind them, not before the measured room
    double seconds = 0;       // place of the moving noise in shafts of light
    bool beam_backs = false;  // draws beams from behind too where they are dark, as beam_backs.flag does
};

// One pixel of one triangle of a beam (core/me_beam.h) that no opaque surface hides: what the fragment program runs for.
struct BeamFragment {
    size_t pixel;
    const vita::SceneDraw& draw;
    const vita::SceneMaterial& material;
    const uint32_t* corner;
    const float* weight;
    float depth, light;  // light before colour and exposure
    bool back;           // the triangle turns its other side to the eye
    const float* sample; // the two texels that it read
};
using BeamSeen = std::function<void(const BeamFragment&)>;

// One pixel that shows a picture, not a light page: how many texels of its largest level one console pixel steps over,
// along the longer side, which picks the level, and along the shorter one. Under one the picture is stretched.
struct TextureFragment {
    size_t pixel;
    int draw;  // in the geometry of the view
    float longer, shorter;
    bool blended;
};
using TextureSeen = std::function<void(const TextureFragment&)>;

// Times the pull of the console. A larger one shows the pixels where a decal loses against its own wall.
inline float decal_pull = 1;
// Multiply the light itself, as the PC does, in place of the short form of the console.
inline bool decals_exact = false;

// All levels, as stored: the console filters the stored values and decodes sRGB after it.
struct Chain {
    struct Level { int w, h; std::vector<float> rgba; };
    std::vector<Level> levels;
    bool srgb = false, clamp_v = false;

    void bilinear(const Level& l, float u, float v, float out[4]) const {
        const float x = u * l.w - .5f, y = v * l.h - .5f, fx = x - std::floor(x), fy = y - std::floor(y);
        const auto wrap = [](int i, int n) { i %= n; return i < 0 ? i + n : i; };
        const int x0 = wrap(int(std::floor(x)), l.w), x1 = wrap(int(std::floor(x)) + 1, l.w);
        int y0 = int(std::floor(y)), y1 = y0 + 1;
        if (clamp_v) { y0 = std::clamp(y0, 0, l.h - 1); y1 = std::clamp(y1, 0, l.h - 1); }
        else { y0 = wrap(y0, l.h); y1 = wrap(y1, l.h); }
        for (int k = 0; k < 4; ++k) {
            const auto at = [&](int px, int py) { return l.rgba[(size_t(py) * l.w + px) * 4 + k]; };
            out[k] = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) + (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
        }
    }
    // du, dv: change of the coordinates over one console pixel, both directions.
    void sample(float u, float v, const float du[2], const float dv[2], float out[4]) const {
        if (levels.empty()) { std::fill_n(out, 4, 1.f); return; }
        const auto& top = levels.front();
        float span = 0;
        for (int i = 0; i < 2; ++i) span = std::max(span, std::hypot(du[i] * top.w, dv[i] * top.h));
        const float level = std::clamp(std::log2(std::max(span, 1e-6f)), 0.f, float(levels.size() - 1));
        const int a = int(level), b = std::min(a + 1, int(levels.size()) - 1);
        bilinear(levels[a], u, v, out);
        if (b == a) return;
        float far_[4];
        bilinear(levels[b], u, v, far_);
        for (int k = 0; k < 4; ++k) out[k] += (far_[k] - out[k]) * (level - a);
    }
};

// Curve of the console programs for the colour of a texture (decodeXbox in shaders/tex_lit_f.cg).
inline float decode_srgb(float x) {
    return std::max({x * 255 / 1023, x * 510 / 1023 - 64 / 1023.f, x * (387 * 255.f / (96 * 1023)) - 259 / 1023.f,
                     x * (508 * 255.f / (63 * 1023)) + 1 - 508 * 255.f / (63 * 1023)});
}

inline bool read_chain(const TextureData& tex, Chain* out, std::string* why) {
    out->srgb = tex.srgb;
    out->clamp_v = tex.clamp_v;
    for (const auto& mip : tex.mips) {
        Chain::Level l{mip.width, mip.height, {}};
        l.rgba.resize(size_t(l.w) * l.h * 4);
        if (tex.format == TextureFormat::RGB9E5) {
            if (mip.data.size() < size_t(l.w) * l.h * 4) { *why = "short mip"; return false; }
            for (size_t i = 0; i < size_t(l.w) * l.h; ++i) {
                uint32_t v;
                std::memcpy(&v, mip.data.data() + i * 4, 4);
                decode_rgb9e5(v, &l.rgba[i * 4]);
                l.rgba[i * 4 + 3] = 1;
            }
        } else {
            std::vector<uint8_t> raw;
            if (!decode_texture_mip(mip, tex.format, &raw, why)) return false;
            if (raw.size() < l.rgba.size()) { *why = "short mip"; return false; }
            for (size_t i = 0; i < l.rgba.size(); ++i) l.rgba[i] = raw[i] / 255.f;
        }
        out->levels.push_back(std::move(l));
    }
    if (out->levels.empty()) { *why = "no mip"; return false; }
    return true;
}


// Draw list and 16-bit indices, relative to the first vertex of each draw.
struct Geometry {
    std::vector<vita::SceneDraw> draws;
    std::vector<uint16_t> indices;
};

struct Picture {
    int w = 0, h = 0;
    std::vector<float> rgb;       // linear, before exposure, blended surfaces included
    std::vector<uint8_t> added;   // an additive surface is in front
    std::vector<float> light;     // light map or vertex light of the opaque surface
    std::vector<int32_t> vertex;  // a vertex of the opaque triangle, -1 for the sky
    std::vector<float> depth;
    std::vector<uint8_t> covered; // something blended is in front
    std::map<int, std::array<size_t, 2>> pixels;  // of each draw: opaque ones that are seen, blended ones that are drawn
    float at(const View& v, size_t pixel, int k) const {
        return std::pow(std::clamp(rgb[pixel * 3 + k] * v.exposure, 0.f, 1.f), 1 / v.gamma);
    }
};

// What a drawn reflection needs, from the sidecar of the cook.
struct Reflections {
    struct Row { int cube = -1; float mean[3]{}; bool edge = false; Chain gain, square; int bump = -1; float tile[2]{}; float exponent = 0, alpha[2]{-1, -1}; Chain side[4]; };  // Fresnel: the reflected part and the change of the rest, from the front and along the surface
    struct Frame { float normal[3], tangent[3], side; };
    std::map<int, Row> rows;  // by material
    std::vector<MeCubeImage> cubes;
    std::vector<std::string> names;
    std::map<int, Chain> bumps;
    static Chain smaller(Chain::Level l) {
        Chain c;
        c.levels.push_back(l);
        while (l.w > 1 && l.h > 1) {
            Chain::Level m{l.w / 2, l.h / 2, std::vector<float>(size_t(l.w / 2) * (l.h / 2) * 4)};
            for (int y = 0; y < m.h; ++y) for (int x = 0; x < m.w; ++x) for (int k = 0; k < 4; ++k)
                for (int n = 0; n < 4; ++n) m.rgba[(size_t(y) * m.w + x) * 4 + k] += l.rgba[(size_t(y * 2 + (n >> 1)) * l.w + x * 2 + (n & 1)) * 4 + k] / 4;
            c.levels.push_back(m);
            l = std::move(m);
        }
        return c;
    }
    std::vector<Frame> frames;  // by vertex
    float strength = 1, least = 0;
    // --reflect-short: what the console draws, from the rows and pictures of the cook (vita/mirror_file.h).
    struct Look { vita::MirrorLook look; float amount = 0; int side = 0; std::vector<uint8_t> rgba; };
    std::map<std::string, Look> looks;  // by name and picture of the material
    std::vector<const Look*> shown;     // by material
    bool read_short(const std::filesystem::path& dir, const vita::SceneData& scene, int side) {
        std::ifstream in(dir / "mirrors.tsv");
        std::string line;
        std::getline(in, line);
        while (std::getline(in, line)) {
            std::istringstream s(line);
            std::string name, texture, cube, sky;
            for (auto* v : {&name, &texture, &cube, &sky}) std::getline(s, *v, '\t');
            Look l;
            float moves, left;
            s >> l.amount >> moves >> left;
            for (auto* v : {l.look.at, l.look.by, l.look.mean}) s >> v[0] >> v[1] >> v[2];
            std::ifstream file(dir / sky, std::ios::binary);
            vita::MirrorSky head;
            if (!s || !file.read(reinterpret_cast<char*>(&head), sizeof head)) return false;
            for (; int(head.side) > side; head.side /= 2) file.seekg(std::streamoff(head.side) * head.side / 2, std::ios::cur);
            TextureMip mip;
            mip.width = mip.height = l.side = int(head.side);
            mip.data.resize(size_t(l.side) * l.side / 2);
            std::string why;
            if (!file.read(reinterpret_cast<char*>(mip.data.data()), std::streamsize(mip.data.size())) ||
                !decode_texture_mip(mip, TextureFormat::DXT1, &l.rgba, &why)) return false;
            looks[name + '\t' + texture] = std::move(l);
        }
        for (const auto& m : scene.materials) {
            const auto found = looks.find(m.name + '\t' + (m.texture_index < 0 ? "-" : scene.textures[size_t(m.texture_index)]));
            shown.push_back(found == looks.end() || found->second.amount <= least ? nullptr : &found->second);
        }
        return !looks.empty();
    }
    static void short_light(const Look& l, const float d[3], float to[3]) {
        float uv[2];
        vita::mirror_place(d, uv);
        const float x = uv[0] * l.side - .5f, y = uv[1] * l.side - .5f, fx = x - std::floor(x), fy = y - std::floor(y);
        const auto at = [&](float px, float py, int k) {
            const int i = std::clamp(int(std::floor(px)), 0, l.side - 1), j = std::clamp(int(std::floor(py)), 0, l.side - 1);
            return l.rgba[(size_t(j) * l.side + i) * 4 + k] / 255.f;
        };
        for (int k = 0; k < 3; ++k) {
            const float r = (at(x, y, k) * (1 - fx) + at(x + 1, y, k) * fx) * (1 - fy) + (at(x, y + 1, k) * (1 - fx) + at(x + 1, y + 1, k) * fx) * fy;
            to[k] = r * r - l.look.mean[k];
        }
    }
    int axes = std::getenv("ME_CUBE_AXES") ? std::atoi(std::getenv("ME_CUBE_AXES")) : 0;  // bit 0 exchanges the first two, 1 and 2 turn their signs
    bool read(const std::filesystem::path& dir, int side) {
        std::ifstream in(dir / "reflect.tsv"), gains(dir / "reflect.gain", std::ios::binary), edges(dir / "reflect.edge", std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            std::istringstream s(line);
            int slot, count, w, h; std::string path, path_of_bump;
            Row r;
            s >> slot >> r.cube >> path >> count >> r.edge >> w >> h >> r.mean[0] >> r.mean[1] >> r.mean[2] >> r.bump >> r.tile[0] >> r.tile[1] >> path_of_bump >> r.exponent >> r.alpha[0] >> r.alpha[1];
            if (!s) return false;
            Chain::Level l{w, h, std::vector<float>(size_t(w) * h * 4)}, l2 = l;
            for (size_t i = 0; i < size_t(w) * h; ++i) for (int k = 0; k < 3; ++k) {
                gains.read(reinterpret_cast<char*>(&l.rgba[i * 4 + k]), 4);
                gains.read(reinterpret_cast<char*>(&l2.rgba[i * 4 + k]), 4);
            }
            if (r.exponent > 0) {
                Chain::Level e[4];
                for (auto& x : e) x = {w, h, std::vector<float>(size_t(w) * h * 4)};
                for (size_t i = 0; i < size_t(w) * h; ++i) for (int k = 0; k < 3; ++k) for (auto& x : e) edges.read(reinterpret_cast<char*>(&x.rgba[i * 4 + k]), 4);
                if (!edges) return false;
                for (int j = 0; j < 4; ++j) r.side[j] = smaller(e[j]);
            }
            r.gain = smaller(l);
            r.square = smaller(l2);
            if (r.bump >= 0 && !bumps.count(r.bump)) {
                std::ifstream file(dir / ("reflect-n" + std::to_string(r.bump) + ".f32"), std::ios::binary);
                int32_t size[2]{};
                file.read(reinterpret_cast<char*>(size), 8);
                Chain::Level b{size[0], size[1], std::vector<float>(size_t(size[0]) * size[1] * 4)};
                file.read(reinterpret_cast<char*>(b.rgba.data()), std::streamsize(b.rgba.size() * 4));
                bumps[r.bump] = smaller(b);
            }
            while (int(cubes.size()) <= r.cube) {
                MeCubeImage image;
                std::ifstream file(dir / ("reflect-" + std::to_string(cubes.size()) + ".f32"), std::ios::binary);
                for (auto& f : image.faces) {
                    int32_t n = 0;
                    file.read(reinterpret_cast<char*>(&n), 4);
                    f.side = n; f.pixels.resize(size_t(n) * n);
                    file.read(reinterpret_cast<char*>(f.pixels.data()), std::streamsize(f.pixels.size() * 12));
                    for (; f.side > side; f.side /= 2) {
                        std::vector<std::array<float, 3>> half(size_t(f.side / 2) * (f.side / 2));
                        for (int y = 0; y < f.side / 2; ++y) for (int x = 0; x < f.side / 2; ++x) for (int k = 0; k < 3; ++k)
                            for (int q = 0; q < 4; ++q) half[size_t(y) * (f.side / 2) + x][k] += f.pixels[size_t(y * 2 + (q >> 1)) * f.side + x * 2 + (q & 1)][k] / 4;
                        f.pixels = std::move(half);
                    }
                }
                std::printf("cube %zu %s side %d\n", cubes.size(), path.c_str(), image.faces[0].side);
                cubes.push_back(std::move(image));
                names.push_back(path);
            }
            rows[slot] = std::move(r);
        }
        return !rows.empty() && read_frames(dir);
    }
    bool read_frames(const std::filesystem::path& dir) {
        std::ifstream all(dir / "reflect.frames", std::ios::binary);
        all.seekg(0, std::ios::end);
        if (!all) return false;
        frames.resize(size_t(all.tellg()) / sizeof(Frame));
        all.seekg(0);
        return bool(all.read(reinterpret_cast<char*>(frames.data()), std::streamsize(frames.size() * sizeof(Frame))));
    }
    // Light that the surface adds for a cube of one more than its mean, over the whole picture.
    static float amount(const Row& r) {
        float most = 0;
        const auto &a = r.gain.levels.front(), &b = r.square.levels.front();
        for (int k = 0; k < 3; ++k) {
            double sum = 0;
            for (size_t i = 0; i < a.rgba.size(); i += 4) sum += a.rgba[i + k] + 2 * r.mean[k] * b.rgba[i + k];
            most = std::max(most, float(sum * 4 / a.rgba.size()));
        }
        return most;
    }
    // Eye seen from the surface, in its frame, mirrored at its normal.
    std::array<float, 3> seen(const Row& r, const vita::SceneData& scene, const uint32_t v[3], const float w[3], const float eye[3], const float bend[3], float* facing) const {
        const auto d = mirrored(scene, v, w, eye, bend, facing);
        const float a = axes & 1 ? d[1] : d[0], c = axes & 1 ? d[0] : d[1];
        return cubes[r.cube].sample({axes & 2 ? -a : a, axes & 4 ? -c : c, d[2]});
    }
    std::array<float, 3> mirrored(const vita::SceneData& scene, const uint32_t v[3], const float w[3], const float eye[3], const float bend[3], float* facing) const {
        float d[3]{};
        for (int j = 0; j < 3; ++j) {
            const auto& p = scene.vertices[v[j]];
            const auto& f = frames[v[j]];
            const float to[3] = {eye[0] - p.x, eye[1] - p.y, eye[2] - p.z}, *n = f.normal, *t = f.tangent;
            const float b[3] = {(n[1] * t[2] - n[2] * t[1]) * f.side, (n[2] * t[0] - n[0] * t[2]) * f.side, (n[0] * t[1] - n[1] * t[0]) * f.side};
            for (int k = 0; k < 3; ++k) { d[0] += w[j] * to[k] * t[k]; d[1] += w[j] * to[k] * b[k]; d[2] += w[j] * to[k] * n[k]; }
        }
        const float in = 2 * (d[0] * bend[0] + d[1] * bend[1] + d[2] * bend[2]);
        *facing = in / 2 / std::max(1e-3f, std::hypot(d[0], d[1], d[2]));
        return {in * bend[0] - d[0], in * bend[1] - d[1], in * bend[2] - d[2]};
    }
};
inline const Reflections* reflections = nullptr;

using Textures = std::function<const Chain&(int)>;

// One thread. `scene` has passed through batch_irradiance_scene.
inline Picture draw(const vita::SceneData& scene, const Geometry& geometry, const Textures& texture,
                    const View& view, int width, int height, float console_width = 960, const BeamSeen& beam_seen = {},
                    const TextureSeen& texture_seen = {}) {
    using namespace vita;
    Picture out;
    out.w = width;
    out.h = height;
    const size_t pixels = size_t(width) * height;
    out.rgb.assign(pixels * 3, 0);
    out.light.assign(pixels * 3, 0);
    out.added.assign(pixels, 0);
    out.vertex.assign(pixels, -1);
    out.depth.assign(pixels, INFINITY);
    out.covered.assign(pixels, 0);
    const float tx = std::tan(view.fov * 3.14159265f / 360), ty = tx * height / width;
    const float cy = std::cos(view.yaw), sy = std::sin(view.yaw), cp = std::cos(view.pitch), sp = std::sin(view.pitch);
    const float fwd[3] = {cy * cp, sy * cp, sp}, right[3] = {-sy, cy, 0}, up[3] = {-cy * sp, -sy * sp, cp};
    std::vector<float> seen(scene.vertices.size() * 3);
    for (size_t i = 0; i < scene.vertices.size(); ++i) {
        const auto& v = scene.vertices[i];
        const float q[3] = {v.x - view.eye[0], v.y - view.eye[1], v.z - view.eye[2]};
        float* c = &seen[i * 3];
        c[0] = (q[0] * right[0] + q[1] * right[1] + q[2] * right[2]) / tx;
        c[1] = (q[0] * up[0] + q[1] * up[1] + q[2] * up[2]) / ty;
        c[2] = q[0] * fwd[0] + q[1] * fwd[1] + q[2] * fwd[2];
    }

    struct Hit { int draw = -1; uint32_t corner[3]{}; };
    // 'o' opaque, 'a' alpha, '*' multiply, 'm' darken and 'b' brighten by a decal, '+' linear light, 'd' the old additive at a fixed dim strength.
    struct Layer { float depth, rgb[3], alpha; char blend; int material; };
    std::vector<Hit> hits(pixels);
    std::vector<std::vector<Layer>> layers(pixels);

    struct Plane {  // barycentric weights on the ray of any pixel, inside the triangle or not
        float e1[3], e2[3], o[3], g[3];
        bool at(float rx, float ry, float w[3], float* depth, float* facing) const {
            const float r[3] = {rx, ry, 1};
            const float h[3] = {r[1] * e2[2] - r[2] * e2[1], r[2] * e2[0] - r[0] * e2[2], r[0] * e2[1] - r[1] * e2[0]};
            const float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
            if (std::abs(det) < 1e-12f) return false;
            w[1] = (o[0] * h[0] + o[1] * h[1] + o[2] * h[2]) / det;
            w[2] = (r[0] * g[0] + r[1] * g[1] + r[2] * g[2]) / det;
            w[0] = 1 - w[1] - w[2];
            *depth = (e2[0] * g[0] + e2[1] * g[1] + e2[2] * g[2]) / det;
            *facing = det;
            return true;
        }
    };
    const auto plane = [&](const uint32_t v[3]) {
        const float *a = &seen[size_t(v[0]) * 3], *b = &seen[size_t(v[1]) * 3], *c = &seen[size_t(v[2]) * 3];
        Plane p;
        for (int k = 0; k < 3; ++k) { p.e1[k] = b[k] - a[k]; p.e2[k] = c[k] - a[k]; p.o[k] = -a[k]; }
        const auto &o = p.o, &e1 = p.e1;
        p.g[0] = o[1] * e1[2] - o[2] * e1[1]; p.g[1] = o[2] * e1[0] - o[0] * e1[2]; p.g[2] = o[0] * e1[1] - o[1] * e1[0];
        return p;
    };
    const auto ray = [&](float x, float y, float r[2]) { r[0] = x / width * 2 - 1; r[1] = 1 - y / height * 2; };
    const float step = float(width) / console_width;  // one console pixel, in our pixels

    // Colour, light and alpha of a surface at a pixel.
    const auto shade = [&](const SceneDraw& d, const SceneMaterial& m, const uint32_t v[3], const Plane& p, int x, int y,
                           const float w[3], float depth, float rgb[3], float light[3], float* alpha, char* blend, bool back = false, float* steps = nullptr) {
        *alpha = 1;
        *blend = 'o';
        std::fill_n(light, 3, 1.f);
        if (m.has_depth_gain()) {
            *blend = '*';
            for (int k = 0; k < 3; ++k) rgb[k] = 1 + m.loi_color[0] * std::max(depth - m.loi_color[1], 0.f);
            return true;
        }
        if (m.is_beam()) {
            *blend = '+';
            const auto& chain = texture(m.texture_index);
            const auto kind = me::beam::unpack(m.flags);
            const float* behind = view.true_depth ? &out.depth[size_t(y) * width + x] : nullptr;
            float read[2]{};
            const float x_ = me::beam::at_pixel(kind,
                [&](int j, int k) { const auto& q = scene.vertices[v[j]]; return k == 0 ? q.x : k == 1 ? q.y : q.z; },
                [&](int j) { return reinterpret_cast<const uint8_t*>(&scene.vertices[v[j]]) + 12; }, w, view.eye, depth,
                [&](int layer, float s, float t) {
                    float texel[4];
                    chain.bilinear(chain.levels.front(), s, t, texel);
                    return read[layer] = texel[kind.kind == me::beam::Kind::Cone && layer ? 3 : 1];
                }, me::beam::scroll(view.seconds), behind);
            for (int k = 0; k < 3; ++k) rgb[k] = m.loi_color[k] * x_;
            if (beam_seen) beam_seen({size_t(y) * width + x, d, m, v, w, depth, x_, back, read});
            return true;
        }
        float near_[2][3];  // weights one console pixel to the right and below
        for (int i = 0; i < 2; ++i) {
            float r[2], z, f;
            ray(x + .5f + (i ? 0 : step), y + .5f + (i ? step : 0), r);
            if (!p.at(r[0], r[1], near_[i], &z, &f)) std::copy_n(w, 3, near_[i]);
        }
        float base[4] = {1, 1, 1, 1}, encoded[3] = {1, 1, 1}, seen_alpha = -1;
        const bool textured = m.texture_index >= 0;
        if (textured) {
            const auto uv = [&](const float q[3], int k) {
                float s = 0;
                for (int j = 0; j < 3; ++j) s += q[j] * half_to_float(k ? scene.vertices[v[j]].v : scene.vertices[v[j]].u);
                return s;
            };
            const auto& chain = texture(m.texture_index);
            const float u0 = uv(w, 0), v0 = uv(w, 1);
            const float du[2] = {uv(near_[0], 0) - u0, uv(near_[1], 0) - u0}, dv[2] = {uv(near_[0], 1) - v0, uv(near_[1], 1) - v0};
            const auto stepped = [&](const float su[2], const float sv[2]) {
                if (!steps || chain.levels.empty()) return;
                const auto& top = chain.levels.front();
                const float a[2] = {su[0] * top.w, sv[0] * top.h}, b[2] = {su[1] * top.w, sv[1] * top.h};
                const float sum = a[0] * a[0] + a[1] * a[1] + b[0] * b[0] + b[1] * b[1], area = a[0] * b[1] - a[1] * b[0];
                const float half = std::sqrt(std::max(0.f, sum * sum / 4 - area * area));
                const float most = std::sqrt(sum / 2 + half), least = std::sqrt(std::max(0.f, sum / 2 - half));
                // Of two reads of one picture, the one with the smaller steps asks for the larger picture.
                if (steps[0] > 0 && steps[0] <= most) return;
                steps[0] = most, steps[1] = least;
            };
            if (const auto sheet = m.has_added_light() ? me::waves::read(m.name) : std::nullopt) {
                for (const auto& side : {sheet->first, sheet->second}) {
                    const auto now = me::waves::placed(side, view.seconds);
                    const float su[2] = {du[0] * now[0], du[1] * now[0]}, sv[2] = {dv[0] * now[1], dv[1] * now[1]};
                    float one[4];
                    chain.sample(u0 * now[0] + now[2], v0 * now[1] + now[3], su, sv, one);
                    stepped(su, sv);
                    for (int k = 0; k < 3; ++k) base[k] *= chain.srgb ? decode_srgb(one[k]) : one[k];
                }
            } else {
                chain.sample(u0, v0, du, dv, base);
                stepped(du, dv);
                std::copy_n(base, 3, encoded);
                if (chain.srgb) for (int k = 0; k < 3; ++k) base[k] = decode_srgb(base[k]);
            }
        }
        if ((m.flags & kMaterialMasked) && base[3] < .5f) return false;
        if (m.flags & kMaterialVertexLight) {
            for (int k = 0; k < 3; ++k) {
                float s = 0;
                for (int j = 0; j < 3; ++j) {
                    uint16_t code;
                    std::memcpy(&code, reinterpret_cast<const char*>(&scene.vertices[v[j]]) + 16 + 2 * k, 2);
                    s += w[j] * half_to_float(code);
                }
                light[k] = std::pow(std::max(s, 0.f), 2.2f);
            }
        } else if (d.lightmap_index >= 0) {
            float uv[2]{};
            for (int j = 0; j < 3; ++j) {
                float s[2];
                std::memcpy(s, reinterpret_cast<const char*>(&scene.vertices[v[j]]) + 16, sizeof s);
                uv[0] += w[j] * s[0];
                uv[1] += w[j] * s[1];
            }
            float s[4];
            const auto& chain = texture(scene.lightmaps[d.lightmap_index].texture_index);
            chain.bilinear(chain.levels.front(), uv[0], uv[1], s);
            std::copy_n(s, 3, light);
        }
        // The vertex-lit shader multiplies encoded colours, by the gain too.
        const float gain = m.flags & kMaterialVertexLight ? std::pow(m.diffuse_gain(), 2.2f) : m.diffuse_gain();
        for (int k = 0; k < 3; ++k) rgb[k] = base[k] * m.base_color(k, textured) * gain * light[k];
        if (reflections && !reflections->shown.empty()) {
            const auto* l = d.material_index < 0 ? nullptr : reflections->shown[size_t(d.material_index)];
            if (l && !(m.flags & kMaterialVertexLight)) {
                const float flat[3] = {0, 0, 1};
                float facing, more[3];
                auto to = reflections->mirrored(scene, v, w, view.eye, flat, &facing);
                to[2] = std::max(to[2], 0.f);
                Reflections::short_light(*l, to.data(), more);
                for (int k = 0; k < 3; ++k)
                    rgb[k] = std::max(0.f, rgb[k] + (l->look.at[k] + l->look.by[k] * base[k] * m.base_color(k, textured) * gain) * more[k] * light[k]);
            }
        } else if (reflections) if (const auto row = reflections->rows.find(d.material_index); row != reflections->rows.end() && (reflections->least <= 0 || reflections->amount(row->second) > reflections->least)) {
            const auto uv = [&](const float q[3], int k) {
                float s = 0;
                for (int j = 0; j < 3; ++j) s += q[j] * half_to_float(k ? scene.vertices[v[j]].v : scene.vertices[v[j]].u);
                return s;
            };
            const float u0 = uv(w, 0), v0 = uv(w, 1);
            const float du[2] = {uv(near_[0], 0) - u0, uv(near_[1], 0) - u0}, dv[2] = {uv(near_[0], 1) - v0, uv(near_[1], 1) - v0};
            float much[4], twice[4], bend[4] = {0, 0, 1, 0};
            const auto& r = row->second;
            r.gain.sample(u0, v0, du, dv, much);
            r.square.sample(u0, v0, du, dv, twice);
            if (r.bump >= 0) {
                const float su[2] = {du[0] * r.tile[0], du[1] * r.tile[0]}, sv[2] = {dv[0] * r.tile[1], dv[1] * r.tile[1]};
                reflections->bumps.at(r.bump).sample(u0 * r.tile[0], v0 * r.tile[1], su, sv, bend);
                float l = 0;
                for (int k = 0; k < 3; ++k) { bend[k] = bend[k] * 2 - 1; l += bend[k] * bend[k]; }
                for (int k = 0; k < 3; ++k) bend[k] /= std::sqrt(std::max(l, 1e-6f));
            }
            float facing;
            const auto c = reflections->seen(r, scene, v, w, view.eye, bend, &facing);
            if (r.exponent > 0) {
                const float edge = std::pow(1 - std::clamp(facing, 0.f, 1.f), r.exponent);
                float at[4][4];
                for (int j = 0; j < 4; ++j) r.side[j].sample(u0, v0, du, dv, at[j]);
                for (int k = 0; k < 3; ++k) rgb[k] = std::max(0.f, rgb[k] + (at[2][k] + (at[3][k] - at[2][k]) * edge + (at[0][k] + (at[1][k] - at[0][k]) * edge) * (c[k] - r.mean[k])) * light[k]);
                if (r.alpha[0] >= 0 && r.alpha[1] >= 0) base[3] = r.alpha[0] + (r.alpha[1] - r.alpha[0]) * edge, seen_alpha = base[3];
            } else {
            for (int k = 0; k < 3; ++k) rgb[k] = std::max(0.f, rgb[k] + (much[k] * (c[k] - r.mean[k]) + twice[k] * (c[k] * c[k] - r.mean[k] * r.mean[k])) * light[k] * reflections->strength);
            }
        }
        if (m.has_added_light()) {
            *blend = '+';
            for (int k = 0; k < 3; ++k) rgb[k] = base[k] * m.loi_color[k];
        } else if (m.flags & kMaterialAdditive) *blend = 'd';
        else if (m.flags & kMaterialModulate) {
            *blend = '*';
            // shaders/tex_decal_f: the picture holds the root of the factor.
            if (multiplies_frame(m, d)) {
                *blend = d.flags & kSceneDecalBrightens ? 'b' : 'm';
                for (int k = 0; k < 3; ++k) rgb[k] = encoded[k] + (d.flags & kSceneDecalBrightens ? base[3] : 0.f);
            }
        }
        else if (m.flags & kMaterialTranslucent) {
            *blend = 'a';
            *alpha = seen_alpha >= 0 ? seen_alpha : (m.flags & kMaterialConstantOpacity) ? m.opacity() : base[3];
        }
        return true;
    };

    for (int pass = 0; pass < 2; ++pass) for (size_t di = 0; di < geometry.draws.size(); ++di) {
        const auto& d = geometry.draws[di];
        if ((d.flags & kSceneInitiallyHidden) || d.material_index < 0 || ((d.flags & kSceneDecal) && !decals)) continue;
        const auto& m = scene.materials[d.material_index];
        static const char* hidden = std::getenv("ME_HIDE_MATERIAL");  // a part of the names, for a pane that is broken on the PC
        if (hidden && m.name.find(hidden) != std::string::npos) continue;
        const bool blended = m.flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate);
        if (blended != (pass == 1)) continue;
        for (uint32_t t = 0; t + 2 < d.index_count; t += 3) {
            uint32_t v[3];
            int behind = 0;
            for (int k = 0; k < 3; ++k) {
                v[k] = d.first_vertex + geometry.indices[d.first_index + t + k];
                behind += seen[size_t(v[k]) * 3 + 2] < 1;
            }
            if (behind == 3) continue;
            // Box of the part in front of the eye: the corners there, and where the edges leave it.
            float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
            const auto extend = [&](float cx, float cy_, float cz) {
                const float s[2] = {(cx / cz + 1) * width / 2, (1 - cy_ / cz) * height / 2};
                for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], s[k]); hi[k] = std::max(hi[k], s[k]); }
            };
            for (int k = 0; k < 3; ++k) {
                const float *c = &seen[size_t(v[k]) * 3], *n = &seen[size_t(v[(k + 1) % 3]) * 3];
                if (c[2] >= 1) extend(c[0], c[1], c[2]);
                if ((c[2] < 1) != (n[2] < 1)) {
                    const float q = (1 - c[2]) / (n[2] - c[2]);
                    extend(c[0] + q * (n[0] - c[0]), c[1] + q * (n[1] - c[1]), 1);
                }
            }
            if (hi[0] < 0 || lo[0] > width || hi[1] < 0 || lo[1] > height) continue;
            // Pixel centres only: most far triangles hold none.
            const int x0 = std::max(0, int(std::ceil(std::max(lo[0], 0.f) - .5f - 1e-3f)));
            const int x1 = std::min(width - 1, int(std::floor(std::min(hi[0], float(width)) - .5f + 1e-3f)));
            const int y0 = std::max(0, int(std::ceil(std::max(lo[1], 0.f) - .5f - 1e-3f)));
            const int y1 = std::min(height - 1, int(std::floor(std::min(hi[1], float(height)) - .5f + 1e-3f)));
            if (x0 > x1 || y0 > y1) continue;
            const auto p = plane(v);
            for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                float r[2], w[3], depth, facing;
                ray(x + .5f, y + .5f, r);
                if (!p.at(r[0], r[1], w, &depth, &facing)) continue;
                // The converter normalises winding: a front face is negative.
                if (facing > 0 && (!(m.flags & kMaterialTwoSided) || ((d.flags & kSceneDarkBehind) && !view.beam_backs))) continue;
                if (w[0] < 0 || w[1] < 0 || w[2] < 0 || depth < 10) continue;
                const size_t i = size_t(y) * width + x;
                const float tested = d.flags & kSceneDecal ? decal_distance(depth, decal_pull) : depth;
                if (tested > out.depth[i]) continue;
                float rgb[3], light[3], alpha;
                char blend;
                if (blended) {
                    float steps[2] = {};
                    if (!shade(d, m, v, p, x, y, w, depth, rgb, light, &alpha, &blend, facing > 0, steps)) continue;
                    if (texture_seen && steps[0] > 0) texture_seen({i, int(di), steps[0], steps[1], true});
                    layers[i].push_back({tested, {rgb[0], rgb[1], rgb[2]}, alpha, blend, d.material_index});
                    ++out.pixels[int(di)][1];
                } else {
                    if ((m.flags & kMaterialMasked) && !shade(d, m, v, p, x, y, w, depth, rgb, light, &alpha, &blend)) continue;
                    out.depth[i] = depth;
                    hits[i] = {int(di), {v[0], v[1], v[2]}};
                }
            }
        }
    }
    // ME_PANES: how far each way to mix a pane is from the PC's, which mixes the light. By material: pixels and the squares
    // of what is left in the 8-bit frame, for the opacity as it is, its root form, and the best one for the colour of the pane
    // over any background. The pane before it is mixed in the PC way for all three.
    static const bool panes = std::getenv("ME_PANES");
    std::map<int, std::array<double, 5>> table;
    const auto measure = [&](const Layer& s, float frame) {
        using me::beam::encode;
        using me::beam::decode;
        const float light = s.rgb[1] * view.exposure, c = encode(light), exact = encode(light * s.alpha + decode(frame) * (1 - s.alpha));
        double up = 0, down = 0;
        for (int j = 0; j < 32; ++j) {
            const float d = (j + .5f) / 32;
            up += (encode(light * s.alpha + decode(d) * (1 - s.alpha)) - d) * (c - d), down += (c - d) * (c - d);
        }
        auto& t = table[s.material];
        const double ways[3] = {s.alpha, 1 - std::sqrt(1 - std::clamp(s.alpha, 0.f, 1.f)), up / down};
        ++t[0], t[4] += c;
        for (int j = 0; j < 3; ++j) { const double off = (c * ways[j] + frame * (1 - ways[j]) - exact) * 255; t[1 + j] += off * off; }
    };
    static const bool linear_glass = std::getenv("ME_LINEAR_GLASS"), root_glass = std::getenv("ME_ROOT_GLASS");
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const size_t i = size_t(y) * width + x;
        float* rgb = &out.rgb[i * 3];
        if (const auto& h = hits[i]; h.draw >= 0) {
            const auto& d = geometry.draws[h.draw];
            const auto p = plane(h.corner);
            float r[2], w[3], depth, facing, alpha;
            char blend;
            ray(x + .5f, y + .5f, r);
            p.at(r[0], r[1], w, &depth, &facing);
            float steps[2] = {};
            shade(d, scene.materials[d.material_index], h.corner, p, x, y, w, depth, rgb, &out.light[i * 3], &alpha, &blend, false, steps);
            if (texture_seen && steps[0] > 0) texture_seen({i, h.draw, steps[0], steps[1], false});
            out.vertex[i] = int32_t(h.corner[0]);
            ++out.pixels[h.draw][0];
        }
        auto& l = layers[i];
        std::sort(l.begin(), l.end(), [](const Layer& a, const Layer& b) { return a.depth > b.depth; });
        // The GPU blends the encoded, exposed colour of the 8-bit frame.
        if (!l.empty()) for (int k = 0; k < 3; ++k) {
            using me::beam::encode;
            float frame = encode(rgb[k] * view.exposure);
            for (const auto& s : l) switch (s.blend) {
            case '+': frame = me::beam::add(frame, s.rgb[k] * view.exposure); break;
            case 'd': frame = std::min(1.f, frame + encode(.12f * s.rgb[k])); break;
            case '*': frame = std::min(1.f, frame * s.rgb[k]); break;
            case 'm': case 'b':
                frame = decals_exact ? std::min(1.f, encode(me::beam::decode(frame) * s.rgb[k] * s.rgb[k])) :
                    s.blend == 'm' ? darken_frame(frame, s.rgb[k]) : brighten_frame(frame, s.rgb[k]);
                break;
            default:
                if (panes && k == 1) measure(s, frame);
                if (linear_glass) frame = encode(s.rgb[k] * view.exposure * s.alpha + me::beam::decode(frame) * (1 - s.alpha));  // the PC way
                else if (root_glass) {  // what a changed opacity in the picture can do: right for a black layer and for one as bright as what is behind
                    const float c = encode(s.rgb[k] * view.exposure), a = 1 - std::pow(1 - s.alpha, 1 / 2.2f);
                    frame = c * a + frame * (1 - a);
                }
                else frame = encode(s.rgb[k] * view.exposure) * s.alpha + frame * (1 - s.alpha);
            }
            rgb[k] = me::beam::decode(frame) / view.exposure;
        }
        out.covered[i] = !l.empty();
        for (const auto& s : l) out.added[i] |= s.blend == '+' || s.blend == 'd';
    }
    for (const auto& [material, t] : table)
        std::printf("pane\t%s\t%.0f\t%.2f\t%.2f\t%.2f\t%.2f\t%s\n", view.name.c_str(), t[0], t[4] / t[0], std::sqrt(t[1] / t[0]), std::sqrt(t[2] / t[0]),
                    std::sqrt(t[3] / t[0]), scene.materials[size_t(material)].name.c_str());
    return out;
}

// The console state of one zone: scene, levels of detail and what is loaded in the index buffer.
class Zone {
public:
    vita::SceneData scene;
    vita::SceneLods lods;
    Geometry full;  // every triangle, no level of detail
    std::vector<int32_t> owner;  // vertex -> source draw

    // Options of Flight in src/vita/me_main.cpp.
    static vita::SceneLodOptions console_options() {
        vita::SceneLodOptions o;
        o.enabled = o.index16 = o.index_cdram = true;
        o.bias = 1.45f;
        o.cull_pixels = 14;
        o.cull_min_distance = 2500;
        o.camera_pos_epsilon = 12;
        o.camera_ang_epsilon = .01f;
        return o;
    }
    bool open(vita::SceneData input, vita::SceneLods sidecar, std::string* why) {
        if (!vita::batch_irradiance_scene(std::move(input), &scene, why, true)) return false;
        lods = std::move(sidecar);
        vita::BeamSides sides(scene.draws, scene.materials, scene.vertices.data());
        for (const auto& c : lods.clusters) for (int k = 0; k < 3; ++k) sides.add(c.draw, c.count[k], [&](uint32_t p) {
            return lods.relative.empty() ? lods.indices[c.first[k] + p] - scene.draws[c.draw].first_vertex : lods.relative[c.first[k] + p];
        });
        sides.mark(scene.draws);
        full.draws = scene.draws;
        full.indices.assign(scene.indices.begin(), scene.indices.end());
        owner.assign(scene.vertices.size(), -1);
        centers_.assign(scene.draws.size() * 3, 0);
        for (size_t d = 0; d < scene.draws.size(); ++d) for (uint32_t i = 0; i < scene.draws[d].vertex_count; ++i) {
            const size_t v = size_t(scene.draws[d].first_vertex) + i;
            owner[v] = int32_t(d);
            const float p[3] = {scene.vertices[v].x, scene.vertices[v].y, scene.vertices[v].z};
            for (int k = 0; k < 3; ++k) centers_[d * 3 + k] += p[k] / scene.draws[d].vertex_count;
        }
        clusters_.assign(scene.draws.size(), {});
        for (uint32_t i = 0; i < lods.clusters.size(); ++i) clusters_[lods.clusters[i].draw].push_back(i);
        buffer_.assign(scene.indices.size(), 0);
        if (stream_.reset(lods, scene.draws, &centers_, console_options(), buffer_.data(), buffer_.size() * 2)) return true;
        *why = "the level of detail stream refused the scene";
        return false;
    }
    // One frame of the console at this camera; `frames` lets the uploads catch up.
    Geometry move(const View& view, int frames = 1) {
        vita::Camera cam;
        cam.x = view.eye[0]; cam.y = view.eye[1]; cam.z = view.eye[2];
        cam.yaw = view.yaw; cam.pitch = view.pitch;
        cam.fov_y = vita::camera_vertical_fov(view.fov, 960.f / 544.f);
        cam.zfar = 1000000.f;
        for (int i = 0; i < frames; ++i) {
            stream_.select(cam, 960, 960.f / 544.f, console_options().bias);
            stream_.upload();
        }
        applied = stream_.applied();
        return {stream_.draws(), buffer_};
    }
    std::vector<int8_t> applied;  // level of each cluster in the last frame

    // Level of the cluster that holds a point of a draw, -1 when none is drawn there.
    int level_at(const std::vector<int8_t>& levels, int draw, const float p[3]) const {
        int best = -1;
        float size = INFINITY;
        for (auto i : clusters_[draw]) {
            const auto& b = lods.clusters[i].bounds;
            float volume = 1;
            bool inside = levels[i] >= 0;
            for (int k = 0; k < 3; ++k) {
                inside = inside && p[k] >= b.lo[k] - 2 && p[k] <= b.hi[k] + 2;
                volume *= b.hi[k] - b.lo[k] + 1;
            }
            if (inside && volume < size) { size = volume; best = levels[i]; }
        }
        return best;
    }

private:
    std::vector<float> centers_;
    std::vector<std::vector<uint32_t>> clusters_;
    std::vector<uint16_t> buffer_;
    vita::SceneLodStream stream_;
};

}  // namespace amr::me::path_view
