// Usage: me_path_view --scenes <chapter dir> --cameras <tsv> [--captures <dir>]
//                     [--report <tsv>] [--pictures <dir>] [--threads 6]
//                     [--data <game data> --plain <dir> --chapter SP01b [--haze 1] [--bloom 1]]
//
// Follows a camera path through cooked scenes with the geometry the console
// draws (tools/image_check/README.md, "A camera that moves"). Every step is
// compared with full detail, and with the PC game when a capture of the same
// name exists. Exits with 1 when a level of detail changes the colour of a
// surface.
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

#include "core/me_campaign.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/world.h"
#include "me_path_view.h"
#include "vita/added_light.h"
#include "vita/post_lut.h"

namespace fs = std::filesystem;
using namespace amr;
using namespace amr::me::path_view;

namespace {
constexpr int kWidth = 640, kHeight = 360;
constexpr float kColour = .06f;  // difference of hue between two pictures, display range
constexpr int kMinPixels = 40;

[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }

std::vector<View> read_views(const fs::path& path) {
    std::ifstream in(path);
    if (!in) fail("cannot open " + path.string());
    std::vector<View> out;
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        View v;
        if (!(row >> v.zone >> v.name >> v.eye[0] >> v.eye[1] >> v.eye[2] >> v.yaw >> v.pitch >> v.fov >> v.exposure >> v.gamma))
            fail(path.string() + ": bad row: " + line);
        out.push_back(v);
    }
    if (out.empty()) fail("no camera");
    return out;
}

// 32-bit top-down BMP of the recorder.
std::vector<float> capture(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(in), {}};
    uint32_t start = 0;
    int32_t size[2]{};
    if (b.size() > 54) { std::memcpy(&start, &b[10], 4); std::memcpy(size, &b[18], 8); }
    if (size[0] != kWidth || size[1] != -kHeight || b.size() < start + size_t(kWidth) * kHeight * 4)
        fail(path.string() + ": not a 640x360 capture of the recorder");
    std::vector<float> out(size_t(kWidth) * kHeight * 3);
    for (size_t i = 0; i < out.size() / 3; ++i) for (int k = 0; k < 3; ++k)
        out[i * 3 + k] = uint8_t(b[start + i * 4 + 2 - k]) / 255.f;
    return out;
}

// Hue: the part of a colour that a change of brightness or exposure leaves nearly alone.
float hue_gap(const float a[3], const float b[3]) {
    const float ma = (a[0] + a[1] + a[2]) / 3, mb = (b[0] + b[1] + b[2]) / 3;
    float gap = 0;
    for (int k = 0; k < 3; ++k) gap = std::max(gap, std::abs((a[k] - ma) - (b[k] - mb)));
    return gap;
}

void write_ppm(const fs::path& path, const std::function<float(size_t, int)>& value) {
    std::vector<uint8_t> b(size_t(kWidth) * kHeight * 3);
    for (size_t i = 0; i < b.size(); ++i) b[i] = uint8_t(std::clamp(value(i / 3, int(i % 3)), 0.f, 1.f) * 255 + .5f);
    std::ofstream out(path, std::ios::binary);
    out << "P6 " << kWidth << ' ' << kHeight << " 255\n";
    out.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
}

// Grade of the PC game at each camera, read from the volumes of the zone.
std::vector<MePostSettings> grades(const std::string& data, const std::string& plain, const std::string& chapter,
                                   const std::vector<View>& views, size_t first, size_t last) {
    const auto* spec = campaign::chapter_for_id(chapter);
    if (!spec) fail("unknown chapter " + chapter);
    const auto& levels = spec->zones.at(std::stoul(views[first].zone.substr(1)));
    MeRuntime rt;
    sp01::boot(rt, data, plain + "/" + views[first].zone + "/plain", levels, "INT");
    MePost post;
    std::string why;
    if (!read_me_post(rt.linker, spec->persistent, post, why)) fail(why);
    World world(rt.linker, *rt.vm);
    if (!world.adopt_levels(levels, &why)) fail(why);
    world.capture_volume_model_bounds(world.actors());
    MePostVolumeEvaluator at;
    at.reset(post);
    std::vector<MePostSettings> out;
    for (size_t i = first; i < last; ++i) {
        for (int n = 0; n < 2; ++n) at.update_camera(views[i].eye[0], views[i].eye[1], views[i].eye[2], 1000);
        out.push_back(at.settings());
    }
    return out;
}

// The last two passes of the console (tex_lit_f_post_opaque, grade_post_lut_me_f): exposure in the
// material, an 8-bit target with the Xbox curve, then the table of the grade. `exact` has no 8-bit step.
struct Finish {
    vita::PostLut lut;
    const MePostSettings& settings;
    float exposure, gamma;
    static float encode(float x) {
        return std::clamp(std::min({x * 1023 / 255, x * 511.5f / 255 + 32 / 255.f, x * 255.75f / 255 + 64 / 255.f,
                                    x * 127.875f / 255 + 128 / 255.f}), 0.f, 1.f);
    }
    Finish(const MePostSettings& s, const Picture& p, float g) : settings(s), gamma(g) {
        double sum = 0;
        size_t n = 0;
        for (size_t i = 0; i < p.vertex.size(); ++i) if (p.vertex[i] >= 0) {
            sum += p.rgb[i * 3] * .3f + p.rgb[i * 3 + 1] * .59f + p.rgb[i * 3 + 2] * .11f;
            ++n;
        }
        const float light = n ? float(sum / n) : .25f;
        const float root = s.bound(std::sqrt(.25f / std::clamp(light, 1.e-7f, 5000.f)));
        exposure = root * root * s.manual;
        lut.rebuild_me(s, gamma);
    }
    void shown(const float linear[3], float out[3]) const {
        float stored[3];
        for (int k = 0; k < 3; ++k)
            stored[k] = std::round(encode(std::max(0.f, linear[k]) * exposure / vita::PostLut::range(settings)) * 255) / 255;
        lut.apply(stored, out);
    }
    void exact(const float linear[3], float out[3]) const { graded(settings, linear, exposure, gamma, out); }
    static void graded(const MePostSettings& s, const float linear[3], float exposure, float gamma, float out[3]) {
        float x[3];
        for (int k = 0; k < 3; ++k) x[k] = std::max(0.f, linear[k]) * exposure;
        vita::me_grade(s, x, out, gamma);
    }
};

// The haze toward the sun, on the light of the scene before the exposure.
void add_haze(const MeHaze& haze, const View& v, Picture& p) {
    if (!haze.shown()) return;
    const float tx = std::tan(v.fov * 3.14159265f / 360), ty = tx * kHeight / kWidth;
    const float cy = std::cos(v.yaw), sy = std::sin(v.yaw), cp = std::cos(v.pitch), sp = std::sin(v.pitch);
    float sun[3];
    haze.toward_sun(v.eye, sun);
    for (size_t i = 0; i < p.depth.size(); ++i) {
        const float x = ((i % kWidth + .5f) / kWidth * 2 - 1) * tx, y = (1 - (i / kWidth + .5f) / kHeight * 2) * ty;
        const float ray[3] = {cy * cp - x * sy - y * cy * sp, sy * cp + x * cy - y * sy * sp, sp + y * cp};
        const float length = std::sqrt(1 + x * x + y * y);
        const float facing = (ray[0] * sun[0] + ray[1] * sun[1] + ray[2] * sun[2]) / length;
        float more[3];
        haze.light(facing, p.vertex[i] < 0 ? 65535.f : p.depth[i] * length, more);
        for (int k = 0; k < 3; ++k) p.rgb[i * 3 + k] += more[k];
    }
}

// One way of the blur of the glare, over a picture of 8 bits.
std::vector<float> glare_blur(const std::vector<float>& from, const float step[2]) {
    using namespace vita;
    std::vector<float> to(from.size());
    for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) for (int k = 0; k < 3; ++k) {
        const auto read = [&](float side) {
            const float fx = std::clamp(x + side * step[0] * kLightWidth, 0.f, kLightWidth - 1.001f);
            const float fy = std::clamp(y + side * step[1] * kLightHeight, 0.f, kLightHeight - 1.001f);
            const int x0 = int(fx), y0 = int(fy);
            const auto at = [&](int a, int b) { return from[(size_t(b) * kLightWidth + a) * 3 + k]; };
            const float up = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * (fx - x0);
            const float low = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * (fx - x0);
            return up + (low - up) * (fy - y0);
        };
        float sum = 0;
        for (int i = 0; i < 2; ++i) sum += (read(GlareTerms::place[i]) + read(-GlareTerms::place[i])) * GlareTerms::weight[i];
        to[(size_t(y) * kLightWidth + x) * 3 + k] = sum;
    }
    return to;
}

// The light of the air as the console makes it: 8-bit scene, small picture of light, colour table with two sides.
// `made`: draws a view. The layers of the frame are blended as the frame stores them, so it needs that exposure.
template <class Draw>
std::vector<float> console_picture(const MePostSettings& s, const View& v, const Draw& made, bool hazy, bool glows) {
    using namespace vita;
    static const LightTable maker;
    PostLut lut;
    // The renderer takes the exposure from its own camera; here it is the exposure of the capture.
    MePost fixed;
    static_cast<MePostSettings&>(fixed) = s;
    fixed.low = fixed.high = std::sqrt(v.exposure);
    fixed.manual = 1;
    if (glows) lut.room = kGlareRoom;
    lut.build_me(fixed, v.gamma);
    std::vector<uint32_t> table(size_t(LightTable::columns) * LightTable::rows);
    maker.build(lut, table.data());
    Camera camera{v.eye[0], v.eye[1], v.eye[2], v.yaw, v.pitch};
    camera.fov_y = 2 * std::atan(std::tan(v.fov * 3.14159265f / 360) * kHeight / kWidth);
    camera.zfar = 1000000;
    if (std::abs(lut.camera.exposure() - v.exposure) > .001f) fail("exposure of the table");
    const float gain = v.exposure / lut.peak;
    auto stored = v;
    stored.exposure = gain;
    const Picture scene = made(stored);
    const SunHazeTerms haze(s.haze, camera, float(kWidth) / kHeight, gain);
    std::vector<float> light(size_t(kLightWidth) * kLightHeight * 3), glare(light.size()), out(scene.rgb.size());
    const GlareTerms terms(gain, camera.znear, camera.zfar, kWidth, kHeight);
    const auto stored_at = [&](size_t i, int k) {
        return std::round(xbox_linear_to_gamma_fast(std::max(0.f, scene.rgb[i * 3 + k]) * gain) * 255) / 255;
    };
    const auto bytes = [](std::vector<float> x) {
        for (float& f : x) f = std::round(std::clamp(f, 0.f, 1.f) * 255) / 255;
        return x;
    };
    if (hazy && haze.seen) for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) {
        const float a = (x + .5f) / kLightWidth, b = (y + .5f) / kLightHeight;
        const size_t i = size_t(b * kHeight) * kWidth + size_t(a * kWidth);
        float* to = &light[(size_t(y) * kLightWidth + x) * 3];
        haze.pixel(a, b, std::min(scene.depth[i], camera.zfar), to);
    }
    light = bytes(light);
    if (glows) {
        for (int y = 0; y < kLightHeight; ++y) for (int x = 0; x < kLightWidth; ++x) {
            const int cx = (2 * x + 1) * kWidth / (2 * kLightWidth), cy = (2 * y + 1) * kHeight / (2 * kLightHeight);
            const float z = scene.depth[size_t(cy) * kWidth + cx] < kGlareReach ? 1.f : 0.f;
            float* to = &glare[(size_t(y) * kLightWidth + x) * 3];
            const float* haze_light = &light[(size_t(y) * kLightWidth + x) * 3];
            // Four reads, each the middle of four pixels.
            for (int dy : {-2, 0}) for (int dx : {-2, 0}) {
                float c[3]{};
                for (int k = 0; k < 3; ++k) for (int n = 0; n < 4; ++n) {
                    const int px = std::clamp(cx + dx + (n & 1), 0, kWidth - 1), py = std::clamp(cy + dy + (n >> 1), 0, kHeight - 1);
                    c[k] += stored_at(size_t(py) * kWidth + px, k) / 4;
                }
                for (int k = 0; k < 3; ++k) c[k] = c[k] * c[k] + haze_light[k] * haze_light[k];
                if (std::max({c[0], c[1], c[2]}) >= terms.edge[2]) for (int k = 0; k < 3; ++k) to[k] += c[k] * z / 4;
            }
        }
        const float down[2] = {terms.down[0], terms.down[1]};
        glare = glare_blur(bytes(glare_blur(bytes(glare), terms.across)), down);
    }
    for (size_t i = 0; i < light.size(); ++i) light[i] = std::sqrt(light[i] * light[i] + glare[i] * kGlareScale);
    light = bytes(light);
    for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth; ++x) {
        const float fx = std::clamp((x + .5f) / kWidth * kLightWidth - .5f, 0.f, kLightWidth - 1.001f);
        const float fy = std::clamp((y + .5f) / kHeight * kLightHeight - .5f, 0.f, kLightHeight - 1.001f);
        const int x0 = int(fx), y0 = int(fy);
        const size_t i = size_t(y) * kWidth + x;
        for (int k = 0; k < 3; ++k) {
            const auto at = [&](int a, int b) { return light[(size_t(b) * kLightWidth + a) * 3 + k]; };
            const float up = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * (fx - x0);
            const float low = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * (fx - x0);
            out[i * 3 + k] = LightTable::read(table.data(), stored_at(i, k), up + (low - up) * (fy - y0), k);
        }
    }
    return out;
}

struct Sum {
    int pixels = 0, bad = 0;
    double a[3]{}, b[3]{}, gap = 0, light_a[3]{}, light_b[3]{};
    float at[3]{}, worst = 0;
    std::map<int, int> levels;
};

int run(int argc, char** argv) {
    std::map<std::string, std::string> arg;
    for (int i = 1; i + 1 < argc; i += 2) arg[argv[i]] = argv[i + 1];
    if (argc % 2 == 0 || !arg.count("--scenes") || !arg.count("--cameras"))
        fail("usage: me_path_view --scenes <chapter dir> --cameras <tsv> [--captures <dir>] [--report <tsv>] "
             "[--pictures <dir>] [--threads 6] [--data <game data> --plain <dir> --chapter SP01b] [--gamma 2]");
    const auto views = read_views(arg["--cameras"]);
    const int threads = arg.count("--threads") ? std::stoi(arg["--threads"]) : 6;
    const float screen_gamma = arg.count("--gamma") ? std::stof(arg["--gamma"]) : kMeDisplayGamma;
    const bool hazy = arg.count("--haze") && arg["--haze"] != "0", glows = arg.count("--bloom") && arg["--bloom"] != "0";
    const fs::path root = arg["--scenes"], pictures = arg["--pictures"], captures = arg["--captures"];
    if (!pictures.empty()) fs::create_directories(pictures);
    std::ofstream report;
    if (arg.count("--report")) report.open(arg["--report"]);
    report << "camera\tagainst\tdraw\tmaterial\tlight_map\tlevels\tpixels\tbad\tworst\tours\treference\tlight\treference_light\tat\n";

    int red = 0, against_pc = 0;
    for (size_t first = 0; first < views.size();) {
        size_t last = first;
        while (last < views.size() && views[last].zone == views[first].zone) ++last;
        const auto dir = root / views[first].zone / "scene";
        fs::path file;
        for (const auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".vsc") file = e.path();
        std::string why;
        Zone zone;
        {
            vita::SceneData scene;
            vita::SceneLods lods;
            if (!load_scene_file(file.string(), &scene, &why) ||
                !load_scene_lods(file.string() + ".vsl", file.string(), scene, &lods, &why, false) ||
                !zone.open(std::move(scene), std::move(lods), &why)) fail(file.string() + ": " + why);
        }
        const auto& scene = zone.scene;
        std::vector<Chain> chains(scene.textures.size());
        {
            std::atomic<size_t> next{0};
            std::mutex mutex;
            std::string bad;
            std::vector<std::thread> pool;
            for (int t = 0; t < threads; ++t) pool.emplace_back([&] {
                for (size_t i; (i = next++) < chains.size();) {
                    TextureData tex;
                    std::string reason;
                    const auto own = dir / scene.textures[i], shared = root / "textures" / scene.textures[i];
                    if (!read_vita_texture((fs::exists(own) ? own : shared).string(), &tex, &reason) ||
                        !read_chain(tex, &chains[i], &reason)) {
                        std::lock_guard<std::mutex> lock(mutex);
                        bad = scene.textures[i] + ": " + reason;
                    }
                }
            });
            for (auto& t : pool) t.join();
            if (!bad.empty()) fail(bad);
        }
        std::vector<MePostSettings> grade;
        if (arg.count("--data")) grade = grades(arg["--data"], arg.count("--plain") ? arg["--plain"] : root.string(),
                                                arg.count("--chapter") ? arg["--chapter"] : "SP01b", views, first, last);
        const Textures texture = [&](int i) -> const Chain& { return chains[i]; };

        // The stream depends on every camera before it, the pictures do not.
        struct Job { size_t view; Geometry geometry; std::vector<int8_t> levels; };
        std::mutex order;
        size_t next = first;
        std::map<size_t, std::string> lines;
        const auto work = [&] {
            for (;;) {
                Job job;
                {
                    std::lock_guard<std::mutex> lock(order);
                    if (next == last) return;
                    job.view = next++;
                    job.geometry = zone.move(views[job.view], job.view == first ? 60 : 2);
                    job.levels = zone.applied;
                }
                const auto& v = views[job.view];
                const auto made = [&](const Geometry& geometry, const View& view) {
                    auto p = draw(scene, geometry, texture, view, kWidth, kHeight);
                    if (hazy && !grade.empty()) add_haze(grade[job.view - first].haze, view, p);
                    return p;
                };
                const auto ours = made(job.geometry, v), full = made(zone.full, v);
                const bool has_pc = !captures.empty() && fs::exists(captures / (v.name + ".bmp"));
                const auto pc = has_pc ? capture(captures / (v.name + ".bmp")) : std::vector<float>{};
                std::ostringstream text;
                // What the screen shows: the exposure of the capture, then the grade when the data is given.
                const auto screen = [&](const Picture& p) {
                    std::vector<float> out(p.rgb.size());
                    for (size_t i = 0; i < out.size() / 3; ++i) {
                        if (grade.empty()) for (int k = 0; k < 3; ++k) out[i * 3 + k] = p.at(v, i, k);
                        else Finish::graded(grade[job.view - first], &p.rgb[i * 3], v.exposure, v.gamma, &out[i * 3]);
                    }
                    return out;
                };
                const auto seen = screen(ours), whole = screen(full);
                if (std::any_of(ours.added.begin(), ours.added.end(), [](uint8_t a) { return a != 0; })) {
                    // Additive light: how far from the PC where it falls, and how far the measured rooms are
                    // from the depth that the PC reads.
                    auto deep = v;
                    deep.true_depth = true;
                    const auto exact = screen(made(job.geometry, deep));
                    if (!pictures.empty())
                        write_ppm(pictures / (v.name + ".depth.ppm"), [&](size_t i, int k) { return exact[i * 3 + k]; });
                    double off[2]{}, light = 0;
                    float most = 0;
                    int n = 0, far = 0;
                    for (size_t i = 0; i < ours.added.size(); ++i) {
                        if (!ours.added[i]) continue;
                        ++n;
                        float gap = 0;
                        for (int k = 0; k < 3; ++k) {
                            gap = std::max(gap, std::abs(seen[i * 3 + k] - exact[i * 3 + k]));
                            if (has_pc) {
                                off[0] += std::abs(seen[i * 3 + k] - pc[i * 3 + k]) / 3;
                                light += (seen[i * 3 + k] - pc[i * 3 + k]) / 3;
                            }
                        }
                        off[1] += gap;
                        far += gap > .03f;
                        most = std::max(most, gap);
                    }
                    char b[200];
                    std::snprintf(b, sizeof b, "%s\tadded\t-1\tadditive light\toff the PC %.4f, brighter by %.4f\t-\t%d\t%d\t%.3f\troom against depth %.4f\n",
                                  v.name.c_str(), off[0] / n, light / n, n, far, most, off[1] / n);
                    text << b;
                }
                for (int against = 0; against < (has_pc ? 2 : 1); ++against) {
                    std::map<int, Sum> draws;
                    for (int y = 1; y + 1 < kHeight; ++y) for (int x = 1; x + 1 < kWidth; ++x) {
                        const size_t i = size_t(y) * kWidth + x;
                        if (ours.vertex[i] < 0) continue;
                        const int d = zone.owner[ours.vertex[i]];
                        const auto same = [&](size_t j) { return ours.vertex[j] >= 0 && zone.owner[ours.vertex[j]] == d &&
                                                                 full.vertex[j] >= 0 && zone.owner[full.vertex[j]] == d; };
                        // A silhouette moves with the level of detail: that is not a fault of colour.
                        if (!same(i) || !same(i - 1) || !same(i + 1) || !same(i - kWidth) || !same(i + kWidth)) continue;
                        float a[3], b[3];
                        for (int k = 0; k < 3; ++k) {
                            a[k] = seen[i * 3 + k];
                            b[k] = against ? pc[i * 3 + k] : whole[i * 3 + k];
                        }
                        const float gap = hue_gap(a, b);
                        auto& s = draws[d];
                        ++s.pixels;
                        if (gap <= kColour) continue;
                        ++s.bad;
                        s.gap += gap;
                        for (int k = 0; k < 3; ++k) {
                            s.a[k] += a[k]; s.b[k] += b[k];
                            s.light_a[k] += ours.light[i * 3 + k]; s.light_b[k] += full.light[i * 3 + k];
                        }
                        float r[2] = {(x + .5f) / kWidth * 2 - 1, 1 - (y + .5f) / kHeight * 2};
                        const float tx = std::tan(v.fov * 3.14159265f / 360), ty = tx * kHeight / kWidth;
                        const float cy = std::cos(v.yaw), sy = std::sin(v.yaw), cp = std::cos(v.pitch), sp = std::sin(v.pitch);
                        const float z = ours.depth[i];
                        const float p[3] = {v.eye[0] + z * (cy * cp - r[0] * tx * sy - r[1] * ty * cy * sp),
                                            v.eye[1] + z * (sy * cp + r[0] * tx * cy - r[1] * ty * sy * sp),
                                            v.eye[2] + z * (sp + r[1] * ty * cp)};
                        ++s.levels[zone.level_at(job.levels, d, p)];
                        if (gap > s.worst) { s.worst = gap; std::copy_n(p, 3, s.at); }
                    }
                    for (const auto& [d, s] : draws) {
                        if (s.bad < kMinPixels) continue;
                        const auto& source = scene.draws[d];
                        (against ? against_pc : red)++;
                        const auto& m = scene.materials[source.material_index];
                        std::string levels;
                        for (auto [l, n] : s.levels) levels += (levels.empty() ? "" : " ") + std::to_string(l) + ":" + std::to_string(n);
                        char b[512];
                        std::snprintf(b, sizeof b, "%s\t%d\t%d\t%.3f\t%.2f %.2f %.2f\t%.2f %.2f %.2f\t%.3f %.3f %.3f\t%.3f %.3f %.3f\t%.0f %.0f %.0f",
                                      levels.c_str(), s.pixels, s.bad, s.worst, s.a[0] / s.bad, s.a[1] / s.bad, s.a[2] / s.bad,
                                      s.b[0] / s.bad, s.b[1] / s.bad, s.b[2] / s.bad, s.light_a[0] / s.bad, s.light_a[1] / s.bad,
                                      s.light_a[2] / s.bad, s.light_b[0] / s.bad, s.light_b[1] / s.bad, s.light_b[2] / s.bad,
                                      s.at[0], s.at[1], s.at[2]);
                        text << v.name << '\t' << (against ? "pc" : "full") << '\t' << d << '\t' << m.name << '\t'
                             << ((m.flags & vita::kMaterialVertexLight) ? "vertices" : source.lightmap_index < 0 ? "none"
                                 : scene.lightmaps[source.lightmap_index].name) << '\t' << b << '\n';
                    }
                }
                if (!pictures.empty() && (hazy || glows) && !grade.empty()) {
                    const auto shown = console_picture(grade[job.view - first], v,
                        [&](const View& view) { return draw(scene, job.geometry, texture, view, kWidth, kHeight); }, hazy, glows);
                    write_ppm(pictures / (v.name + ".console.ppm"), [&](size_t i, int k) { return shown[i * 3 + k]; });
                }
                if (!pictures.empty()) {
                    write_ppm(pictures / (v.name + ".ours.ppm"), [&](size_t i, int k) { return seen[i * 3 + k]; });
                    write_ppm(pictures / (v.name + ".full.ppm"), [&](size_t i, int k) { return whole[i * 3 + k]; });
                    write_ppm(pictures / (v.name + ".light.ppm"), [&](size_t i, int k) {
                        return std::sqrt(std::max(0.f, ours.light[i * 3 + k] * v.exposure)); });
                }
                if (!grade.empty()) {
                    const Finish finish(grade[job.view - first], ours, screen_gamma);
                    std::vector<float> shown(ours.rgb.size()), exact(ours.rgb.size());
                    double worst = 0;
                    size_t steps = 0;
                    for (size_t i = 0; i < ours.vertex.size(); ++i) {
                        finish.shown(&ours.rgb[i * 3], &shown[i * 3]);
                        finish.exact(&ours.rgb[i * 3], &exact[i * 3]);
                        const float gap = hue_gap(&shown[i * 3], &exact[i * 3]);
                        steps += gap > .01f;
                        worst = std::max(worst, double(gap));
                    }
                    char b[160];
                    std::snprintf(b, sizeof b, "%s\tstore\t-1\t8-bit target\texposure %.3f\t-\t%zu\t%zu\t%.3f\n", v.name.c_str(),
                                  finish.exposure, ours.vertex.size(), steps, worst);
                    text << b;
                    if (!pictures.empty()) {
                        write_ppm(pictures / (v.name + ".shown.ppm"), [&](size_t i, int k) { return shown[i * 3 + k]; });
                        write_ppm(pictures / (v.name + ".exact.ppm"), [&](size_t i, int k) { return exact[i * 3 + k]; });
                    }
                }
                std::lock_guard<std::mutex> lock(order);
                lines[job.view] = text.str();
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; ++t) pool.emplace_back(work);
        for (auto& t : pool) t.join();
        for (const auto& [i, text] : lines) report << text;
        first = last;
    }
    std::cout << views.size() << " cameras, " << red << " surfaces changed by a level of detail, " << against_pc
              << " surfaces with another hue than the PC\n";
    return red ? 1 : 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "me_path_view: " << e.what() << '\n';
        return 2;
    }
}
