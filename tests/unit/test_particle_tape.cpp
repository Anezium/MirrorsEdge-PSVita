// Replays the module calls that the PC recorder wrote (tools/pc_oracle/particles.inl) through our modules.
//   ME_PARTICLE_TAPES     the .particles.tsv files, separated by ':'
//   ME_PARTICLE_PACKAGES  the folder of the expanded packages
// Each call holds the particle before and after, and the random seed before, so the result must be the same
// number and not only a likely one.
#include "core/instance.h"
#include "core/linker.h"
#include "core/particle_visual.h"
#include "test.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

using namespace amr;
using namespace amr::particles;

namespace {
using Words = std::vector<uint32_t>;
struct Row { int index; Words before, after; };
struct Call {
    int number = 0, effect = 0, slot = 0, lod = 0, offset = 0, alive = 0;
    bool birth = false;
    std::string cls, module;
    float dt = 0, clock = 0;
    uint32_t seed = 0;
    VisualPose pose;
    std::vector<Row> rows;
};
struct Tape {
    std::map<int, std::string> effects;
    std::set<std::string> levels;
    std::map<std::string, std::vector<std::string>> modules; // template, emitter, LOD -> Class:Name:enabled
    std::vector<Call> calls;
};
std::string place(const std::string& path, int slot, int lod) {
    return path+'\t'+std::to_string(slot)+'\t'+std::to_string(lod);
}
Tape read(const std::string& file) {
    Tape t;
    std::ifstream in(file);
    std::map<int, VisualPose> poses;
    for (std::string line; std::getline(in,line);) {
        std::vector<std::string> f;
        std::istringstream s(line);
        for (std::string x; std::getline(s,x,'\t');) f.push_back(x);
        if (f.empty()) continue;
        auto num = [&](size_t i) { return std::atoi(f[i].c_str()); };
        auto real = [&](size_t i) { return std::strtof(f[i].c_str(),nullptr); };
        auto hex = [](const std::string& x) { return uint32_t(std::strtoul(x.c_str(),nullptr,16)); };
        if (f[0] == "C" && f.size() > 5) {
            t.effects[num(2)] = f[3];
            if (f[5] != "-") t.levels.insert(f[5].substr(0,f[5].find('.')));
        } else if (f[0] == "R" && f.size() > 8) {
            t.modules[place(f[1],num(2),num(3))].assign(f.begin()+9,f.end());
        } else if (f[0] == "L" && f.size() > 18) {
            auto& p = poses[num(2)];
            float scale[3];
            for (size_t i = 0; i < 3; ++i) {
                const Vec3 a{real(3+i*4),real(4+i*4),real(5+i*4)};
                scale[i] = std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z);
                if (scale[i] > 0) p.axes[i] = {a.x/scale[i],a.y/scale[i],a.z/scale[i]};
            }
            p.scale = {scale[0],scale[1],scale[2]};
            p.origin = {real(15),real(16),real(17)};
        } else if (f[0] == "Q" && f.size() > 20) {
            auto& c = t.calls.emplace_back();
            c.number = num(1); c.effect = num(3); c.slot = num(4); c.lod = num(5);
            c.birth = f[6] == "S"; c.cls = f[7]; c.module = f[8]; c.offset = num(9);
            c.dt = real(10); c.seed = hex(f[11]); c.alive = num(12); c.clock = real(19);
            c.pose = poses[c.effect];
        } else if (f[0] == "P" && !t.calls.empty()) {
            auto& r = t.calls.back().rows.emplace_back();
            r.index = num(2);
            for (size_t i = 3; i < f.size(); ++i) r.before.push_back(hex(f[i]));
            r.after = r.before;
        } else if (f[0] == "N" && !t.calls.empty()) {
            for (auto& r : t.calls.back().rows) {
                if (r.index != num(2)) continue;
                for (size_t i = 3; i < f.size(); ++i) {
                    const size_t colon = f[i].find(':');
                    r.after.at(hex(f[i].substr(0,colon))/4) = hex(f[i].substr(colon+1));
                }
            }
        }
    }
    return t;
}

// The classes our decoder keeps. Any other one is counted in the report, not hidden.
bool ours(const std::string& cls) {
    static const std::set<std::string> known{"Lifetime","Location","LocationEmitter","LocationPrimitiveSphere",
        "LocationPrimitiveCylinder","Velocity","Acceleration","AccelerationOverLifetime","VelocityOverLifetime",
        "AttractorPoint","KillHeight","Color","ColorOverLife","ColorScaleOverLife","Size","SizeMultiplyLife",
        "SizeScale","Rotation","RotationRate","RotationRateMultiplyLife","SubUV","Orbit","MeshRotation",
        "MeshRotationRate"};
    return known.count(cls.substr(14)) != 0;
}

float at(const Words& w, size_t byte) { float f = 0; if (byte/4 < w.size()) std::memcpy(&f,&w[byte/4],4); return f; }
Vec3 vec(const Words& w, size_t byte) { return {at(w,byte),at(w,byte+4),at(w,byte+8)}; }

struct Tally {
    size_t calls = 0, values = 0, wrong = 0, skipped = 0;
    double worst = 0;
    std::vector<std::string> examples;
    void compare(const Call& c, int row, const char* what, float before, float ours, float pc) {
        ++values;
        const double error = std::fabs(double(ours)-pc);
        const double scale = std::max({std::fabs(double(pc)),std::fabs(double(before)),1e-3});
        if (error <= scale*1e-5) { worst = std::max(worst,error/scale); return; }
        ++wrong;
        if (examples.size() >= 4) return;
        char text[360];
        std::snprintf(text,sizeof text,"call %d row %d of %d %s: before %.6g ours %.6g pc %.6g  %s",
                      c.number,row,c.alive,what,before,ours,pc,c.module.c_str());
        examples.push_back(text);
    }
    void compare(const Call& c, int row, const char* what, Vec3 before, Vec3 ours, Vec3 pc) {
        compare(c,row,what,before.x,ours.x,pc.x);
        compare(c,row,what,before.y,ours.y,pc.y);
        compare(c,row,what,before.z,ours.z,pc.z);
    }
};
} // namespace

TEST(particle_tape_modules_match_pc) {
    const char* files = std::getenv("ME_PARTICLE_TAPES");
    const char* folder = std::getenv("ME_PARTICLE_PACKAGES");
    if (!files || !folder) {
        amrtest::skip("set ME_PARTICLE_TAPES and ME_PARTICLE_PACKAGES to compare the modules with the PC");
        return;
    }
    std::map<std::string,Tally> all;
    std::map<std::string,size_t> left;
    std::istringstream list(files);
    for (std::string file; std::getline(list,file,':');) {
        const Tape tape = read(file);
        CHECK(!tape.calls.empty());
        Linker linker;
        std::set<std::string> names{"Core","Engine","GameFramework","Ts","Tp","TdGame","TdSharedContent","TdSpContent"};
        names.insert(tape.levels.begin(),tape.levels.end());
        for (const auto& name : names) {
            std::string why;
            if (auto p = Package::load_file(std::string(folder)+'/'+name+".upk",&why)) linker.add_package(std::move(p));
        }
        linker.link();
        instantiate_all(linker,nullptr);
        std::map<std::string,std::shared_ptr<const Program>> programs;
        for (const auto& c : tape.calls) {
            const std::string cls = c.cls.substr(14)+(c.birth?" birth":" update");
            if (!ours(c.cls)) { ++left[cls+" (class not simulated)"]; continue; }
            const auto& path = tape.effects.at(c.effect);
            auto [found,fresh] = programs.emplace(path,nullptr);
            if (fresh)
                if (const Object* system = linker.find(path,"ParticleSystem"))
                    found->second = std::make_shared<Program>(decode(system,true));
            if (!found->second) { ++left["template not in the packages: "+path]; continue; }
            const auto& program = *found->second;
            const auto row = tape.modules.find(place(path,c.slot,c.lod));
            if (row == tape.modules.end()) { ++left["no module list"]; continue; }
            size_t index = 0, kept = 0;
            bool here = false;
            const std::string name = c.module.substr(c.module.rfind('.')+1);
            for (const auto& m : row->second) {
                const size_t a = m.find(':'), b = m.rfind(':');
                if (a == std::string::npos || m.substr(b+1) == "0" || !ours(m.substr(0,a))) continue;
                if (m.substr(a+1,b-a-1) == name) { index = kept; here = true; }
                ++kept;
            }
            const auto& slot = program.slots.at(size_t(c.slot));
            if (!here || size_t(c.lod) >= slot.lods.size() || slot.lods[size_t(c.lod)].modules.size() != kept) {
                ++left[cls+" (module list differs)"];
                continue;
            }
            const auto& lod = slot.lods[size_t(c.lod)];
            const auto& module = lod.modules[index];
            auto& tally = all[cls];
            const bool draws = module.value.draws() || module.extra.draws() || module.third.draws();
            // A module draws once per particle, from the last to the first. The seed of one row is known only
            // when every row was recorded.
            if (module.kind == Kind::Sibling || module.kind == Kind::Orbit ||
                (!c.birth && draws && size_t(c.alive) != c.rows.size())) { ++tally.skipped; continue; }
            ++tally.calls;
            Random rng{c.seed};
            for (size_t n = c.rows.size(); n-- > 0;) {
                const auto& r = c.rows[n];
                ModuleCall k;
                k.slot = size_t(c.slot); k.lod = size_t(c.lod); k.module = index;
                k.birth = c.birth; k.dt = c.dt; k.clock = c.clock; k.pose = c.pose; k.rng = rng;
                const size_t payload = size_t(c.offset);
                auto& s = k.now;
                s.age = c.birth ? c.dt : 0;
                s.relative = at(r.before,0xc);
                const float inverse = at(r.before,0x1c);
                s.lifetime = inverse > 0 ? 1/inverse : 0;
                s.position = vec(r.before,0x10); k.base_velocity = vec(r.before,0x20);
                s.rotation = at(r.before,0x2c); s.velocity = vec(r.before,0x30);
                k.base_rotation_rate = at(r.before,0x3c); k.base_size = vec(r.before,0x40);
                s.rotation_rate = at(r.before,0x4c); s.size = vec(r.before,0x50);
                s.color = vec(r.before,0x60); s.alpha = at(r.before,0x6c);
                k.base_color = vec(r.before,0x70); k.base_alpha = at(r.before,0x7c);
                if (module.kind == Kind::Acceleration) k.acceleration = vec(r.before,payload);
                // The images of a particle close its data: time of the last change, column and row of the first
                // image, blend, column and row of the second one.
                const size_t images = r.before.size()*4-0x20;
                const float columns = lod.visual->columns;
                if (module.kind == Kind::SubUV && !c.birth) {
                    s.first = uint8_t(at(r.before,images+4)+at(r.before,images+8)*columns);
                    s.blend = at(r.before,images+12);
                    s.second = uint8_t(at(r.before,images+16)+at(r.before,images+20)*columns);
                    k.image_time = at(r.before,images);
                }
                CHECK(replay_module(program,k));
                rng = k.rng;
                const float after = at(r.after,0x1c);
                tally.compare(c,r.index,"relative time",at(r.before,0xc),s.relative,at(r.after,0xc));
                tally.compare(c,r.index,"1/lifetime",inverse,s.lifetime>0?1/s.lifetime:0,after);
                tally.compare(c,r.index,"position",vec(r.before,0x10),s.position,vec(r.after,0x10));
                tally.compare(c,r.index,"base velocity",vec(r.before,0x20),k.base_velocity,vec(r.after,0x20));
                tally.compare(c,r.index,"rotation",at(r.before,0x2c),s.rotation,at(r.after,0x2c));
                tally.compare(c,r.index,"velocity",vec(r.before,0x30),s.velocity,vec(r.after,0x30));
                tally.compare(c,r.index,"base turning speed",at(r.before,0x3c),k.base_rotation_rate,at(r.after,0x3c));
                tally.compare(c,r.index,"base size",vec(r.before,0x40),k.base_size,vec(r.after,0x40));
                tally.compare(c,r.index,"turning speed",at(r.before,0x4c),s.rotation_rate,at(r.after,0x4c));
                tally.compare(c,r.index,"size",vec(r.before,0x50),s.size,vec(r.after,0x50));
                tally.compare(c,r.index,"colour",vec(r.before,0x60),s.color,vec(r.after,0x60));
                tally.compare(c,r.index,"alpha",at(r.before,0x6c),s.alpha,at(r.after,0x6c));
                tally.compare(c,r.index,"base colour",vec(r.before,0x70),k.base_color,vec(r.after,0x70));
                tally.compare(c,r.index,"base alpha",at(r.before,0x7c),k.base_alpha,at(r.after,0x7c));
                if (module.kind == Kind::Acceleration)
                    tally.compare(c,r.index,"acceleration",vec(r.before,payload),k.acceleration,vec(r.after,payload));
                if (module.kind == Kind::SubUV) {
                    const auto cell = [&](size_t o) { return at(r.after,images+o)+at(r.after,images+o+4)*columns; };
                    tally.compare(c,r.index,"first image",0,float(s.first),cell(4));
                    tally.compare(c,r.index,"blend",0,s.blend,at(r.after,images+12));
                    tally.compare(c,r.index,"second image",0,float(s.second),cell(16));
                }
            }
        }
    }
    for (const auto& [cls,t] : all) {
        std::printf("    %-34s %4zu calls, %6zu values, %5zu wrong, worst accepted %.1e%s\n",cls.c_str(),t.calls,t.values,
                    t.wrong,t.worst,t.skipped?(", "+std::to_string(t.skipped)+" calls not replayed").c_str():"");
        for (const auto& e : t.examples) std::printf("        %s\n",e.c_str());
        CHECK_EQ(t.wrong,size_t(0));
    }
    for (const auto& [what,n] : left) std::printf("    left out: %s, %zu calls\n",what.c_str(),n);
}
