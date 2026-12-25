// ME_LIGHT_TABLE=file: the light of everybody of the route, every ME_LIGHT_EVERY ticks (10), with the lamps in it.
// ME_LIGHT_STAND="8000 9000": the last drawn policeman, put where she stands, to see the light of any place of the route.
// ME_LIGHT_MODEL=file: take him from there.
// ME_LIGHT_PEOPLE=dir and ME_LIGHT_FRAMES="7000 7100": the drawn people of these ticks for me_path_view --people.
#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "core/character_light.h"
#include "core/me_world.h"
#include "me_people_file.h"
#include "me_route_people.h"

namespace amr::vita {

class RouteLight {
    std::FILE* table_ = nullptr;
    std::string dir_;
    std::set<int> frames_, stand_;
    me::Person model_;
    Vec3 model_at_{};
    int every_ = 10;
    std::vector<AliceDrawVertex> arms_, legs_;
    std::vector<std::vector<AliceDrawVertex>> buffers_;
    std::vector<AliceDrawVertex*> outputs_;

public:
    RouteLight() {
        if (const char* path = std::getenv("ME_LIGHT_TABLE"); path && !(table_ = std::fopen(path, "w")))
            throw std::runtime_error("cannot write the table of light");
        if (const char* n = std::getenv("ME_LIGHT_EVERY")) every_ = std::max(1, std::atoi(n));
        if (const char* dir = std::getenv("ME_LIGHT_PEOPLE")) dir_ = dir;
        if (const char* list = std::getenv("ME_LIGHT_FRAMES")) {
            std::istringstream in(list);
            for (int f; in >> f;) frames_.insert(f);
        }
        if (const char* list = std::getenv("ME_LIGHT_STAND")) {
            std::istringstream in(list);
            for (int f; in >> f;) stand_.insert(f);
        }
        if (const char* path = std::getenv("ME_LIGHT_MODEL")) {  // the first person of another people file
            std::vector<me::Person> all;
            me::PeopleFile(path, false).people(all);
            model_ = all.at(0);
            Vec3 lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
            for (const auto& v : model_.vertices) {
                lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
                hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
            }
            model_at_ = {(lo.x+hi.x)/2, (lo.y+hi.y)/2, lo.z + 90};
        }
        if (!dir_.empty()) std::filesystem::create_directories(dir_);
        if (table_) std::fprintf(table_, "frame\tzone\tperson\tx\ty\tz\tdistance\tview\tlamps\trays\tred\tgreen\tblue\t"
                                         "lamp_red\tlamp_green\tlamp_blue\tdx\tdy\tdz\tparts\n");
    }
    RouteLight(const RouteLight&) = delete;
    ~RouteLight() { if (table_) std::fclose(table_); }
    bool enabled() const { return table_ || !frames_.empty(); }

    void prepare(Sp01VitaCharacters& cast) {
        if (frames_.empty()) return;
        arms_.resize(cast.upper.vertices.size());
        legs_.resize(cast.parts.at(0).vertices.size());
        for (auto size : cast.draw_capacities()) buffers_.emplace_back(size);
        for (auto& row : buffers_) outputs_.push_back(row.data());
    }

    // The light of `actor` with nothing remembered: a report must not change what the game shows.
    static LightSphere now(World& w, Object* actor, Object* mesh, std::vector<CharacterLights::Part>* parts = nullptr) {
        auto& lights = w.vm().me_state->character_lights;
        const auto set = CharacterLights::settings(w, mesh);
        const Vec3 at = w.get_vec(actor, "Location");
        if (lights.lights().empty()) lights.sample(w, actor, at, set, w.time());
        auto light = lights.sum(w, actor, at, set, false, parts);
        light.add(lights.sum(w, actor, at, set, true, parts));
        return light;
    }

    // One camera before him, on the first side that has a free view.
    void camera_before(World& w, Sp01VitaSession& game, Object* actor, int frame, std::vector<me::Person>& people, size_t who) {
        std::ofstream cameras(dir_ + "/cameras.tsv", std::ios::app);
        const Vec3 at = w.get_vec(actor, "Location");
        const float yaw = float(w.get_rot(actor, "Rotation").yaw)*3.14159265f/32768;
        for (const float side : {.6f, -.6f, 1.2f, -1.2f, 0.f, 2.f, -2.f, 3.14f}) {
            const Vec3 eye{at.x + 210*std::cos(yaw+side), at.y + 210*std::sin(yaw+side), at.z + 45};
            SweepHit hit;
            if (me_trace::world_ray(actor, {at.x, at.y, at.z + 40}, eye, 0x2286, hit)) continue;
            const std::string name = "f" + std::to_string(frame) + "_" + people[who].name;
            me::PeopleFile(dir_ + "/" + name + ".people", true).people(people);
            cameras << 'E' << game.active_zone_index() << '\t' << name << '\t' << eye.x << '\t' << eye.y << '\t' << eye.z
                    << '\t' << std::remainder(yaw+side+3.14159265f, 2*3.14159265f) << "\t-0.13\t70\t1\t2\n";
            return;
        }
    }

    void sample(Sp01VitaSession& game, int frame) {
        const bool row = table_ && frame % every_ == 0, picture = frames_.count(frame), stand = stand_.count(frame);
        if (!row && !picture && !stand) return;
        auto& w = game.story().scene.world;
        if (!w.vm().me_state || !w.local_player()) return;
        PlayerCameraPOV pov;
        std::string why;
        if (!game.player_view(pov, why)) return;
        if (row && frame % 1000 == 0) {
            size_t by_name = 0, component = 0;
            for (auto* a : w.actors()) if (apt::is_a(a, "Light")) { ++by_name; component += w.get_object(a, "LightComponent") != nullptr; }
            auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
            for (const char* name : {"Mesh", "Mesh1p", "Mesh3p", "Mesh1pLowerBody"}) {
                auto* m = apt::property(pawn, name).object();
                const auto* p = m ? apt::find_property(m->cls, "LightingChannels") : nullptr;
                uint32_t raw = 0;
                if (p) std::memcpy(&raw, m->props + p->offset, 4);
                std::fprintf(stderr, "light mesh %s %s raw=%x size=%d environment=%s\n", name, m ? m->path().c_str() : "-", raw, p ? int(p->elem_size) : -1,
                             m && w.get_object(m, "LightEnvironment") ? w.get_object(m, "LightEnvironment")->path().c_str() : "-");
            }
            std::fprintf(stderr, "light frame=%d actors=%zu lights=%zu component=%zu listed=%zu channels=%x\n", frame, w.actors().size(), by_name,
                         component, w.vm().me_state->character_lights.lights().size(),
                         CharacterLights::settings(w, apt::property(pawn, "Mesh3p").object()).channels);
        }
        if (row) {
            Camera eye;
            eye.znear = 0.f;
            eye.zfar = 1000000.f;
            camera_set_view(eye, pov.location, pov.rotation, pov.fov, 960.f / 544.f);
            const auto frustum = frustum_from_camera(eye, 960.f / 544.f);
            auto* player = w.get_object(w.local_player()->controller(), "Pawn");
            auto* pawns = w.linker().find_class("TdGame.TdPawn");
            for (auto* a : w.actors()) {
                if (!a || !pawns || !a->is_a(pawns) || !w.is_live(a)) continue;
                auto* body = apt::property(a, "Mesh3p").object();
                if (!body || (a != player && !w.actor_render_visible(a))) continue;
                std::vector<CharacterLights::Part> parts;
                const auto before = w.vm().me_state->character_lights.counts;
                const auto light = now(w, a, body, &parts);
                const auto& after = w.vm().me_state->character_lights.counts;
                const auto shade = character_shade(light);
                const Vec3 p = w.get_vec(a, "Location");
                const Vec3 d{p.x-pov.location.x, p.y-pov.location.y, p.z-pov.location.z};
                SweepHit hit;
                const bool seen = a != player && sphere_in_frustum(frustum, p, 0.f) && collision_world() &&
                                  (!me_trace::world_ray(player, pov.location, p, 0xa2286, hit) || hit.actor == a);
                std::fprintf(table_, "%d\t%d\t%s\t%.1f\t%.1f\t%.1f\t%.0f\t%d\t%d\t%d\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.3f\t%.3f\t%.3f\t",
                             frame, game.active_zone_index(), names().str(a->name).c_str(), double(p.x), double(p.y), double(p.z),
                             double(std::sqrt(d.x*d.x + d.y*d.y + d.z*d.z)), int(seen), int(after.near-before.near),
                             int(after.rays-before.rays), double(shade.ambient[0]), double(shade.ambient[1]), double(shade.ambient[2]),
                             double(shade.lamp[0]), double(shade.lamp[1]), double(shade.lamp[2]),
                             double(shade.direction.x), double(shade.direction.y), double(shade.direction.z));
                for (const auto& part : parts)
                    std::fprintf(table_, "%s=%.3f,%.3f,%.3f ", part.light->actor->path().c_str(), double(part.color[0]),
                                 double(part.color[1]), double(part.color[2]));
                std::fprintf(table_, "\n");
            }
        }
        if (stand && !model_.vertices.empty()) {
            auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
            const Vec3 at = w.get_vec(pawn, "Location");
            std::vector<me::Person> people{model_};
            for (auto& v : people[0].vertices) v.x += at.x-model_at_.x, v.y += at.y-model_at_.y, v.z += at.z-model_at_.z;
            people[0].name = "stand";
            people[0].light = now(w, pawn, apt::property(pawn, "Mesh3p").object());
            camera_before(w, game, pawn, frame, people, 0);
        }
        if (!picture) return;
        auto& cast = game.characters();
        if (!cast.skin_multi(arms_.data(), legs_.data(), outputs_.data(), outputs_.size()))
            throw std::runtime_error("cannot skin the cast");
        std::vector<me::Person> people;
        std::vector<Object*> actors;
        for (size_t i = 0; i < cast.live_npc_count(); ++i) {
            const int mesh = cast.draw_mesh(i);
            const auto& npc = cast.live_npc(i);
            if (mesh < 0 || !npc.actor || !npc.component || !cast.npc_skin_serial(i)) continue;
            const auto& m = cast.npcs.at(size_t(mesh));
            me::Person p;
            p.name = names().str(npc.actor->name);
            p.light = now(w, npc.actor, npc.component);
            p.vertices.assign(buffers_[i].begin(), buffers_[i].begin() + std::ptrdiff_t(m.vertices.size()));
            p.indices = m.indices;
            for (const auto& s : m.sections) {
                const auto* material = s.material >= 0 && size_t(s.material) < m.materials.size() ? &m.materials[size_t(s.material)] : nullptr;
                p.sections.push_back({material && material->texture >= 0 ? m.textures.at(size_t(material->texture)) : "",
                                      material ? material->flags : 0, s.first_index, s.index_count});
            }
            people.push_back(std::move(p));
            actors.push_back(npc.actor);
        }
        for (size_t i = 0; i < people.size(); ++i) {
            camera_before(w, game, actors[i], frame, people, i);
            if (people[i].name.find("TdBotPawn") != std::string::npos) model_ = people[i], model_at_ = w.get_vec(actors[i], "Location");
        }
        std::fprintf(stderr, "light picture frame=%d people=%zu\n", frame, people.size());
    }
};
} // namespace amr::vita
