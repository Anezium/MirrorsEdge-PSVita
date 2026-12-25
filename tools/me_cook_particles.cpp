// The pictures of the particles, from the player's own packages to the folder that the console reads.
//   me_cook_particles <folder of the expanded packages> <folder of the PC game> <out folder> [--size N] [--tile N] [PACKAGE]...
// out/looks.tsv has a line for each material we can draw (core/particle_look.h), out/textures/ its pictures. A material that we leave
// out is a line of out/left.tsv with the reason. PACKAGE: a level whose materials are not in a package of the effects.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>

#include "core/particle_program.h"
#include "core/particle_source.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/texture.h"
#include "me_particle_material.h"

using namespace amr;
namespace fs = std::filesystem;
namespace look = amr::me::particle;

// The colour that an emitter gives all its particles for all their life. Nothing when it changes.
static std::optional<look::Rgb> one_colour(const Object* level) {
    look::Rgb out{1,1,1};
    const auto modules = apt::property(level,"Modules");
    for (int i = 0; i < modules.array().num; ++i) {
        const Object* module = modules.element(i).object();
        if (!module || !module->props || !apt::property(module,"bEnabled").flag()) continue;
        const std::string type = apt::type_name(module);
        if (type.rfind("ParticleModuleColor",0) != 0) continue;
        const bool birth = type == "ParticleModuleColor";
        if (!birth && type != "ParticleModuleColorOverLife") return {};
        const auto value = particles::raw_distribution(module,birth ? "StartColor" : "ColorOverLife");
        if (!value.valid() || value.draws() || value.source == particles::Distribution::Source::Parameter) return {};
        particles::Random random;
        const particles::Parameters none{};
        const auto first = value.value(0,random,none);
        for (const float t : {.25f,.5f,.75f,1.f}) {
            const auto other = value.value(t,random,none);
            if (std::abs(other.x-first.x)+std::abs(other.y-first.y)+std::abs(other.z-first.z) > 1e-3f) return {};
        }
        out = {first.x,first.y,first.z};
    }
    return out;
}

int main(int argc, char** argv) {
    int size = 256, tile = 64, most = 64;
    std::vector<std::string> folders, more;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--size" && i+1 < argc) size = std::atoi(argv[++i]);
        else if (a == "--tile" && i+1 < argc) tile = std::atoi(argv[++i]);
        else (folders.size() < 3 ? folders : more).push_back(a);
    }
    if (folders.size() < 3 || size < 16 || size > 1024 || (size & (size-1))) {
        std::fprintf(stderr,"usage: %s <expanded packages> <PC game> <out folder> [--size N] [--tile N] [PACKAGE]...\n",argv[0]);
        return 2;
    }
    const std::string cooked = folders[1]+"/TdGame/CookedPC";
    Linker linker;
    std::string error;
    for (const std::string name : {"Core","Engine","GameFramework","Ts","Tp","TdGame"}) {
        auto package = Package::load_file(folders[0]+"/"+name+".upk",&error);
        if (!package) return std::fprintf(stderr,"%s: %s\n",name.c_str(),error.c_str()),1;
        linker.add_package(std::move(package));
    }
    TextureCacheSet caches(cooked,TexturePlatform::GogPC);
    std::vector<fs::path> effects;
    for (const auto& e : fs::directory_iterator(cooked+"/Effects")) if (e.path().extension() == ".upk") effects.push_back(e.path());
    std::sort(effects.begin(),effects.end());
    for (const auto& e : effects) {
        auto package = Package::load_file(e.string(),Package::Mode::kWhole,&error);
        if (!package) return std::fprintf(stderr,"%s: %s\n",e.string().c_str(),error.c_str()),1;
        linker.add_package(std::move(package));
        caches.add_pc_owner(e.stem().string(),e.string());
    }
    for (const auto& name : more) {
        auto package = Package::load_file(folders[0]+"/"+name+".upk",&error);
        if (!package) return std::fprintf(stderr,"%s: %s\n",name.c_str(),error.c_str()),1;
        linker.add_package(std::move(package));
    }
    linker.link();
    InstanceStats instances;
    if (!instantiate_all(linker,&instances)) return std::fprintf(stderr,"the objects cannot be read\n"),1;

    // The materials that particles wear, sprites and meshes, with an effect that uses each.
    struct Use { Object* material; std::string by; bool pieces = false, sprites = false; std::set<std::string> meshes, all;  // pieces: a picture of several
                 std::optional<look::Rgb> colour; bool colours = false; };  // the one colour of its emitters, or they have others
    std::map<std::string,Use> wanted;
    std::map<std::string,look::Worn> shapes;
    for (const Object* system : linker.objects()) {
        if (!system || !system->props || !system->cls || apt::type_name(system) != "ParticleSystem") continue;
        const auto emitters = apt::property(system,"Emitters");
        for (int e = 0; e < emitters.array().num; ++e) {
            const Object* emitter = emitters.element(e).object();
            if (!emitter || !emitter->props || apt::property(emitter,"bCookedOut").flag()) continue;
            const auto levels = apt::property(emitter,"LODLevels");
            for (int n = 0; n < levels.array().num; ++n) {
                const Object* level = levels.element(n).object();
                if (!level || !level->props || !apt::property(level,"bEnabled").flag()) continue;
                const Object* type = apt::property(level,"TypeDataModule").object();
                const Object* required = apt::property(level,"RequiredModule").object();
                const auto colours = [level](Use& use) {
                    const auto c = one_colour(level);
                    if (!c || (use.colour && *use.colour != *c)) use.colours = true;
                    use.colour = c;
                };
                const std::string kind = type ? apt::type_name(type) : "";
                if (kind == "ParticleModuleTypeDataMesh" || kind == "ParticleModuleTypeDataMeshPhysX") {
                    Object* mesh = apt::property(type,"Mesh").object();
                    if (!mesh) continue;
                    auto& shape = shapes[mesh->path()];
                    if (!shape.tried) shape = look::shape_of(linker,mesh,most);
                    Object* material = apt::mesh_material(level,type,0,shape.own);
                    if (!material) continue;
                    auto& use = wanted.try_emplace(material->path(),Use{material,system->path()}).first->second;
                    use.all.insert(system->path());
                    use.meshes.insert(mesh->path());
                    colours(use);
                    continue;
                }
                if (!kind.empty() && kind != "ParticleModuleTypeDataPhysX") continue;
                Object* material = required ? apt::property(required,"Material").object() : nullptr;
                if (!material || apt::property(required,"EmitterRenderMode").as<uint8_t>(PropKind::Byte)) continue;
                auto& use = wanted.try_emplace(material->path(),Use{material,system->path()}).first->second;
                use.all.insert(system->path());
                use.sprites = true;
                colours(use);
                const int pieces = apt::property(required,"SubImages_Horizontal").as<int>(PropKind::Int,1)*
                                   apt::property(required,"SubImages_Vertical").as<int>(PropKind::Int,1);
                use.pieces |= pieces > 1 && apt::property(required,"InterpolationMethod").as<uint8_t>(PropKind::Byte) != 0;
            }
        }
    }

    fs::create_directories(folders[2]+"/textures");
    std::ofstream out(folders[2]+"/looks.tsv"), left(folders[2]+"/left.tsv");
    out << "looks 3\n";
    size_t bytes = 0, drawn = 0;
    std::map<std::string,int> reasons;
    std::set<std::string> worn;  // the meshes of the materials that we draw
    const char* one = std::getenv("ME_PARTICLE_GRAPH");  // a part of a path: only these materials, with their graphs
    for (const auto& row : wanted) {
        const std::string& path = row.first;
        if (one && path.find(one) == std::string::npos) continue;
        const Use& use = row.second;
        const auto refuse = [&](const std::string& why) {
            left << path << '\t' << why << '\t' << use.by << '\n';
            ++reasons[why.substr(0,why.find(':'))];
        };
        try {
            me::graph::Settings settings;
            settings.scene = true;
            me::graph::Compiler compiler(use.material,settings);
            compiler.live = true;
            look::Graph g;
            Object* base = compiler.inputs.base;
            if (!base || !base->props) { refuse("no material"); continue; }
            g.blend = MaterialBlend(apt::property(base,"BlendMode").as<uint8_t>(PropKind::Byte));
            const bool bends = compiler.inputs.pin(base,"Distortion");  // what is behind. The rest of such a material is drawn
            const bool lit = apt::property(base,"LightingModel").as<uint8_t>(PropKind::Byte) != 2;
            compiler.p.clip = compiler.number(base,"OpacityMaskClipValue",.5f);
            if (compiler.inputs.pin(base,"EmissiveColor")) g.emission = compiler.pin(base,"EmissiveColor");
            if (lit && compiler.inputs.pin(base,"DiffuseColor")) g.diffuse = compiler.pin(base,"DiffuseColor");
            const char* pin = g.blend == MaterialBlend::Masked ? "OpacityMask" : "Opacity";
            if (g.blend != MaterialBlend::Opaque && g.blend != MaterialBlend::Modulate && compiler.inputs.pin(base,pin)) g.opacity = compiler.pin(base,pin,1);
            g.program = std::move(compiler.p);
            if (one) {
                for (const auto& by : use.all) std::printf("used by %s\n",by.c_str());
                std::printf("sprites %d pieces %d meshes %zu\n",use.sprites,use.pieces,use.meshes.size());
                for (const auto& m : use.meshes) {
                    std::printf("mesh %s %s\n",m.c_str(),shapes[m].why.c_str());
                    for (size_t i = 0; i < std::min<size_t>(12,shapes[m].shape.corners.size()); ++i) {
                        const auto& c = shapes[m].shape.corners[i];
                        std::printf("  %g %g %g at %g %g\n",double(c.x),double(c.y),double(c.z),double(c.u),double(c.v));
                    }
                }
                std::printf("%s: emission r%d opacity r%d\n",path.c_str(),g.emission,g.opacity);
                for (size_t i = 0; i < g.program.code.size(); ++i) {
                    const auto& n = g.program.code[i];
                    std::printf("  r%zu op %d (%d %d %d) %g %g %g %g\n",i,int(n.op),n.a,n.b,n.c,double(n.value[0]),double(n.value[1]),double(n.value[2]),double(n.value[3]));
                }
            }
            if (const auto why = look::left_out(g.program); !why.empty()) { refuse(why); continue; }
            int w = 16, h = 16;
            bool srgb = true;
            for (Object* t : g.program.textures) {
                TextureData data;
                if (!load_texture(t,caches,size,&data,&error)) throw std::runtime_error(t->path()+" "+error);
                g.images.emplace_back(data);
                w = std::max(w,g.images.back().w), h = std::max(h,g.images.back().h);
                srgb = data.srgb;
            }
            (void)srgb;
            // Textures that move: 16 moments, a sixteenth of the way of the fastest one apart. A picture of several pictures
            // stands still: its particles fly, turn and take another piece each.
            const float speed = look::speed_of(g.program);
            // The pictures of a flip-book are the moments themselves, and one takes the place of the other at once.
            const auto book = look::book_of(g.program);
            const bool pick = look::picks(g.program);
            const bool moves = speed > 0 && !use.pieces && !pick;
            int side = moves ? 4 : 1;
            float step = moves ? 1/(16*speed) : 0;
            if (pick) {
                if (book.columns || use.pieces) { refuse("chooses among other pictures"); continue; }
                side = 2, w = h = side*std::min({2*tile,w,h});
            } else if (book.columns) {
                side = int(std::lround(std::sqrt(float(book.columns*book.rows)))), step = book.step;
                if (moves || use.pieces || side*side != book.columns*book.rows) { refuse("a flip-book of another size"); continue; }
                w = h = side*std::min(tile,std::max(w/book.columns,h/book.rows));
            } else if (moves) w = h = side*std::min({tile,w,h});
            if (use.colour && !use.colours && !pick && look::covers_by_colour(g,*use.colour)) g.colour = use.colour;
            if (one && g.colour) std::printf("always of the colour %g %g %g\n",double((*g.colour)[0]),double((*g.colour)[1]),double((*g.colour)[2]));
            auto fitted = look::fit(g,w,h,side,step,pick);
            if (!fitted.compared) { refuse(bends ? "distortion" : "nothing to see"); continue; }
            fitted.look.jumps = book.columns > 0, fitted.look.soft = look::soft_of(g.program);
            // A light of 12 codes of 255 too much or too little, in the mean, is another effect.
            if (one && fitted.mean > 12) std::printf("mean %g\n",double(fitted.mean));
            if (fitted.mean > 12) { refuse("no fit"); continue; }
            if (!look::fit_rim(g,&fitted.look)) { refuse("changes with the side"); continue; }
            if (!look::fit_close(g,&fitted.look)) {
                const auto beam = look::fit_line(g);
                if (one) std::printf("beam %g off %g\n",double(beam.line),double(beam.off));
                const bool planes = !use.meshes.empty() && std::all_of(use.meshes.begin(),use.meshes.end(),
                    [&](const std::string& m) { return look::is_beam(shapes[m].shape); });
                if (!beam.fits || use.sprites || !planes) { refuse("changes with the distance"); continue; }
                fitted.look.close = 0, fitted.look.line = beam.line;
            }
            if (use.meshes.empty()) fitted.look.rim = 0;  // a sprite looks at us
            fitted.look.two_sided = apt::property(base,"TwoSided").flag();
            if (one) {
                size_t there = 0;
                for (const float a : fitted.picture.alpha) there += a*fitted.look.strength > .02f;
                std::printf("fit mean %g p95 %g strength %g there %zu of %zu, compared %zu: %s\n",double(fitted.mean),double(fitted.high),
                            double(fitted.look.strength),there,fitted.picture.alpha.size(),fitted.compared,particles::look_line(path,fitted.look).c_str());
            }
            size_t can = 0;
            for (const auto& m : use.meshes) if (shapes[m].why.empty()) worn.insert(m), ++can;
            if (!use.meshes.empty() && !can && !use.sprites) { refuse("mesh: "+shapes[*use.meshes.begin()].why); continue; }
            char name[32];
            std::snprintf(name,sizeof name,"p%03u.vtex",unsigned(drawn));
            fitted.look.texture = name;
            auto texture = encode_linear_bc1(path,fitted.picture.rgb,w,h,[](float c) { return std::sqrt(std::clamp(c,0.f,1.f)); });
            me::graph::pack_alpha(texture,fitted.picture.alpha);
            if (!write_vita_texture(texture,folders[2]+"/textures/"+name,&error)) throw std::runtime_error(error);
            size_t own = 0;
            for (const auto& m : texture.mips) own += m.data.size();
            bytes += own;
            ++drawn;
            out << particles::look_line(path,fitted.look) << "\t# mean " << fitted.mean << " p95 " << fitted.high << ' ' << w << 'x' << h << '\n';
        } catch (const std::exception& e) { refuse(std::string("graph: ")+e.what()); }
    }
    if (!worn.empty()) {
        std::ofstream list(folders[2]+"/shapes.tsv");
        list << "shapes 2\n";
        for (const auto& m : worn) list << particles::shape_line(m,shapes[m].shape) << '\n';
    }
    std::printf("shapes %zu\n",worn.size());
    std::printf("particle materials %zu, drawn %zu, pictures %zu bytes\n",wanted.size(),drawn,bytes);
    for (const auto& [why,n] : reasons) std::printf("  left out, %s: %d\n",why.c_str(),n);
    return 0;
}
