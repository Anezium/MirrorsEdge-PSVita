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
bool live_view(MeWorld& session, SceneBindingPlan& plan, Renderer& renderer, Camera& camera, LogFn log) {
    PlayerCameraPOV view;
    std::string error;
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
    camera.x = view.location.x;
    camera.y = view.location.y;
    camera.z = view.location.z;
    camera.yaw = ue_rotator_to_radians(view.rotation.yaw);
    camera.pitch = ue_rotator_to_radians(view.rotation.pitch);
    camera.fov_y = camera_vertical_fov(view.fov, 960.f / 544.f);
    camera.znear = session.near_clip();
    return true;
}
#endif

}  // namespace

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
    Renderer renderer;
    renderer.set_qualification(options.qualification, options.spatial_cull, options.draw_percent, options.global_batch);
    renderer.set_render_scale(options.render_scale);
    renderer.set_hsr_opaque(options.hsr_opaque);
    renderer.set_lightmap_format(options.lightmap_format);
    renderer.set_grade_mode(options.grade_mode);
    renderer.set_display_gamma(options.display_gamma);
    renderer.set_post_impl(options.post_impl, options.scene_path);
    if (options.me_post) renderer.set_me_post(*options.me_post);
    renderer.set_presentation(options.vsync, options.display_buffers);
    renderer.set_present_options(options.presentation);
    if (!renderer.init(960, 544, log)) {
        log_line(log, "scene: renderer init failed: %s", renderer.error());
        return 1;
    }
    if (!renderer.configure_lod(options.lod,options.scene_path,scene) ||
        !renderer.upload_scene(std::move(scene), options.texture_dir, log)) {
        log_line(log, "scene: upload failed: %s", renderer.error());
        renderer.shutdown();
        return 1;
    }
    const RenderStats& rs = renderer.stats();
    log_line(log,
             "render totals: %d textures %u B, vertex %u B, index %u B, cdram %u B, "
             "user %u B, shaders %d B, draws/frame %d, triangles %d",
             rs.textures, unsigned(rs.texture_bytes), unsigned(rs.vertex_bytes),
             unsigned(rs.index_bytes), unsigned(rs.cdram_bytes), unsigned(rs.user_bytes),
             rs.shader_bytes, rs.draws, rs.triangles);

    Camera camera;
    if (options.far_clip > camera.znear) camera.zfar = options.far_clip;
#ifdef ME_VITA
    MeHudGxm hud_stream;
    MeCharacters cast;
    auto* hud = options.me_hud;
    uint32_t previous_buttons = 0;
    int previous_move = -1;
    int previous_track = -1;
    uint64_t moving_us = 0, moving_frames = 0;
    bool was_moving = false;
    bool have_position = false;
    Vec3 last_position{};
    std::string previous_prompt, previous_subtitle;
    bool npc_visible = false;
    double hud_ms = 0;
    if (options.me_world) {
        if (scripted || options.qualification || !live_view(*options.me_world, plan, renderer, camera, log)) return 1;
        if (!hud || !options.me_audio || !hud_stream.init(renderer) || !hud_stream.sync(*hud)) {
            log_line(log, "SP00 HUD init failed");
            return 1;
        }
        renderer.me_hud = &hud_stream;
        log_line(log, "SP00 live HUD FRA batches=%u", unsigned(hud_stream.batch_count()));
        const auto dir = options.texture_dir + "/characters";
        set_skin_impl(SkinImpl::Neon);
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

    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    std::vector<double> frame_ms;
    frame_ms.reserve(options.autoexit && options.max_frames > 0 ? size_t(options.max_frames)
                                                               : 4096);
    unsigned long long last = now_us(), last_tick = last;
    const unsigned long long start = last;
    double interval_ms = 16.7;
    int frames = 0;
    int pad_errors = 0;
#ifdef ME_VITA
    perf::RootTick phases{};
    uint64_t tick_us = 0, sync_us = 0, skin_us = 0, join_us = 0;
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
    FramePipeline render_owner(options.me_world != nullptr);
    auto record_interval = [&](double ms) {
        if (frame_ms.size() < 4096) frame_ms.push_back(ms);
        else frame_ms[size_t(frames - 1) % frame_ms.size()] = ms;
    };
#endif
    while (!done) {
        if(options.qualification && now_us()-load_start > 210000000ULL) {
            log_line(log,"scene: qualification exceeded 210 s wall cap");renderer.shutdown();return 1;
        }
        SceCtrlData pad{};
        const int n = sceCtrlPeekBufferPositive(0, &pad, 1);
        if (n <= 0) {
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
        if (!options.me_world) renderer.set_runner_vision((pad.buttons & SCE_CTRL_SQUARE) != 0);
#endif
        const unsigned long long tick = now_us();
        const double wall_ms = double(tick - last) / 1000.0;
        float dt = float(wall_ms / 1000.0);
        if (dt > 0.1f) dt = 0.1f;
        if (dt < 0.0005f) dt = 0.0005f;
        last = tick;

#ifdef ME_VITA
        if (options.me_world) {
            if (frames) record_interval(wall_ms);
            const uint32_t pressed = pad.buttons & ~previous_buttons;
            previous_buttons = pad.buttons;
            const bool was_paused = hud->state().menu != MeHudMenu::None;
            auto menu_key = [&](MeHudKey key) { options.me_world->press_hud(key); };
            if (pressed & SCE_CTRL_START) menu_key(MeHudKey::Start);
            else if (pressed & SCE_CTRL_SELECT) menu_key(MeHudKey::Select);
            else if (was_paused) {
                if (pressed & SCE_CTRL_CROSS) menu_key(MeHudKey::Cross);
                else if (pressed & SCE_CTRL_CIRCLE) menu_key(MeHudKey::Circle);
                else if (pressed & SCE_CTRL_UP) menu_key(MeHudKey::Up);
                else if (pressed & SCE_CTRL_DOWN) menu_key(MeHudKey::Down);
            }
            const bool paused = hud->state().menu != MeHudMenu::None;
            if (paused != was_paused) {
                options.me_audio->set_paused(paused);
                log_line(log, "SP00 live pause=%d", int(paused));
            }
            PadSample sample;
            sample.dt = std::max(dt, 1.f / 240.f);
            sample.lx = pad.lx;
            sample.ly = pad.ly;
            sample.rx = pad.rx;
            sample.ry = pad.ry;
            // Standard polling returns TRIGGER; L1/R1 are Ext2-only bits.
            if (pad.buttons & SCE_CTRL_LTRIGGER) sample.buttons |= MeL1;
            if (pad.buttons & SCE_CTRL_RTRIGGER) sample.buttons |= MeL2;
            if (pad.buttons & SCE_CTRL_RIGHT) sample.buttons |= MeR1;
            if (pad.buttons & SCE_CTRL_LEFT) sample.buttons |= MeR2;
            if (pad.buttons & SCE_CTRL_CROSS) sample.buttons |= MeCross;
            if (pad.buttons & SCE_CTRL_CIRCLE) sample.buttons |= MeCircle;
            if (pad.buttons & SCE_CTRL_SQUARE) sample.buttons |= MeSquare;
            if (pad.buttons & SCE_CTRL_TRIANGLE) sample.buttons |= MeTriangle;
            if (paused || was_paused) {
                if (!options.me_audio->pump(sample.dt)) return 1;
            } else {
                hud_ms += double(sample.dt) * 1000.;
                const auto elapsed = uint32_t(hud_ms);
                hud_ms -= elapsed;
                hud->tick(elapsed);
                perf::RootTickScope scope(&phases);
                options.me_world->tick_pad(sample);
            }
            if (previous_prompt != hud->state().prompt || previous_subtitle != hud->state().subtitle) {
                previous_prompt = hud->state().prompt;
                previous_subtitle = hud->state().subtitle;
                log_line(log, "SP00 live HUD frame=%d prompt=%.116s voice=%.76s",
                         frames + 1, previous_prompt.c_str(), previous_subtitle.c_str());
            }
            const auto simulated = now_us();
            // N+1 may simulate during N's skin and submission. Do not mutate
            // any render-owned snapshot or read renderer stats until it joins.
            render_owner.wait();
            const auto joined = now_us();
            join_us += joined - simulated;
            if (frames && frames % 60 == 0) {
                log_line(log, "SP00 skin %.3f ms previous wait %.3f ms join %.3f ms",
                         skin_us / 60000., previous_wait_ms / 60., join_us / 60000.);
                skin_us = join_us = 0;
                previous_wait_ms = 0;
            }
            if (!live_view(*options.me_world, plan, renderer, camera, log)) return 1;
            if (!cast.capture(options.me_world->world)) {
                log_line(log, "SP00 live pose capture failed");
                return 1;
            }
            hud_stream.stage(*hud);
            if (npc_visible != bool(cast.visible[0])) {
                npc_visible = cast.visible[0];
                renderer.set_npc_visible(cast.visible);
                log_line(log, "SP00 Celeste visible=%d frame=%d", int(npc_visible), frames + 1);
            }
            tick_us += simulated - tick;
            sync_us += now_us() - joined;
            auto& w = options.me_world->world;
            auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
            const int move = w.get_byte(pawn, "MovementState");
            const int track = w.get_byte(w.get_object(w.world_info(), "Game"), "ActiveMovementChallenge");
            if (track != previous_track) {
                log_line(log, "SP00 live challenge frame=%d track=%d", frames + 1, track);
                previous_track = track;
            }
            // Charge a wall interval to the frame that just finished, not
            // to the input sampled at the end of that interval.
            if (was_moving) {
                ++moving_frames;
                moving_us += uint64_t(wall_ms * 1000. + .5);
            }
            // A held crouch can be stationary for minutes; conversely,
            // root motion can move the pawn without reporting velocity.
            const auto pos = w.get_vec(pawn, "Location");
            const auto dx = pos.x - last_position.x, dy = pos.y - last_position.y, dz = pos.z - last_position.z;
            const float distance_sq = dx*dx + dy*dy + dz*dz;
            was_moving = have_position && !paused && !was_paused &&
                         distance_sq > .01f && distance_sq < 1024.f * 1024.f;
            last_position = pos;
            have_position = true;
            if (move != previous_move) {
                log_line(log, "SP00 move frame=%d state=%d pos=%.1f,%.1f,%.1f buttons=%u",
                         frames + 1, move, camera.x, camera.y, camera.z, unsigned(sample.buttons));
                previous_move = move;
            }
            if ((frames + 1) % 60 == 0) {
                auto ms = [&](perf::RootPhase phase) { return phases.ns[phase] / 60.e6; };
                log_line(log, "SP00 live cost %d mean ms tick %.3f world %.3f anim %.3f script %.3f "
                              "collision %.3f kismet %.3f sync %.3f",
                         frames + 1, tick_us / 60000., ms(perf::RootWorld), ms(perf::RootAnimTree),
                         ms(perf::RootScript), ms(perf::RootCollision), ms(perf::RootKismet), sync_us / 60000.);
                phases = {};
                tick_us = sync_us = 0;
                const auto audio = options.me_audio->stats();
                const auto* mix = audio_instance(w.vm());
                log_line(log, "SP00 audio voices=%d nonzero_grains=%llu underruns=%llu errors=%d "
                              "queued=%llu shortage=%llu reprime=%llu steals=%d assets_failed=%d",
                         audio.active_voices, (unsigned long long)audio.output.nonzero_grains,
                         (unsigned long long)audio.output.underruns, audio.output.output_errors,
                         (unsigned long long)audio.output.frames_queued,
                         (unsigned long long)audio.output.shortage_grains,
                         (unsigned long long)audio.output.reprime_grains,
                         mix->mixer().stats().voice_steals, mix->stats().errors);
            }
            if (frames % 300 == 0)
                log_line(log, "SP00 live frame %d pos %.2f %.2f %.2f yaw %.4f pitch %.4f near %.2f",
                         frames + 1, camera.x, camera.y, camera.z, camera.yaw, camera.pitch, camera.znear);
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
            render_owner.submit([&renderer, &cast, &hud_stream, &skin_us, &previous_wait_ms,
                                 camera, slot = unsigned(frames) & 1u] {
                if (!renderer.prepare_skin_slot(slot))
                    throw std::runtime_error("SP00 skin ring allocation failed");
                const auto skin_start = now_us();
                if (!cast.skin(renderer.character_vertices(), renderer.character_part_vertices(0),
                               renderer.npc_vertices(0)))
                    throw std::runtime_error("SP00 live skin failed");
                skin_us += now_us() - skin_start;
                renderer.wait_previous_frame();
                previous_wait_ms += renderer.finish_wait_ms() + renderer.display_wait_ms();
                if (!hud_stream.flush()) throw std::runtime_error("SP00 HUD update failed");
                renderer.draw_frame(camera, nullptr);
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
    if (options.me_world) {
        render_owner.wait();
        renderer.wait_previous_frame();
        if (frames) record_interval(double(now_us() - last) / 1000.);
        if (moving_us)
            log_line(log, "SP00 motion frames=%llu wall_us=%llu fps=%.2f",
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
    if (!options.me_world)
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
