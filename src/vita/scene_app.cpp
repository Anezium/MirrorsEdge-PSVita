#include "vita/scene_app.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>

#ifdef ME_VITA
#include "core/me_world.h"
#include "core/perf.h"
#include "vita/frame_pipeline.h"
#include "vita/me_audio_bridge.h"
#include "vita/me_characters.h"
#include "vita/me_hud_gxm.h"
#include "vita/me_sp01_vita.h"
#endif
#include "vita/camera.h"
#include "vita/render.h"
#include "vita/scene_file.h"

namespace amr {
namespace vita {
namespace {

constexpr float kDeadzone = 0.18f;
constexpr float kMoveSpeed = 800.0f;   // UE units (cm) per second
constexpr float kLookSpeed = 2.4f;     // radians per second at full deflection
constexpr float kPi = 3.14159265358979323846f;


unsigned long long now_us() {
    return static_cast<unsigned long long>(sceKernelGetProcessTimeWide());
}

float axis(unsigned char value) {
    float v = (float(value) - 128.0f) / 127.0f;
    if (std::fabs(v) < kDeadzone) return 0.0f;
    return v;
}

void log_line(LogFn log, const char* fmt, ...) {
    if (!log) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    log(buf);
}

#ifdef ME_VITA
void shape_look_stick(int& rx, int& ry, float sensitivity, bool invert_y) {
    // Match me_stick's 15% radial deadzone, scale the active deflection by
    // sensitivity, and encode back into bytes so me_stick recovers the scaled
    // radial pair without clipping diagonals or jumping past a 30% band.
    constexpr float deadzone = .15f;
    const float x = float(rx - 128) / (rx < 128 ? 128.f : 127.f);
    const float y = float(ry - 128) / (ry < 128 ? 128.f : 127.f) * (invert_y ? -1.f : 1.f);
    const auto stick = me_stick(x, y);
    const float sx = stick[0] * sensitivity;
    const float sy = stick[1] * sensitivity;
    const float mag = std::sqrt(sx * sx + sy * sy);
    if (mag <= 1e-6f) {
        rx = ry = 128;
        return;
    }
    const float clamped = std::min(mag, 1.f);
    const float encoded = deadzone + (1.f - deadzone) * clamped;
    const float scale = encoded / mag;
    const float ex = std::clamp(sx * scale, -1.f, 1.f);
    const float ey = std::clamp(sy * scale, -1.f, 1.f);
    rx = std::clamp(128 + int(std::lround((ex < 0.f ? 128.f : 127.f) * ex)), 0, 255);
    ry = std::clamp(128 + int(std::lround((ey < 0.f ? 128.f : 127.f) * ey)), 0, 255);
}

// At 30 Hz a complete press and release can occur between rendered frames.
// Keep the latest analog position, but also deliver new button edges once.
// Use actual simultaneous holds (never the union of taps) for the exit chord.
struct LivePad {
    SceCtrlData last{};
    int failures = 0;
    uint32_t pressed = 0;
    uint32_t menu_consumed = 0;
    uint32_t delivered = 0;
    uint32_t deferred = 0;

    LivePad() { last.lx = last.ly = last.rx = last.ry = 128; }

    bool poll(SceCtrlData& pad) {
        SceCtrlData history[8]{};
        const int n = sceCtrlPeekBufferPositive(0, history, last.timeStamp ? 8 : 1);
        pressed = 0;
        if (n <= 0) {
            if (++failures == 3) {
                last.buttons = 0;
                last.lx = last.ly = last.rx = last.ry = 128;
            }
            pad = last;
            return false;
        }
        failures = 0;
        const bool reversed = history[0].timeStamp > history[n - 1].timeStamp;
        for (int i = 0; i < n; ++i) {
            const auto& next = history[reversed ? n - 1 - i : i];
            if (last.timeStamp && next.timeStamp <= last.timeStamp) continue;
            pressed |= next.buttons & ~last.buttons;
            last = next;
        }
        menu_consumed &= last.buttons & ~pressed;
        pad = last;
        return true;
    }

    uint32_t gameplay(bool paused, bool was_paused) {
        if (paused) {
            if (!was_paused) deferred |= pressed;
            return 0;
        }
        // tick_pad detects changes against its last simulated frame. If a
        // held button was released and re-pressed during a hitch or pause,
        // report the release now and the second press on the next tick.
        const uint32_t active = (last.buttons | pressed | deferred) & ~menu_consumed;
        deferred = delivered & (pressed | deferred) & active;
        delivered = active & ~deferred;
        return delivered;
    }
};

bool live_view_me(const SceneAppOptions& options, SceneBindingPlan& plan, Renderer& renderer,
                  Camera& camera, LogFn log, size_t* sp01_last_resolved) {
    PlayerCameraPOV view;
    std::string error;
    if (options.me_sp01) {
        if (!options.me_sp01->player_view(view, error)) {
            log_line(log, "SP01 live view failed: %s", error.c_str());
            return false;
        }
        const auto& bindings = options.me_sp01->sync_bindings(plan);
        const size_t resolved = size_t(std::count_if(
            bindings.begin(), bindings.end(), [](const auto& b) { return b.resolved; }));
        if (sp01_last_resolved && resolved != *sp01_last_resolved) {
            *sp01_last_resolved = resolved;
            if (resolved < bindings.size()) {
                log_line(log, "SP01 live scene bindings %u/%u resolved (unloaded/hidden movers skipped)",
                         unsigned(resolved), unsigned(bindings.size()));
            }
        }
        renderer.apply_scene_snapshot(bindings);
        camera.znear = options.me_sp01->near_clip();
    } else {
        auto& session = *options.me_world;
        if (!session.player_view(view, error)) {
            log_line(log, "SP00 live view failed: %s", error.c_str());
            return false;
        }
        const auto& bindings = plan.sync(session.world, nullptr);
        if (bindings.size() != 29 || std::any_of(bindings.begin(), bindings.end(),
                                                [](const auto& binding) { return !binding.resolved; })) {
            log_line(log, "SP00 live unresolved or stale scene bindings (%u)", unsigned(bindings.size()));
            return false;
        }
        renderer.apply_scene_snapshot(bindings);
        camera.znear = session.near_clip();
    }
    camera.x = view.location.x;
    camera.y = view.location.y;
    camera.z = view.location.z;
    camera.yaw = ue_rotator_to_radians(view.rotation.yaw);
    camera.pitch = ue_rotator_to_radians(view.rotation.pitch);
    camera.fov_y = camera_vertical_fov(view.fov, 960.f / 544.f);
    return true;
}
#endif

}  // namespace

bool set_scene_sampling_mode(LogFn log) {
#ifdef ME_VITA
    const int wide = sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    if (wide >= 0) return true;
    log_line(log, "pad: analog wide failed 0x%08X, trying analog", unsigned(wide));
#endif
    const int rc = sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    if (rc < 0) log_line(log, "pad: analog failed 0x%08X", unsigned(rc));
    return rc >= 0;
}

int run_scene_app(const SceneAppOptions& options, LogFn log, SceneAppStats* stats) {
    const bool scripted = !options.views.empty();
    if (options.view_frames <= options.warmup_frames || options.view_frames > 10000 || options.warmup_frames < 0) {
        log_line(log,"scene: invalid hold/warmup counts"); return 1;
    }
    SceneData scene;
    std::string why;
    const unsigned long long load_start = now_us();
    if (!load_scene_file(options.scene_path, &scene, &why)) {
        log_line(log, "scene: %s", why.c_str());
        return 1;
    }
    const double load_ms = double(now_us() - load_start) / 1000.0;
    log_line(log, "scene_vsc_ms=%.3f", load_ms);
    log_line(log,
             "scene %s: %u vertices %u indices %u draws %u materials %u textures; "
             "baked %s, Z-up %s",
             options.scene_path.c_str(), unsigned(scene.vertices.size()),
             unsigned(scene.indices.size()), unsigned(scene.draws.size()),
             unsigned(scene.materials.size()), unsigned(scene.textures.size()),
             (scene.flags & kSceneBakedWorldTransforms) ? "yes" : "no",
             (scene.flags & kSceneZUp) ? "yes" : "no");
    log_line(log, "scene bounds (%.0f %.0f %.0f)..(%.0f %.0f %.0f), load %.1f ms",
             scene.bounds_min[0], scene.bounds_min[1], scene.bounds_min[2],
             scene.bounds_max[0], scene.bounds_max[1], scene.bounds_max[2], load_ms);
    log_line(log, "scene materials: %u two-sided, %u masked, %u translucent",
             unsigned(scene.two_sided_draws()), unsigned(scene.masked_draws()),
             unsigned(scene.translucent_draws()));

#ifdef ME_VITA
    SceneBindingPlan plan(scene.bindings);
#endif
    const auto init_start = now_us();
    Renderer renderer;
    renderer.set_qualification(options.qualification, options.spatial_cull, options.draw_percent, options.global_batch);
    renderer.set_render_scale(options.render_scale);
    renderer.set_hsr_opaque(options.hsr_opaque);
    renderer.set_lightmap_format(options.lightmap_format);
    renderer.set_grade_mode(options.grade_mode);
    renderer.set_display_gamma(options.display_gamma);
    renderer.set_post_impl(options.post_impl, options.scene_path);
    if (options.me_post) renderer.set_me_post(*options.me_post);
    renderer.set_presentation(options.vsync, options.display_buffers, options.vsync_interval);
    renderer.set_present_options(options.presentation);
    if (!renderer.init(960, 544, log, options.loading_frame)) {
        log_line(log, "scene: renderer init failed: %s", renderer.error());
        return 1;
    }
    log_line(log, "renderer_init_ms=%.3f", (now_us() - init_start) / 1000.);
    const auto lod_start = now_us();
    bool full_verify = true;
#ifdef ME_VITA
    full_verify = options.qualification || (!options.me_world && !options.me_sp01);
#endif
    if (!renderer.configure_lod(options.lod, options.scene_path, scene, full_verify)) {
        log_line(log, "scene: LOD failed: %s", renderer.error());
        return 1;
    }
    log_line(log, "scene_vsl_ms=%.3f full_verify=%d", (now_us() - lod_start) / 1000., int(full_verify));
    const auto upload_start = now_us();
    if (!renderer.upload_scene(std::move(scene), options.texture_dir, log)) {
        log_line(log, "scene: upload failed: %s", renderer.error());
        renderer.shutdown();
        return 1;
    }
    const RenderStats& rs = renderer.stats();
    const auto upload_us = now_us() - upload_start;
    log_line(log, "textures_ms=%.3f upload_ms=%.3f", rs.textures_us / 1000.,
             (upload_us - rs.textures_us) / 1000.);
    double characters_ms = 0;
    log_line(log,
             "render totals: %d textures %u B, vertex %u B, index %u B, cdram %u B, "
             "user %u B, shaders %d B, draws/frame %d, triangles %d",
             rs.textures, unsigned(rs.texture_bytes), unsigned(rs.vertex_bytes),
             unsigned(rs.index_bytes), unsigned(rs.cdram_bytes), unsigned(rs.user_bytes),
             rs.shader_bytes, rs.draws, rs.triangles);

    Camera camera;
    if (options.far_clip > camera.znear) camera.zfar = options.far_clip;
#ifdef ME_VITA
    const bool live_me = options.me_world != nullptr || options.me_sp01 != nullptr;
    const char* live_tag = options.me_sp01 ? "SP01" : "SP00";
    MeHudGxm hud_stream;
    MeCharacters cast;
    auto* hud = options.me_hud;
    LivePad live_pad;
    uint32_t previous_menu_stick = 0;
    int previous_move = -1;
    int previous_track = -1;
    uint64_t moving_us = 0, moving_frames = 0;
    bool was_moving = false;
    bool have_position = false;
    Vec3 last_position{};
    std::string previous_prompt, previous_subtitle, prev_sp01_checkpoint;
    bool npc_visible = false;
    bool first_person_visible = true;
    std::vector<int> sp01_npc_meshes;
    std::vector<uint8_t> sp01_npc_vis;
    size_t sp01_prev_visible_npcs = 0;
    double hud_ms = 0;
    size_t sp01_last_resolved = SIZE_MAX;
    if (live_me) {
        if (scripted || options.qualification ||
            !live_view_me(options, plan, renderer, camera, log, &sp01_last_resolved)) return 1;
        const auto hud_start = now_us();
        if (!hud || !options.me_audio || !hud_stream.init(renderer) || !hud_stream.sync(*hud)) {
            log_line(log, "%s HUD init failed", live_tag);
            return 1;
        }
        renderer.me_hud = &hud_stream;
        log_line(log, "hud_init_ms=%.3f", (now_us() - hud_start) / 1000.);
        log_line(log, "%s live HUD %s textured=%d batches=%u%s%s", live_tag,
                 hud->state().language == MeHudLanguage::FRA ? "FRA" : "INT",
                 int(hud_stream.textured_ui()), unsigned(hud_stream.batch_count()),
                 hud_stream.ui_error().empty() ? "" : " err=", hud_stream.ui_error().c_str());
        const auto character_start = now_us();
        const auto dir = options.me_sp01 ? (options.me_sp01->stage() + "/scene/characters")
                                         : (options.texture_dir + "/characters");
        set_skin_impl(SkinImpl::Neon);
        if (options.me_sp01) {
            auto& sp01_cast = options.me_sp01->characters();
            if (sp01_cast.upper.vertices.empty() && !options.me_sp01->load_characters(why)) {
                log_line(log, "SP01 characters load failed: %s", why.c_str());
                return 1;
            }
            size_t max_npc_verts = 0;
            for (const auto& nm : sp01_cast.npcs) max_npc_verts = std::max(max_npc_verts, nm.vertices.size());
            std::vector<size_t> dynamic_caps;
            if (sp01_cast.npc_available() && max_npc_verts > 0)
                dynamic_caps.assign(Sp01VitaCharacters::kMaxLiveNpcs, max_npc_verts);
            if (!renderer.upload_character(sp01_cast.upper, dir, log) ||
                !renderer.upload_character_parts(sp01_cast.parts, dir, log) ||
                (!dynamic_caps.empty() && !renderer.upload_npc_meshes(sp01_cast.npcs, {}, dir, log, dynamic_caps))) {
                log_line(log, "SP01 characters failed: %s %s", why.c_str(), renderer.error());
                return 1;
            }
            renderer.set_character_visible(true);
            sp01_npc_meshes.assign(dynamic_caps.size(), -1);
            sp01_npc_vis.assign(dynamic_caps.size(), 0);
            if (!sp01_npc_vis.empty()) renderer.set_npc_visible(sp01_npc_vis);
            log_line(log, "SP01 live rigs upper=%u lower=%u npc_meshes=%u dynamic_slots=%u max_npc_verts=%u",
                     unsigned(sp01_cast.upper.vertices.size()),
                     unsigned(sp01_cast.parts[0].vertices.size()),
                     unsigned(sp01_cast.npcs.size()),
                     unsigned(dynamic_caps.size()),
                     unsigned(max_npc_verts));
        } else {
            if (!cast.load(options.me_world->world, dir, why) ||
                !renderer.upload_character(cast.upper, dir, log) ||
                !renderer.upload_character_parts(cast.parts, dir, log) ||
                !renderer.upload_npc_meshes(cast.npcs, {0}, dir, log)) {
                log_line(log, "SP00 characters failed: %s %s", why.c_str(), renderer.error());
                return 1;
            }
            renderer.set_character_visible(true);
            renderer.set_npc_visible(cast.visible);
            log_line(log, "SP00 live rigs upper=%u lower=%u celeste=%u",
                     unsigned(cast.upper.vertices.size()), unsigned(cast.parts[0].vertices.size()),
                     unsigned(cast.npcs[0].vertices.size()));
        }
        characters_ms = (now_us() - character_start) / 1000.;
    } else
#endif
    if (scripted) {
        const auto& start = options.views.front();
        camera.x = start.x; camera.y = start.y; camera.z = start.z;
        camera.yaw = start.yaw * kPi / 180;
        camera.pitch = start.pitch * kPi / 180;
        camera.fov_y = camera_vertical_fov(start.hfov, 960.f / 544.f);
    } else camera_at_player_start(&camera);
    log_line(log, "camera start (%.0f %.0f %.0f) yaw %.2f deg pitch %.2f deg, fov %.0f, "
                  "near %.0f far %.0f UE units",
             camera.x, camera.y, camera.z, camera.yaw * 180.0f / kPi,
             camera.pitch * 180.0f / kPi, camera.fov_y * 180.0f / kPi, camera.znear,
             camera.zfar);

    if (!set_scene_sampling_mode(log)) return 1;
    const auto boot_start = options.loading_frame && options.loading_frame->start_us
                                ? options.loading_frame->start_us : load_start;
    std::vector<double> frame_ms;
    frame_ms.reserve(options.autoexit && options.max_frames > 0 ? size_t(options.max_frames)
                                                               : 4096);
    double interval_ms = 16.7;
    int frames = 0;
    int pad_errors = 0;
#ifdef ME_VITA
    perf::RootTick phases{};
    uint64_t tick_us = 0, sync_us = 0, skin_us = 0, draw_us = 0, join_us = 0;
    uint64_t draw_sel_us = 0, draw_lod_us = 0, draw_sort_us = 0, draw_submit_us = 0, draw_end_us = 0;
    double previous_wait_ms = 0;
#endif
    struct Observation { unsigned serial; double vertex, fragment; };
    std::vector<Observation> observations;
    if (options.gpu_deferred) observations.reserve(scripted ? options.views.size()*size_t(options.view_frames) : 10000);
    unsigned last_observed = 0;
    auto observe = [&]() {
        const auto& gpu = renderer.gpu_timing();
        if (!options.qualification || !gpu.valid() || gpu.serial() == last_observed) return;
        last_observed = gpu.serial();
        if (options.gpu_deferred) observations.push_back({gpu.serial(), gpu.vertex_ms(), gpu.fragment_ms()});
        else log_line(log,"scene gpu frame %u submit_to_vertex_done %.3f submit_to_fragment_done %.3f ms CPU-observed notification latency", gpu.serial(),gpu.vertex_ms(),gpu.fragment_ms());
    };
    std::vector<double> view_ms, intervals;
    size_t view=0;
    auto summary = [&](const char* name, std::vector<double> values) {
        if(values.empty()) return;
        std::sort(values.begin(),values.end());
        log_line(log,"scene view %u %s samples %u min %.3f median %.3f p99 %.3f max %.3f",
            unsigned(view), name, unsigned(values.size()),values.front(),values[values.size()/2],
            values[size_t(std::ceil(values.size()*.99))-1],values.back());
    };
    bool done = false;
#ifdef ME_VITA
    // Destroy the owner first on every exit, including an exception from the VM.
    FramePipeline render_owner(live_me);
    auto record_interval = [&](double ms) {
        if (frame_ms.size() < 4096) frame_ms.push_back(ms);
        else frame_ms[size_t(frames - 1) % frame_ms.size()] = ms;
    };
#endif
    log_line(log, "characters_ms=%.3f total_boot_ms=%.3f", characters_ms, (now_us() - boot_start) / 1000.);
    unsigned long long last = now_us(), last_tick = last;
    const unsigned long long start = last;
    while (!done) {
        if(options.qualification && now_us()-load_start > 210000000ULL) {
            log_line(log,"scene: qualification exceeded 210 s wall cap");renderer.shutdown();return 1;
        }
        SceCtrlData pad{};
#ifdef ME_VITA
        if (live_me) {
            if (!live_pad.poll(pad)) ++pad_errors;
        } else
#endif
        if (sceCtrlPeekBufferPositive(0, &pad, 1) <= 0) {
            ++pad_errors;
            std::memset(&pad, 0, sizeof pad);
            pad.lx = pad.ly = pad.rx = pad.ry = 128;
        }
        bool stop = (pad.buttons & SCE_CTRL_START) != 0;
#ifdef ME_VITA
        if (hud) stop = stop && (pad.buttons & SCE_CTRL_SELECT);
#endif
        if (stop) {
            log_line(log, "scene: START pressed, stopping");
            break;
        }
#ifdef ME_VITA
        // Inspect the authored full-strength LOI tint without simulating the
        // tutorial controller's distance, hint or checkpoint state.
        if (!live_me) renderer.set_runner_vision((pad.buttons & SCE_CTRL_SQUARE) != 0);
#endif
        const unsigned long long tick = now_us();
        const double wall_ms = double(tick - last) / 1000.0;
        float dt = float(wall_ms / 1000.0);
        if (dt > 0.1f) dt = 0.1f;
        if (dt < 0.0005f) dt = 0.0005f;
        last = tick;

#ifdef ME_VITA
        if (live_me) {
            if (frames) record_interval(wall_ms);
            const uint32_t pressed = live_pad.pressed;
            uint32_t menu_stick = 0;
            if (pad.ly < 48) menu_stick |= SCE_CTRL_UP;
            else if (pad.ly > 208) menu_stick |= SCE_CTRL_DOWN;
            if (pad.lx < 48) menu_stick |= SCE_CTRL_LEFT;
            else if (pad.lx > 208) menu_stick |= SCE_CTRL_RIGHT;
            const uint32_t stick_pressed = menu_stick & ~previous_menu_stick;
            previous_menu_stick = menu_stick;
            const bool was_paused = hud->state().menu != MeHudMenu::None;
            auto menu_key = [&](MeHudKey key) {
                const auto action = options.me_sp01 ? options.me_sp01->press_hud(key)
                                                    : options.me_world->press_hud(key);
                if (action == MeHudAction::OptionChanged && hud->profile())
                    options.me_audio->set_master_volume(hud->profile()->audio_volume / 100.0f);
                if ((action == MeHudAction::QuitToMenu || action == MeHudAction::Restart) &&
                    options.me_exit_action) {
                    *options.me_exit_action = action;
                    done = true;
                }
            };
            if (pressed & SCE_CTRL_START) menu_key(MeHudKey::Start);
            else if (pressed & SCE_CTRL_SELECT) menu_key(MeHudKey::Select);
            else if (was_paused) {
                const uint32_t nav = pressed | stick_pressed;
                if (pressed & SCE_CTRL_CROSS) {
                    live_pad.menu_consumed |= SCE_CTRL_CROSS;
                    menu_key(MeHudKey::Cross);
                } else if (pressed & SCE_CTRL_CIRCLE) {
                    live_pad.menu_consumed |= SCE_CTRL_CIRCLE;
                    menu_key(MeHudKey::Circle);
                } else if (nav & SCE_CTRL_UP) menu_key(MeHudKey::Up);
                else if (nav & SCE_CTRL_DOWN) menu_key(MeHudKey::Down);
                else if (nav & SCE_CTRL_LEFT) menu_key(MeHudKey::Left);
                else if (nav & SCE_CTRL_RIGHT) menu_key(MeHudKey::Right);
            }
            if (done) {
                options.me_audio->set_paused(true);
                break;
            }
            const bool paused = hud->state().menu != MeHudMenu::None;
            if (paused != was_paused) {
                options.me_audio->set_paused(paused);
                log_line(log, "%s live pause=%d", live_tag, int(paused));
            }
            PadSample sample;
            // One world tick per frame. Two SP01 ticks exceed the 30 Hz budget.
            sample.dt = std::clamp(dt, 1.f / 240.f, .05f);
            sample.lx = pad.lx;
            sample.ly = pad.ly;
            sample.rx = pad.rx;
            sample.ry = pad.ry;
            if (const auto* profile = hud->profile())
                shape_look_stick(sample.rx, sample.ry, profile->look_sensitivity, profile->invert_y);
            // Resume on this tick. Suppress only the menu key until release.
            const auto buttons = live_pad.gameplay(paused, was_paused);
            // Standard polling returns TRIGGER; L1/R1 are Ext2-only bits.
            if (buttons & SCE_CTRL_LTRIGGER) sample.buttons |= MeL1;
            if (buttons & SCE_CTRL_RTRIGGER) sample.buttons |= MeL2;
            if (buttons & SCE_CTRL_RIGHT) sample.buttons |= MeR1;
            if (buttons & SCE_CTRL_LEFT) sample.buttons |= MeR2;
            if (buttons & SCE_CTRL_CROSS) sample.buttons |= MeCross;
            if (buttons & SCE_CTRL_CIRCLE) sample.buttons |= MeCircle;
            if (buttons & SCE_CTRL_SQUARE) sample.buttons |= MeSquare;
            if (buttons & SCE_CTRL_TRIANGLE) sample.buttons |= MeTriangle;
            if (paused) {
                hud_ms += double(sample.dt) * 1000.;
                const auto elapsed = uint32_t(hud_ms);
                hud_ms -= elapsed;
                hud->tick(elapsed);
                if (!options.me_audio->pump(sample.dt)) return 1;
            } else {
                if (options.me_sp01) {
                    perf::RootTickScope scope(&phases);
                    if (!options.me_sp01->tick_pad(sample)) return 1;
                    if (options.me_sp01_zone_swap && options.me_sp01->pending_zone_swap()) {
                        *options.me_sp01_zone_swap = true;
                        done = true;
                        log_line(log, "SP01 Pt1->Pt2 zone swap triggered at frame=%d", frames + 1);
                        break;
                    }
                } else {
                    hud_ms += double(sample.dt) * 1000.;
                    const auto elapsed = uint32_t(hud_ms);
                    hud_ms -= elapsed;
                    hud->tick(elapsed);
                    perf::RootTickScope scope(&phases);
                    options.me_world->tick_pad(sample);
                }
            }
            if (previous_prompt != hud->state().prompt || previous_subtitle != hud->state().subtitle) {
                previous_prompt = hud->state().prompt;
                previous_subtitle = hud->state().subtitle;
                log_line(log, "%s live HUD frame=%d prompt=%.116s voice=%.76s",
                         live_tag, frames + 1, previous_prompt.c_str(), previous_subtitle.c_str());
            }
            const auto simulated = now_us();
            // N+1 may simulate during N's skin and submission. Do not mutate
            // any render-owned snapshot or read renderer stats until it joins.
            render_owner.wait();
            const auto joined = now_us();
            join_us += joined - simulated;
            if (frames && frames % 60 == 0) {
                log_line(log, "%s skin %.3f ms sel %.2f prev %.3f ms draw %.3f ms (up %.2f sort %.2f sub %.2f end %.2f) join %.3f ms draws=%d tris=%d",
                         live_tag, skin_us / 60000., draw_sel_us / 60000., previous_wait_ms / 60., draw_us / 60000.,
                         draw_lod_us / 60000., draw_sort_us / 60000., draw_submit_us / 60000., draw_end_us / 60000.,
                         join_us / 60000., rs.scene_draws, rs.scene_triangles);
                skin_us = draw_us = draw_sel_us = draw_lod_us = draw_sort_us = draw_submit_us = draw_end_us = join_us = 0;
                previous_wait_ms = 0;
            }
            if (!live_view_me(options, plan, renderer, camera, log, &sp01_last_resolved)) return 1;
            if (options.me_sp01) {
                if (!options.me_sp01->capture_characters(why)) {
                    log_line(log, "SP01 live pose capture failed: %s", why.c_str());
                    return 1;
                }
                auto& sp01_cast = options.me_sp01->characters();
                if (!sp01_npc_vis.empty()) {
                    const size_t n_slots = sp01_npc_vis.size();
                    const size_t n_live = std::min(sp01_cast.live_npc_count(), n_slots);
                    size_t visible_now = 0;
                    for (size_t i = 0; i < n_slots; ++i) {
                        if (i < n_live && sp01_cast.live_npc(i).visible && sp01_cast.live_npc(i).mesh >= 0) {
                            const int mesh = sp01_cast.live_npc(i).mesh;
                            if (sp01_npc_meshes[i] != mesh) {
                                renderer.set_npc_dynamic_mesh(i, mesh);
                                sp01_npc_meshes[i] = mesh;
                            }
                            sp01_npc_vis[i] = 1;
                            ++visible_now;
                        } else {
                            sp01_npc_vis[i] = 0;
                        }
                    }
                    renderer.set_npc_visible(sp01_npc_vis);
                    if (visible_now != sp01_prev_visible_npcs) {
                        sp01_prev_visible_npcs = visible_now;
                        log_line(log, "SP01 live NPCs visible=%u/%u frame=%d",
                                 unsigned(visible_now), unsigned(n_live), frames + 1);
                    }
                }
            } else {
                if (!cast.capture(options.me_world->world)) {
                    log_line(log, "SP00 live pose capture failed");
                    return 1;
                }
                if (npc_visible != bool(cast.visible[0])) {
                    npc_visible = cast.visible[0];
                    renderer.set_npc_visible(cast.visible);
                    log_line(log, "SP00 Celeste visible=%d frame=%d", int(npc_visible), frames + 1);
                }
            }
            const bool show_body = options.me_sp01 ? options.me_sp01->characters().first_person_visible()
                                                   : cast.first_person_visible();
            if (show_body != first_person_visible) {
                first_person_visible = show_body;
                renderer.set_character_visible(show_body);
            }
            const auto telemetry = options.me_sp01 ? options.me_sp01->story().hud_telemetry()
                                                   : options.me_world->hud_telemetry();
            hud->set_health_ratio(telemetry.health_ratio);
            hud->set_hit_flash(telemetry.hit_flash);
            hud->set_reaction_ratio(telemetry.reaction_active ? telemetry.reaction_ratio : 0.f);
            hud->set_enemy_targeted(telemetry.enemy_targeted);
            if (options.me_sp01 && !telemetry.active_checkpoint.empty() &&
                telemetry.active_checkpoint != prev_sp01_checkpoint) {
                prev_sp01_checkpoint = telemetry.active_checkpoint;
                log_line(log, "SP01 live checkpoint frame=%d name=%s",
                         frames + 1, prev_sp01_checkpoint.c_str());
                if (auto* prof = hud->profile(); prof && !hud->save_dir().empty() &&
                    prof->last_checkpoint_name != prev_sp01_checkpoint) {
                    prof->last_checkpoint_name = prev_sp01_checkpoint;
                    std::string save_err;
                    if (save_me_profile(hud->save_dir(), *prof, save_err)) hud->notify_saved(1200);
                }
            }
            hud_stream.stage(*hud);
            tick_us += simulated - tick;
            sync_us += now_us() - joined;
            auto& w = options.me_sp01 ? options.me_sp01->story().scene.world : options.me_world->world;
            auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
            const int move = pawn ? w.get_byte(pawn, "MovementState") : -1;
            if (options.me_world) {
                const int track = w.get_byte(w.get_object(w.world_info(), "Game"), "ActiveMovementChallenge");
                if (track != previous_track) {
                    log_line(log, "SP00 live challenge frame=%d track=%d", frames + 1, track);
                    previous_track = track;
                    if (auto* prof = hud->profile(); prof && !hud->save_dir().empty() &&
                        track > int(prof->sp00_best_challenge)) {
                        prof->sp00_best_challenge = uint32_t(track);
                        if (track >= 14) prof->sp00_completed = true;
                        std::string save_err;
                        if (save_me_profile(hud->save_dir(), *prof, save_err)) hud->notify_saved(1200);
                    }
                }
            }
            // Charge a wall interval to the frame that just finished, not
            // to the input sampled at the end of that interval.
            if (was_moving) {
                ++moving_frames;
                moving_us += uint64_t(wall_ms * 1000. + .5);
            }
            // A held crouch can be stationary for minutes; conversely,
            // root motion can move the pawn without reporting velocity.
            const auto pos = pawn ? w.get_vec(pawn, "Location") : last_position;
            const auto dx = pos.x - last_position.x, dy = pos.y - last_position.y, dz = pos.z - last_position.z;
            const float distance_sq = dx*dx + dy*dy + dz*dz;
            was_moving = pawn && have_position && !paused && !was_paused &&
                         distance_sq > .01f && distance_sq < 1024.f * 1024.f;
            last_position = pos;
            have_position = pawn != nullptr;
            if (move != previous_move) {
                log_line(log, "%s move frame=%d state=%d pos=%.1f,%.1f,%.1f buttons=%u",
                         live_tag, frames + 1, move, camera.x, camera.y, camera.z, unsigned(sample.buttons));
                previous_move = move;
            }
            if ((frames + 1) % 60 == 0) {
                auto ms = [&](perf::RootPhase phase) { return phases.ns[phase] / 60.e6; };
                log_line(log, "%s live cost %d mean ms tick %.3f world %.3f anim %.3f script %.3f "
                              "collision %.3f kismet %.3f sync %.3f",
                         live_tag, frames + 1, tick_us / 60000., ms(perf::RootWorld), ms(perf::RootAnimTree),
                         ms(perf::RootScript), ms(perf::RootCollision), ms(perf::RootKismet), sync_us / 60000.);
                phases = {};
                tick_us = sync_us = 0;
                const auto audio = options.me_audio->stats();
                const auto* mix = audio_instance(w.vm());
                log_line(log, "%s audio voices=%d nonzero_grains=%llu underruns=%llu errors=%d "
                              "queued=%llu shortage=%llu reprime=%llu steals=%d assets_failed=%d",
                         live_tag, audio.active_voices, (unsigned long long)audio.output.nonzero_grains,
                         (unsigned long long)audio.output.underruns, audio.output.output_errors,
                         (unsigned long long)audio.output.frames_queued,
                         (unsigned long long)audio.output.shortage_grains,
                         (unsigned long long)audio.output.reprime_grains,
                         mix->mixer().stats().voice_steals, mix->stats().errors);
            }
            if (frames % 300 == 0)
                log_line(log, "%s live frame %d pos %.2f %.2f %.2f yaw %.4f pitch %.4f near %.2f",
                         live_tag, frames + 1, camera.x, camera.y, camera.z, camera.yaw, camera.pitch, camera.znear);
        } else
#endif
        if(scripted) {
            view=size_t(frames/options.view_frames);
            const auto& p=options.views[view];
            camera.x=p.x;camera.y=p.y;camera.z=p.z;
            camera.yaw=p.yaw*kPi/180;camera.pitch=p.pitch*kPi/180;
            camera.fov_y=camera_vertical_fov(p.hfov,960.f/544.f);
            if(frames%options.view_frames==0) {
                log_line(log,"scene view %u begin frame %d hold %d warmup %d pose %.2f %.2f %.2f %.5f %.5f %.1f",
                    unsigned(view),frames+1,options.view_frames,options.warmup_frames,p.x,p.y,p.z,p.yaw,p.pitch,p.hfov);
                view_ms.clear();intervals.clear();
            }
        } else {
        const float look_x = axis(pad.rx) * kLookSpeed * dt;
        const float look_y = axis(pad.ry) * kLookSpeed * dt;
        camera_look(&camera, look_x, look_y);
        const float up = ((pad.buttons & SCE_CTRL_R1) ? 1.0f : 0.0f) -
                         ((pad.buttons & SCE_CTRL_L1) ? 1.0f : 0.0f);
        camera_move(&camera, axis(pad.ly), axis(pad.lx), up, dt, kMoveSpeed);

        }
        // Only the simulation step is capped; slow frames still count in full.
        interval_ms = interval_ms * 0.9 + wall_ms * 0.1;
        const double fps = interval_ms > 0.0 ? 1000.0 / interval_ms : 0.0;

        double drawn_ms = wall_ms;
#ifdef ME_VITA
        if (hud) {
            render_owner.submit([&renderer, &cast, &hud_stream, &skin_us, &draw_us,
                                 &draw_sel_us, &draw_lod_us, &draw_sort_us, &draw_submit_us, &draw_end_us, &previous_wait_ms,
                                 sp01 = options.me_sp01, camera, slot = unsigned(frames) & 1u] {
                if (!renderer.prepare_skin_slot(slot))
                    throw std::runtime_error("ME skin ring allocation failed");
                const auto skin_start = now_us();
                bool skinned = false;
                if (sp01) {
                    AliceDrawVertex* npc_out[Sp01VitaCharacters::kMaxLiveNpcs] = {};
                    const size_t npc_slots = std::min(renderer.npc_instance_count(),
                                                      Sp01VitaCharacters::kMaxLiveNpcs);
                    for (size_t i = 0; i < npc_slots; ++i) npc_out[i] = renderer.npc_vertices(i);
                    skinned = sp01->characters().skin_multi(
                        renderer.character_vertices(), renderer.character_part_vertices(0),
                        npc_slots ? npc_out : nullptr, npc_slots);
                } else {
                    skinned = cast.skin(renderer.character_vertices(), renderer.character_part_vertices(0),
                                        renderer.npc_vertices(0));
                }
                if (!skinned) throw std::runtime_error("ME live skin failed");
                skin_us += now_us() - skin_start;
                renderer.prepare_lod(camera);
                renderer.wait_previous_frame();
                previous_wait_ms += renderer.finish_wait_ms() + renderer.display_wait_ms();
                if (!hud_stream.flush()) throw std::runtime_error("ME HUD update failed");
                const auto draw_start = now_us();
                renderer.draw_frame(camera, nullptr);
                draw_us += now_us() - draw_start;
                const auto dp = renderer.last_draw_phases();
                draw_sel_us += dp.select;
                draw_lod_us += dp.lod;
                draw_sort_us += dp.sort;
                draw_submit_us += dp.submit;
                draw_end_us += dp.end;
            });
        } else
#endif
        {
            char overlay[192];
            std::snprintf(overlay, sizeof overlay,
                          "FPS %.1f %.1fMS\nX %.0f Y %.0f Z %.0f\nDRAWS %d TRIS %d", fps,
                          interval_ms, camera.x, camera.y, camera.z, rs.scene_draws, rs.scene_triangles);
            const auto draw_start = now_us();
            renderer.wait_previous_frame();
            observe();
            renderer.draw_frame(camera, overlay);
            drawn_ms = double(now_us() - draw_start) / 1000.0;
            frame_ms.push_back(drawn_ms);
        }
        if(scripted && frames%options.view_frames>=options.warmup_frames) {
            view_ms.push_back(drawn_ms);
            if(frames%options.view_frames>options.warmup_frames) intervals.push_back(double(tick-last_tick)/1000.0);
        }
        last_tick=tick;
        ++frames;
        if(scripted && frames%options.view_frames==0) {
            summary("frame_ms",view_ms);summary("interval_ms",intervals);
            log_line(log,"scene view %u counts draws %d batches %d triangles %d frame_end %d",
                unsigned(view),rs.scene_draws,rs.scene_draws,rs.scene_triangles,frames);
            if(view+1==options.views.size()) done=true;
        }

        if ((frames % 60) == 0) {
            log_line(log, "scene frame %d %.2f ms (interval %.2f ms, %.1f fps) pos "
                          "(%.0f %.0f %.0f)",
                     frames, drawn_ms, interval_ms, fps, camera.x, camera.y, camera.z);
        }
        if (!scripted && options.autoexit && frames >= options.max_frames) done = true;
    }

#ifdef ME_VITA
    if (live_me) {
        render_owner.wait();
        renderer.wait_previous_frame();
        if (options.loading_frame && ((options.me_sp01_zone_swap && *options.me_sp01_zone_swap) ||
            (options.me_exit_action && *options.me_exit_action == MeHudAction::Restart)))
            renderer.show_loading(*options.loading_frame, hud->state().language == MeHudLanguage::FRA);
        if (frames) record_interval(double(now_us() - last) / 1000.);
        if (moving_us)
            log_line(log, "%s motion frames=%llu wall_us=%llu fps=%.2f", live_tag,
                     (unsigned long long)moving_frames, (unsigned long long)moving_us,
                     double(moving_frames) * 1.e6 / double(moving_us));
    }
#endif
    const double seconds = double(now_us() - start) / 1.0e6;
    std::sort(frame_ms.begin(), frame_ms.end());
    if (!frame_ms.empty()) {
        const double median = frame_ms[frame_ms.size() / 2];
        size_t p99i = size_t(std::ceil(0.99 * double(frame_ms.size())));
        if (p99i == 0) p99i = 1;
        if (p99i > frame_ms.size()) p99i = frame_ms.size();
        log_line(log, "scene frames %d in %.2f s, frame ms min %.2f median %.2f p99 %.2f "
                      "max %.2f, %.1f fps; pad errors %d",
                 frames, seconds, frame_ms.front(), median, frame_ms[p99i - 1],
                 frame_ms.back(), seconds > 0.0 ? double(frames) / seconds : 0.0, pad_errors);
        if (stats) {
            stats->frames = frames;
            stats->seconds = seconds;
            stats->min_ms = frame_ms.front();
            stats->median_ms = median;
            stats->p99_ms = frame_ms[p99i - 1];
            stats->max_ms = frame_ms.back();
            stats->fps = seconds > 0.0 ? double(frames) / seconds : 0.0;
        }
    }
#ifdef ME_VITA
    if (!live_me)
#endif
        renderer.wait_previous_frame();
    observe();
    if (options.gpu_deferred) {
        for (const auto& gpu : observations)
            log_line(log,"scene gpu frame %u submit_to_vertex_done %.3f submit_to_fragment_done %.3f ms CPU-observed notification latency",gpu.serial,gpu.vertex,gpu.fragment);
        for (size_t v = 0; v < options.views.size(); ++v) {
            std::vector<double> vertex, fragment;
            for (const auto& gpu : observations) {
                const unsigned f = gpu.serial - 1;
                if (f/options.view_frames == v && f%options.view_frames >= unsigned(options.warmup_frames)) {
                    vertex.push_back(gpu.vertex); fragment.push_back(gpu.fragment);
                }
            }
            view = v; summary("vertex_latency_ms",vertex); summary("fragment_latency_ms",fragment);
        }
    }
#ifdef ME_VITA
    renderer.me_hud = nullptr;
    hud_stream.shutdown();
#endif
    renderer.shutdown();
    return 0;
}

}  // namespace vita
}  // namespace amr
