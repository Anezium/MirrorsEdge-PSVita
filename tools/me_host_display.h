#pragma once

#include <cstdlib>
#include <stdexcept>

#include "core/player.h"
#include "vita/level_resident.h"
#include "vita/me_level_display.h"
#include "vita/me_sp01_vita.h"

namespace amr::vita {

// Run the display half of a replay against the same streaming state. There
// are no queued GPU submissions on the host, so retirement is synchronous.
class HostDisplay {
    struct Memory final : levels::Allocator {
        size_t used = 0;
        bool take(levels::Block& b) override {
            if (b.memory == levels::Memory::Contiguous) {
                if (used + b.reserved() > 26*levels::MiB) return false;
                used += b.reserved();
            }
            b.base = new uint8_t[b.reserved()];
            return true;
        }
        void give(levels::Block& b) override {
            if (b.memory == levels::Memory::Contiguous) used -= b.reserved();
            delete[] b.base;
        }
    } memory_;
    FlightDisplay request_;
    std::vector<unsigned> textures_;
    std::vector<SceneDraw> draws_;
    std::vector<float> centers_;

public:
    levels::Resident resident{memory_};
    SceneData scene;
    SceneLodOptions options;
    Camera camera{};
    bool enabled = false;
    const auto& draws() const { return draws_; }

    void open(const std::string& chapter, const std::string& stage) {
        const auto* path = std::getenv("ME_LEVEL_PACK");
        if (chapter != "SP01b" || !path) return;
        auto& o = options;
        o.enabled = o.index16 = o.index_cdram = true;
        o.cull_pixels = 14;
        o.cull_min_distance = 2500;
        o.camera_pos_epsilon = 12;
        o.camera_ang_epsilon = .01f;
        o.bias = 1.45f;
        std::string why;
        if (!resident.open(path, 80*levels::MiB, true, o, nullptr, why)) throw std::runtime_error(why);
        const auto& spec = *campaign::chapter_for_id(chapter);
        if (!resident.directory().matches(stage, spec.persistent, spec.zones.size(), why))
            throw std::runtime_error(why);
        enabled = true;
    }

    bool frame(Sp01VitaSession& session) {
        if (!enabled) return false;
        const auto& spec = *campaign::chapter_for_id("SP01b");
        const auto& state = session.story().streaming->state();
        const int zone = session.target_zone_index();
        const size_t before = resident.generation();
        std::string why;
        if (request_.sample(spec, state, zone) || resident.completed()) {
            if (!resident.update(request_.visible, request_.ahead, [] {}, why)) throw std::runtime_error(why);
            if (before != resident.generation()) resident.assemble(scene, textures_);
            if (zone != session.active_zone_index() &&
                !session.commit_zone_swap(zone, SceneBindingPlan(scene.bindings), why))
                throw std::runtime_error(why);
        }
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        camera.znear = session.near_clip();
        camera.zfar = 1e6f;
        camera_set_view(camera, view.location, view.rotation, view.fov, 960.f/544);
        resident.select(camera, 960, 960.f/544, 1.45f);
        resident.upload(draws_, centers_);
        return resident.generation() != before;
    }
};

} // namespace amr::vita
