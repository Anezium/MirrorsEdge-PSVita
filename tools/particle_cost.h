#pragma once
// What the particles of a route cost, without a console: ME_PARTICLES=<folder of tools/me_cook_particles> and
// ME_PARTICLE_COST=<out.tsv>. One line for each tick: tick, zone, commands, effects held, effects out of sight, particles alive,
// particles refused, batches, sprites, screens covered, kilo-instructions of the step and of the sprites, bytes of
// the pictures in view, screens of the smoke that can be drawn at half size, what they cost then, its parts.
// ME_PARTICLE_SHOTS=<cameras of tools/me_path_view> with ME_PARTICLE_SHOTS_OUT=<folder>: the effects are looked at from each of
// these cameras in turn, 150 ticks each, and <folder>/<name>.particles holds the last tick (tools/particle_picture.h).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "core/me_world.h"
#include "core/particle_half.h"
#include "core/particle_life.h"
#include "core/particle_look.h"
#include "vita/me_sp01_vita.h"
#include "particle_picture.h"
#ifdef __APPLE__
#include <libproc.h>
#include <unistd.h>
#endif

namespace amr::me {
class ParticleCost {
public:
    ParticleCost() {
        const char* name = std::getenv("ME_PARTICLE_COST");
        if (name && particles::looks().size()) out_ = std::fopen(name,"w");
        if (const char* shots = std::getenv("ME_PARTICLE_SHOTS")) {
            std::ifstream in(shots);
            for (std::string line; std::getline(in,line);) {
                std::istringstream row(line);
                Shot s;
                if (line[0] != '#' && row >> s.zone >> s.name >> s.eye.x >> s.eye.y >> s.eye.z >> s.yaw >> s.pitch >> s.fov) shots_.push_back(s);
            }
        }
    }
    ~ParticleCost() { if (out_) std::fclose(out_); }
    ParticleCost(const ParticleCost&) = delete;
    ParticleCost& operator=(const ParticleCost&) = delete;

    void tick(vita::Sp01VitaSession& game, int frame) {
        auto* life = particles::looks().size() ? game.story().scene.world.particle_life() : nullptr;
        if (!life) return;
        life->take_visual_commands(commands_);
        if (!out_ && shots_.empty()) return;
        PlayerCameraPOV pov;
        std::string none;
        if (!game.player_view(pov,none)) return;
        constexpr float radians = 3.14159265f/32768;
        const float sn = std::sin(pov.rotation.yaw*radians), cs = std::cos(pov.rotation.yaw*radians);
        const float sp = std::sin(pov.rotation.pitch*radians), cp = std::cos(pov.rotation.pitch*radians);
        particles::VisualView view;
        view.camera.origin = pov.location;
        view.camera.axes[0] = {cp*cs,cp*sn,sp}; view.camera.axes[1] = {-sn,cs,0}; view.camera.axes[2] = {-sp*cs,-sp*sn,cp};
        view.aspect = 960.f/544;
        view.tan_half_vertical = std::tan(pov.fov*3.14159265f/360)/view.aspect;
        view.near = 10;
        view.far = 60000;
        view.seconds = game.story().scene.world.time();
        auto& sim = life->pictures();
        if (const auto* me = game.story().scene.world.vm().me_state) sim.pushed_by(me->force_fields.active());
        if (const size_t n = size_t(frame)/150; n < shots_.size()) {
            const auto& s = shots_[n];
            const float a = std::sin(s.yaw), b = std::cos(s.yaw), c = std::sin(s.pitch), d = std::cos(s.pitch);
            view.camera.origin = s.eye;
            view.camera.axes[0] = {d*b,d*a,c}; view.camera.axes[1] = {-a,b,0}; view.camera.axes[2] = {-c*b,-c*a,d};
            view.tan_half_vertical = std::tan(s.fov*3.14159265f/360)*360/640;
            view.aspect = 640.f/360;
            sim.look_from(view);
            sim.advance(commands_);
            if (frame%150 != 149) return;
            sim.build(view,drawn_);
            write_particles(std::string(std::getenv("ME_PARTICLE_SHOTS_OUT"))+"/"+s.name+".particles",view,drawn_);
            const auto stats = sim.stats();
            std::fprintf(stderr,"shot %s: %zu effects, %zu away, %zu alive, %zu refused, %zu batches, %zu quads\n",s.name.c_str(),stats.effects,
                         stats.away,stats.live,stats.shed,drawn_.batches.size(),drawn_.vertices.size()/4);
            return;
        }
        if (!out_) return;
        const auto a = instructions();
        sim.look_from(view);
        sim.advance(commands_);
        const auto b = instructions();
        sim.build(view,drawn_);
        const auto c = instructions();
        const auto s = sim.stats();
        size_t bytes = 0;
        std::set<std::string> seen;
        for (const auto& batch : drawn_.batches)
            if (seen.insert(batch.material->texture).second) bytes += size_of(batch.material->texture);
        const double screen = double(view.width)*view.height;
        half_.make(drawn_,view);
        std::fprintf(out_,"%d\t%d\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%zu\t%.4f\t%.1f\t%.1f\t%zu\t%.4f\t%.4f\t%zu\n",frame,game.active_zone_index(),commands_.size(),
                     s.effects,s.away,s.live,s.shed,drawn_.batches.size(),drawn_.vertices.size()/4,
                     drawn_.pixels/screen,double(b-a)/1000,double(c-b)/1000,bytes,
                     half_.before/screen,(half_.small+half_.quads)/screen,half_.parts.size());
    }

private:
    struct Shot { std::string zone, name; Vec3 eye; float yaw = 0, pitch = 0, fov = 90; };
    std::vector<Shot> shots_;
    size_t size_of(const std::string& texture) {
        auto& bytes = sizes_[texture];
        std::error_code none;
        if (!bytes) bytes = size_t(std::filesystem::file_size(std::string(std::getenv("ME_PARTICLES"))+"/textures/"+texture,none));
        return bytes;
    }
    static uint64_t instructions() {
#ifdef __APPLE__
        rusage_info_v4 use{};
        proc_pid_rusage(getpid(),RUSAGE_INFO_V4,reinterpret_cast<rusage_info_t*>(&use));
        return use.ri_instructions;
#else
        return 0;
#endif
    }
    std::FILE* out_ = nullptr;
    std::vector<particles::VisualCommand> commands_;
    particles::VisualFrame drawn_;
    particles::HalfPlan half_;
    std::map<std::string,size_t> sizes_;
};
}
