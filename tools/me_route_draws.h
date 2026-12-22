#pragma once
#include "automation/report.h"
#include "core/me_trace.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "vita/me_sp01_vita.h"
#include <fstream>

namespace amr::vita {
// Drive the same pose capture, row selection and skinning as scene_app.
// Evaluate bHidden on the actor independently of the cast filters. A missing
// rig or a full slot array must still fail the audit for a visible actor.
class RouteDraws {
    std::ofstream out;
    std::vector<AliceDrawVertex> arms, legs;
    std::vector<std::vector<AliceDrawVertex>> buffers;
    std::vector<AliceDrawVertex*> outputs;
    route::DrawAudit audit;
public:
    explicit RouteDraws(const std::string& table) {
        if (!std::getenv("ME_ROUTE_DRAWS")) return;
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.open(table+".draws.tsv");
        out << "frame\tzone\tpawn\tx\ty\tz\tslot\tmesh\tserial\tlevel_visible\thidden\tskeletal_mesh\tresult\n";
    }
    bool enabled() const { return out.is_open(); }
    void prepare(Sp01VitaCharacters& cast) {
        if (!enabled()) return;
        arms.resize(cast.upper.vertices.size());
        legs.resize(cast.parts.at(0).vertices.size());
        for (auto size : cast.draw_capacities()) buffers.emplace_back(size);
        for (auto& row : buffers) outputs.push_back(row.data());
    }
    void sample(Sp01VitaSession& game, int frame) {
        if (!enabled()) return;
        auto& w = game.story().scene.world;
        auto& cast = game.characters();
        if (!cast.skin_multi(arms.data(),legs.data(),outputs.data(),outputs.size()))
            throw std::runtime_error("draw audit failed to skin cast");
        PlayerCameraPOV pov;
        std::string why;
        if (!game.player_view(pov,why)) throw std::runtime_error(why);
        Camera eye;
        eye.znear = game.near_clip();
        constexpr float aspect = 960.f / 544.f;
        camera_set_view(eye,pov.location,pov.rotation,pov.fov,aspect);
        const auto frustum = frustum_from_camera(eye,aspect);
        auto* player = w.get_object(w.local_player()->controller(),"Pawn");
        auto* pawn = w.linker().find_class("Engine.Pawn");
        if (!pawn || !collision_world()) throw std::runtime_error("draw audit needs pawn class and collision");
        for (auto* a : w.actors()) {
            if (a == player || !a || !a->is_a(pawn) || !w.is_live(a) ||
                apt::property(a,"Health").as<int>(PropKind::Int) <= 0) continue;
            const auto p = w.get_vec(a,"Location");
            const Vec3 d{p.x-pov.location.x,p.y-pov.location.y,p.z-pov.location.z};
            if (d.x*d.x + d.y*d.y + d.z*d.z > kSp01NpcDrawSq || !sphere_in_frustum(frustum,p,0.f)) continue;
            SweepHit hit;
            if (me_trace::world_ray(player,pov.location,p,0xa2286,hit) && hit.actor != a) continue;
            int slot = -1, mesh = -1;
            uint64_t serial = 0;
            for (size_t i = 0; i < cast.live_npc_count(); ++i) {
                if (cast.live_npc(i).actor != a) continue;
                slot = int(i);
                mesh = cast.draw_mesh(i);
                serial = cast.npc_skin_serial(i);
                break;
            }
            const bool drawn = mesh >= 0 && size_t(mesh) < cast.npcs.size() && serial &&
                               !cast.npcs[mesh].vertices.empty();
            const Object* asset = nullptr;
            for (const char* key : {"Mesh3p","Mesh","SkeletalMeshComponent","HelicopterSkeletalMesh"}) {
                auto* component = apt::property(a,key).object();
                if (component && component->outer == a &&
                    (asset = apt::property(component,"SkeletalMesh").object())) break;
            }
            const bool hidden = w.get_bool(a,"bHidden");
            const char* result = audit.observe(hidden,drawn);
            out << frame << '\t' << game.active_zone_index() << '\t' << names().str(a->name)
                << '\t' << p.x << '\t' << p.y << '\t' << p.z << '\t' << slot << '\t' << mesh
                << '\t' << serial << '\t' << w.actor_render_visible(a) << '\t' << hidden
                << '\t' << (asset ? asset->path() : "-") << '\t' << result << '\n';
        }
    }
    int missing_count() const { return enabled() ? audit.missing : -1; }
    void finish() {
        if (!enabled()) return;
        out.flush();
        std::fprintf(stderr,"draw audit pawn-frames=%d missing=%d hidden=%d\n",
                     audit.checked,audit.missing,audit.hidden);
    }
};
} // namespace amr::vita
