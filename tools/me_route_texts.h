#pragma once
// ME_ROUTE_TEXTS=<file>: every text of the training that a person sees, with the tick where it opens and the one where it
// closes, from our HUD or from the scenes of the PC. Two runs, without and with ME_ROUTE_MENUS, go beside each other.
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <stdexcept>

#include "automation/scene_eyes.h"
#include "core/me_world.h"

class RouteTexts {
    std::unique_ptr<FILE, decltype(&std::fclose)> out{nullptr, std::fclose};
    std::map<std::string, std::string> open;  // kind, text

public:
    RouteTexts() {
        const char* path = std::getenv("ME_ROUTE_TEXTS");
        if (!path) return;
        out.reset(std::fopen(path, "w"));
        if (!out) throw std::runtime_error("cannot open ME_ROUTE_TEXTS");
    }
    void look(amr::MeWorld& game, int tick, const std::string& lesson) {
        if (!out) return;
        const auto& hud = game.world.vm().me_state->hud->state();
        std::map<std::string, std::string> now;
        if (!hud.prompt.empty()) now["TutorialMessage"] = hud.prompt;
        if (hud.menu != amr::MeHudMenu::None) now["our menu"] = std::to_string(int(hud.menu));
        if (auto* menus = game.menus()) {
            for (auto* scene : amr::scene_eyes::scenes(*menus))
                now[amr::names().str(amr::apt::property(scene, "SceneTag").as<amr::Name>(amr::PropKind::Name))] =
                    menus->paused() ? "the game stands still" : "the game runs";
            if (const auto text = amr::scene_eyes::lesson(*menus, hud.language); !text.empty()) now["TutorialMessage"] = text;
        }
        const auto row = [&](const char* what, const auto& one) {
            std::string text = one.second;
            for (auto& c : text) if (c == '\n' || c == '\t' || c == '\r') c = ' ';
            std::fprintf(out.get(), "%d\t%s\t%s\t%s\t%s\n", tick, lesson.c_str(), what, one.first.c_str(), text.c_str());
        };
        for (const auto& one : open)
            if (const auto at = now.find(one.first); at == now.end() || at->second != one.second) row("close", one);
        for (const auto& one : now)
            if (const auto at = open.find(one.first); at == open.end() || at->second != one.second) row("open", one);
        open = std::move(now);
        std::fflush(out.get());
    }
};
