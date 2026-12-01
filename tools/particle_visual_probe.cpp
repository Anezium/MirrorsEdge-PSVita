// Host witness for the cooked W1 sprite path. The preview uses the same
// vertices, batch order, atlas frames and blend states as the Vita pass.
#include "core/package.h"
#include "core/particle_visual.h"
#include "core/texture.h"
#include "vita/skin_workers.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

using namespace amr;
using namespace amr::particles;

namespace {
using RGBA = std::array<float,4>;
struct Image {
    size_t w = 0, h = 0;
    bool rgb_mask = false;
    std::vector<uint8_t> pixels;
};
struct Point { float x, y; };
Point project(Vec3 p, const VisualView& v) {
    return {(.5f+p.y/(2*p.x*v.tan_half_vertical*v.aspect))*float(v.width),
            (.5f-p.z/(2*p.x*v.tan_half_vertical))*float(v.height)};
}
float cross(Point a, Point b, Point c) {
    return (b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
}
RGBA tap(const Image& image, unsigned tile, float u, float v, const VisualBatch& batch) {
    const size_t x = std::min(image.w-1,size_t((float(tile%batch.columns)+u)*image.w/batch.columns));
    const size_t y = std::min(image.h-1,size_t((float(tile/batch.columns)+v)*image.h/batch.rows));
    const auto* px = &image.pixels[(y*image.w+x)*4];
    return {px[0]/255.f,px[1]/255.f,px[2]/255.f,px[3]/255.f};
}

void preview(const VisualFrame& frame, const VisualView& view,
             const std::string& textures, const std::string& output, bool legacy_additive = false) {
    std::map<std::string,Image> images;
    std::vector<RGBA> pixels(size_t(view.width)*view.height,{.31f,.32f,.34f,1});
    for (const auto& batch : frame.batches) {
        const auto& texture = batch.material->texture;
        auto& image = images[texture];
        if (!image.w) {
            TextureData data;
            std::string why;
            if (!read_vita_texture(textures+"/"+texture,&data,&why) || data.mips.empty() ||
                !decode_texture_mip(data.mips.front(),data.format,&image.pixels,&why))
                throw std::runtime_error(texture+": "+why);
            image.rgb_mask = data.format == TextureFormat::DXT1 || data.format == TextureFormat::G8;
            image.w = size_t(data.mips.front().width);
            image.h = size_t(data.mips.front().height);
        }
        for (size_t i = batch.first; i < batch.first+batch.count; ++i) {
            const ParticleVertex* q = &frame.vertices[4*i];
            Point p[4];
            for (size_t k = 0; k < 4; ++k) {
                if (q[k].corner_index() != k || q[k].first >= batch.columns*batch.rows ||
                    q[k].second >= batch.columns*batch.rows)
                    throw std::runtime_error("invalid sprite vertex");
                p[k] = project(q[k].position,view);
                if (!std::isfinite(p[k].x) || !std::isfinite(p[k].y))
                    throw std::runtime_error("nonfinite projected sprite");
            }
            const float area = cross(p[0],p[1],p[2]);
            if (std::fabs(area) < 1e-6f) continue;
            const auto low = [](float a, float b, float c, float d, unsigned edge) {
                return int(std::clamp(std::floor(std::min({a,b,c,d})),0.f,float(edge)));
            };
            const auto high = [](float a, float b, float c, float d, unsigned edge) {
                return int(std::clamp(std::ceil(std::max({a,b,c,d})),0.f,float(edge)));
            };
            for (int y = low(p[0].y,p[1].y,p[2].y,p[3].y,view.height);
                 y < high(p[0].y,p[1].y,p[2].y,p[3].y,view.height); ++y) {
                for (int x = low(p[0].x,p[1].x,p[2].x,p[3].x,view.width);
                     x < high(p[0].x,p[1].x,p[2].x,p[3].x,view.width); ++x) {
                    const Point at{float(x)+.5f,float(y)+.5f};
                    const float u = cross(p[0],at,p[2])/area;
                    const float v = cross(p[0],p[1],at)/area;
                    if (!(u>=0 && u<1 && v>=0 && v<1)) continue;
                    auto src = tap(image,q[0].first,u,v,batch);
                    if (batch.two_tap) {
                        auto b = tap(image,q[0].second,u,v,batch);
                        for (size_t k = 0; k < 4; ++k) src[k] += (b[k]-src[k])*q[0].blend/255.f;
                    }
                    if (image.rgb_mask && batch.material->blend != VisualBlend::Additive)
                        src[3] *= std::max({src[0],src[1],src[2]});
                    const float opacity = batch.material->blend == VisualBlend::Additive && !legacy_additive
                        ? q[0].rgba[3]/255.f : src[3]*q[0].rgba[3]/255.f;
                    const float scale = q[0].rgb_scale()/255.f;
                    for (size_t k = 0; k < 3; ++k) src[k] *= q[0].rgba[k]*scale;
                    auto& dst = pixels[size_t(y)*view.width+size_t(x)];
                    for (size_t k = 0; k < 3; ++k) {
                        switch (batch.material->blend) {
                        case VisualBlend::Translucent: dst[k] = dst[k]*(1-opacity) + std::min(src[k]*opacity,1.f); break;
                        case VisualBlend::Additive: dst[k] += src[k]*opacity; break;
                        case VisualBlend::Modulate: dst[k] *= 1+(src[k]-1)*opacity; break;
                        }
                        dst[k] = std::clamp(dst[k],0.f,1.f);
                    }
                }
            }
        }
    }
    std::ofstream out(output,std::ios::binary);
    out << "P6\n" << view.width << ' ' << view.height << "\n255\n";
    for (const auto& p : pixels)
        for (size_t k = 0; k < 3; ++k) out.put(char(uint8_t(p[k]*255.f+.5f)));
    if (!out) throw std::runtime_error("cannot write "+output);
}

void slash_swatches(const std::string& textures, const std::string& output) {
    // The W1 blade trail is a step 3b stub. Isolate its authored Lv01
    // additive binding on the same quad in both blend models.
    const VisualMaterial slash{"VorpalBlade.SlashCore.Lv01","AliceGame/44219.vtex",
                               VisualBlend::Additive,false};
    VisualView view;
    view.width = 352;
    view.height = 144;
    view.aspect = float(view.width)/view.height;
    VisualFrame frame;
    frame.vertices = {
        {{120,-250,45},{255,255,255,255},0,0,0,0},
        {{120, 250,45},{255,255,255,255},0,0,1,0},
        {{120,-250,-45},{255,255,255,255},0,0,2,0},
        {{120, 250,-45},{255,255,255,255},0,0,3,0},
    };
    frame.batches.push_back({&slash,0,1,1,1,false});
    preview(frame,view,textures,output+"-slash-before.ppm",true);
    preview(frame,view,textures,output+"-slash-after.ppm");
}

uint32_t find_template(const apt::Image& image, const std::string& name) {
    for (uint32_t i = 1; i <= image.count(apt::Templates); ++i) {
        Reader r = image.record(apt::Templates,i);
        r.u32();
        if (image.string(r.u32()) == name) return i;
    }
    throw std::runtime_error("missing template "+name);
}

VisualCommand at(VisualAction action, unsigned id, unsigned generation) {
    VisualCommand command{};
    command.action = action;
    command.component = id;
    command.generation = generation;
    return command;
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 4) {
        std::cerr << "usage: amr_particle_visual_probe PACKAGE_DIR APT_DIR OUTPUT_PREFIX\n";
        return 2;
    }
    const std::string images = argv[2], output = argv[3];
    slash_swatches(images+"/textures",output);
    const char* owners[] = {"Chapter1_W1_VoT_05_NPC", "Chapter1_W1_VoT_05_NPC", "AliceGame"};
    const char* effects[] = {"FX_NPC_DoomGrunt.P_NPC_Grunt_SmokeMain_Inter",
                             "FX_NPC_DoomGrunt.P_miniG_BodySprayDeath",
                             "FX_NPC_DoomGrunt.P_NPC_miniGrunt_Dmg_01"};
    std::map<std::string,std::shared_ptr<const apt::Image>> loaded;
    std::shared_ptr<const apt::Image> images_for_effect[3];
    uint32_t ids[3];
    for (size_t i = 0; i < 3; ++i) {
        auto& image = loaded[owners[i]];
        if (!image) {
            std::string error;
            auto p = Package::load_file(std::string(argv[1])+"/"+owners[i]+".upk",&error);
            if (!p) throw std::runtime_error(error);
            auto cooked = std::make_shared<apt::Image>();
            if (!cooked->open(images+"/"+owners[i]+".apt",*p,&error)) throw std::runtime_error(error);
            image = std::move(cooked);
        }
        images_for_effect[i] = image;
        ids[i] = find_template(*image,effects[i]);
    }

    VisualView view;
    view.width = 720;
    view.height = 384;
    view.aspect = float(view.width)/view.height;
    view.tan_half_vertical = .5f;
    for (unsigned lanes : {1u,2u}) {
        amr::vita::SkinWorkers workers(lanes);
        VisualSimulator sim;
        VisualFrame frame;
        std::vector<VisualCommand> commands;
        size_t peak = 0, captured = 0;
        double total = 0, fight_total = 0;
        size_t fight_ticks = 0;
        constexpr unsigned ticks = 510;
        for (unsigned t = 0; t < ticks; ++t) {
            commands.clear();
            const unsigned generation = t/60+1;
            // Use the three effects at nine placements for the preview.
            // Repeat them for a fight-sized live-record workload.
            const unsigned instances = t < 60 ? 9 : 90;
            for (unsigned i = 0; i < instances; ++i) {
                if (t%60==0) {
                    auto& c = commands.emplace_back(at(VisualAction::Activate,i,generation));
                    c.image = images_for_effect[i%3];
                    c.template_id = ids[i%3];
                }
                auto& c = commands.emplace_back(at(VisualAction::Step,i,generation));
                c.dt = 1.f/30;
                c.pose.origin = {450.f+float((i/3)%3)*40.f,float(int(i%3)-1)*220.f,-35.f};
            }
            const auto start = std::chrono::steady_clock::now();
            sim.advance(commands,[&](const auto& a, const auto& b) { workers.run_auxiliary(a,b); });
            sim.build(view,frame);
            const double ms = std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-start).count();
            const size_t live = sim.stats().live;
            peak = std::max(peak,live);
            if (t >= 60) {
                total += ms;
                if (live >= 350 && live <= 600) { fight_total += ms; ++fight_ticks; }
            }
            if (t == 12 && lanes == 1) {
                captured = frame.vertices.size()/4;
                if (!captured || !frame.pixels) throw std::runtime_error("empty W1 preview");
                preview(frame,view,images+"/textures",output+"-frame12.ppm");
                std::ofstream out(output+"-frame12.tsv");
                out << "texture\tquads\tcolumns\trows\ttwo_tap\n";
                for (const auto& batch : frame.batches)
                    out << batch.material->texture << '\t' << batch.count << '\t' << batch.columns
                        << '\t' << batch.rows << '\t' << batch.two_tap << '\n';
            }
        }
        std::cout << "W1 visual workers=" << lanes << " peak_live=" << peak
                  << " mean_ms=" << total/(ticks-60)
                  << " fight_ticks=" << fight_ticks
                  << " fight_ms=" << (fight_ticks ? fight_total/fight_ticks : 0)
                  << " captured_quads=" << captured << '\n';
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
