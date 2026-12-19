#include <cstdio>
#include <cstring>
#include <exception>
#include <malloc.h>
#include <memory>
#include <string>

#include <psp2/io/stat.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>

#include "core/animtree.h"
#include "core/body_blob.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_save.h"
#include "core/me_world.h"
#include "core/vita_paths.h"
#include "vita/me_audio_bridge.h"
#include "vita/me_sp01_vita.h"
#include "vita/scene_app.h"

extern "C" {
unsigned int _newlib_heap_size_user = AMR_VITA_HEAP_MIB * 1024u * 1024u;
unsigned int sceUserMainThreadStackSize = 1024u * 1024u;
}

namespace {
constexpr const char* root = AMR_VITA_DATA_ROOT;
FILE* scene_log = nullptr;

// Request the maximum application clocks. ScePower rejects a 222 MHz GPU
// crossbar (rc -2144665600, left at 111); 166 is the highest accepted step.
// Restore the previous settings before idling, including on setup failures.
struct SceneClocks {
    struct Clock {
        const char* name;
        int (*get)();
        int (*set)(int);
        int target, original;
    };
    Clock clocks[4] = {
        {"arm", scePowerGetArmClockFrequency, scePowerSetArmClockFrequency, 444, 0},
        {"bus", scePowerGetBusClockFrequency, scePowerSetBusClockFrequency, 222, 0},
        {"gpu", scePowerGetGpuClockFrequency, scePowerSetGpuClockFrequency, 222, 0},
        {"xbar", scePowerGetGpuXbarClockFrequency, scePowerSetGpuXbarClockFrequency, 166, 0},
    };
    FILE* file;
    explicit SceneClocks(FILE* f) : file(f) {
        for (auto& c : clocks) c.original = c.get();
        for (auto& c : clocks) {
            const int rc = c.original > 0 && c.original < c.target ? c.set(c.target) : 0;
            std::fprintf(file, "clock %s before %d target %d rc %d actual %d MHz\n",
                         c.name, c.original, c.target, rc, c.get());
        }
    }
    ~SceneClocks() {
        for (auto& c : clocks) {
            const int rc = c.original > 0 && c.get() != c.original ? c.set(c.original) : 0;
            std::fprintf(file, "clock %s restore rc %d actual %d MHz\n", c.name, rc, c.get());
        }
    }
};

void report(FILE* file, const std::string& line) {
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    const int rc = sceKernelGetFreeMemorySize(&mem);
    const auto heap = mallinfo();
    std::fprintf(file, "%s\nmemory rc=%d user_free=%d cdram_free=%d phycont_free=%d "
                       "heap_used=%u heap_free=%u arena=%u\n",
                 line.c_str(), rc, mem.size_user, mem.size_cdram, mem.size_phycont,
                 unsigned(heap.uordblks), unsigned(heap.fordblks), unsigned(heap.arena));
    std::fflush(file);
}

void render_log(const char* line) {
    // Keep per-frame samples buffered, and sample memory at stage boundaries.
    if (!std::strncmp(line, "render totals:", 14) || !std::strncmp(line, "scene view ", 11) ||
        !std::strncmp(line, "SP00 live ", 10) || !std::strncmp(line, "SP01 live ", 10))
        report(scene_log, line);
    else std::fprintf(scene_log, "%s\n", line);
}

bool read_views(FILE* file, amr::vita::SceneAppOptions& options) {
    FILE* views = std::fopen((options.scene_path + ".views").c_str(), "r");
    if (!views) {
        report(file, "missing SP00 qualification views");
        return false;
    }
    char line[192];
    while (std::fgets(line, sizeof line, views)) {
        amr::vita::ScenePose pose;
        if (!amr::vita::parse_scene_pose(line, pose) || options.views.size() >= 16) {
            std::fclose(views);
            report(file, "invalid SP00 qualification views");
            return false;
        }
        options.views.push_back(pose);
    }
    const bool valid = !std::ferror(views) && !options.views.empty();
    std::fclose(views);
    return valid;
}

bool render_sp01(FILE* file, amr::MeProfile& profile) {
    SceneClocks clocks(file);
    report(file, "SP01 booting 27 packages at 444 MHz");
    amr::vita::Sp01VitaSession session;
    amr::vita::Sp01VitaOptions boot;
    boot.root = root;
    boot.stage = std::string(root) + "/sp01_z0";
    boot.language = profile.language == amr::MeHudLanguage::INT ? "INT" : "FRA";
    std::string why;
    if (!session.boot(boot, why)) {
        report(file, "SP01 boot failed: " + why);
        return false;
    }
    report(file, "SP01 packages linked; starting Edge_Start");
    if (!session.start(why)) {
        report(file, "SP01 start failed: " + why);
        return false;
    }
    if (auto* hud = session.hud()) hud->bind_profile(&profile, amr::kMeVitaSaveDir);
    session.audio().set_master_volume(profile.audio_volume / 100.0f);
    amr::PadSample neutral;
    neutral.dt = 1.f / 60.f;
    if (!session.tick_pad(neutral)) {
        report(file, "SP01 first tick failed");
        return false;
    }
    amr::PlayerCameraPOV first_view;
    if (!session.player_view(first_view, why)) {
        report(file, "SP01 first view failed: " + why);
        return false;
    }
    const auto video = amr::me_perf_video_mode(profile.perf_mode);
    amr::vita::SceneAppOptions options;
    options.scene_path = session.stage() + "/scene/Edge_p.vsc";
    options.texture_dir = session.stage() + "/scene";
    options.qualification = false;
    options.me_post = &session.post();
    options.me_hud = session.hud();
    options.me_audio = &session.audio();
    options.me_sp01 = &session;
    options.far_clip = 1000000.f;
    options.render_scale = video.render_scale;
    options.vsync_interval = profile.perf_mode == amr::MePerfMode::Quality30 ? 2u : 1u;
    options.lod.bias = 1.f;
    options.lod.enabled = true;
    options.lod.index16 = true;
    options.lod.index_cdram = true;
    options.lod.vertex_cdram = false;
    options.presentation.log = amr::vita::PresentationOptions::Log::Cadence;
    options.presentation.sync = amr::vita::PresentationOptions::Sync::Gpu;

    scene_log = file;
    const int rc = amr::vita::run_scene_app(options, render_log, nullptr);
    scene_log = nullptr;
    session.audio().shutdown();
    const auto out = session.audio().stats().output;
    report(file, "SP01 audio played=" + std::to_string(out.frames_played) +
                 " nonzero_grains=" + std::to_string(out.nonzero_grains) +
                 " dropped=" + std::to_string(out.frames_dropped) +
                 " underruns=" + std::to_string(out.underruns) +
                 " errors=" + std::to_string(out.output_errors));
    return rc == 0;
}

bool render_sp00(FILE* file, amr::MeRuntime& runtime, bool live, amr::MeProfile& profile) {
    amr::MePost post;
    std::string why;
    if (!amr::read_me_post(runtime.linker, "Tutorial_p", post, why)) {
        report(file, why);
        return false;
    }
    amr::vita::SceneAppOptions options;
    options.scene_path = std::string(root) + "/sp00/SP00.vsc";
    options.texture_dir = std::string(root) + "/sp00";
    options.qualification = !live;
    options.me_post = &post;
    options.far_clip = 1000000.f;  // The SP00 sky dome reaches 868k UE units.
    if (live) {
        const auto video = amr::me_perf_video_mode(profile.perf_mode);
        options.render_scale = video.render_scale;
        options.vsync_interval = profile.perf_mode == amr::MePerfMode::Quality30 ? 2u : 1u;
        options.presentation.sync = amr::vita::PresentationOptions::Sync::Gpu;
    } else {
        options.render_scale = 2.f / 3.f;
    }
    options.lod.bias = 1.f;
    report(file, "SP00 WorldInfo curves, fixed outdoor exposure " + std::to_string(post.low * post.low));
    options.gpu_deferred = !live;
    options.presentation.log = amr::vita::PresentationOptions::Log::Cadence;
    options.lod.enabled = true;
    options.lod.index16 = true;
    options.lod.index_cdram = true;
    options.lod.vertex_cdram = false;
    if (!live && !read_views(file, options)) return false;
    SceneClocks clocks(file);
    std::unique_ptr<amr::MeWorld> session;
    amr::vita::MeAudioBridge audio;
    if (live) {
        session = std::make_unique<amr::MeWorld>(runtime);
        const char* audio_lang = profile.language == amr::MeHudLanguage::INT ? "INT" : "FRA";
        if (!audio.init(std::string(root) + "/audio/" + audio_lang) &&
            (profile.language != amr::MeHudLanguage::INT || !audio.init(std::string(root) + "/audio/FRA"))) {
            report(file, "SP00 audio open failed: " + std::to_string(audio.stats().output.open_error));
            return false;
        }
        if (!session->prepare(std::string(root) + "/sp00/collision", why)) {
            report(file, "SP00 prepare failed: " + why);
            return false;
        }
        if (!audio.bind()) {
            auto* mix = amr::audio_instance(*runtime.vm);
            report(file, "SP00 audio bind failed: " + (mix ? mix->error() : std::string("missing mixer")));
            return false;
        }
        options.me_audio = &audio;
        options.me_hud = &session->enable_hud(profile.language);
        options.me_hud->bind_profile(&profile, amr::kMeVitaSaveDir);
        audio.set_master_volume(profile.audio_volume / 100.0f);
        report(file, "SP00 FRA audio bound to 48 kHz threaded SceAudio");
        report(file, "SP00 live adopted seven levels; package streams released");
        const auto game = session->start();
        if (!game.error.empty() || !game.pawn || !game.player_controller || !game.player_input || !game.player_camera) {
            report(file, "SP00 login failed: " + game.error);
            return false;
        }
        amr::PadSample neutral;
        neutral.dt = 1.f / 60.f;
        session->tick_pad(neutral);
        amr::PlayerCameraPOV view;
        if (!session->player_view(view, why)) {
            report(file, "SP00 first view failed: " + why);
            return false;
        }
        const auto mem = amr::animtree_asset_memory(runtime.linker);
        report(file, "SP00 live animation retained=" + std::to_string(mem.mesh.retained_bytes + mem.sequence.retained_bytes)
                     + " decoded=" + std::to_string(mem.mesh.decoded_bytes + mem.sequence.decoded_bytes));
        options.me_world = session.get();
    }
    scene_log = file;
    const int rc = amr::vita::run_scene_app(options, render_log, nullptr);
    scene_log = nullptr;
    if (live) {
        audio.shutdown();
        const auto out = audio.stats().output;
        report(file, "SP00 audio played=" + std::to_string(out.frames_played) +
                     " nonzero_grains=" + std::to_string(out.nonzero_grains) +
                     " dropped=" + std::to_string(out.frames_dropped) +
                     " underruns=" + std::to_string(out.underruns) +
                     " errors=" + std::to_string(out.output_errors));
    }
    return rc == 0;
}
}  // namespace

int main() {
    sceIoMkdir(root, 0777);
    FILE* file = std::fopen(AMR_VITA_DATA_ROOT "/boot.log", "a");
    if (!file) return 1;
    auto log = [file](const std::string& message) { report(file, message); };
    log("MEDG00001 boot v536/43");
    amr::MeProfile profile = amr::default_me_profile();
    std::string profile_error;
    const bool loaded_profile = amr::load_me_profile(amr::kMeVitaSaveDir, profile, profile_error);
    log(loaded_profile ? "ME profile loaded from ux0:data/me/save/profile.sav"
                       : ("ME profile defaults (" + profile_error + ")"));
    {
        SceIoStat mode_stat{};
        if (sceIoGetstat(AMR_VITA_DATA_ROOT "/quality30.flag", &mode_stat) == 0) {
            profile.perf_mode = amr::MePerfMode::Quality30;
            log("ME video override: quality30.flag (960x544 @ 30 FPS)");
        } else if (sceIoGetstat(AMR_VITA_DATA_ROOT "/perf60.flag", &mode_stat) == 0) {
            profile.perf_mode = amr::MePerfMode::Performance60;
            log("ME video override: perf60.flag (640x363 @ 60 FPS)");
        }
    }
    amr::MeRuntime runtime;
    bool ok = false;
    try {
        if (amr::vita::sp01_live_flag_present(root)) {
            log("SP01 live stick mode");
            ok = render_sp01(file, profile);
            log(ok ? "SP01 renderer finished" : "SP01 renderer failed");
        } else {
            SceIoStat stat{};
            const bool live = sceIoGetstat(AMR_VITA_DATA_ROOT "/sp00/live.flag", &stat) == 0;
            log(live ? "SP00 live stick mode" : "SP00 loader / fixed views");
            const char* boot_lang = profile.language == amr::MeHudLanguage::INT ? "INT" : "FRA";
            ok = runtime.boot(root, boot_lang, log, live ? amr::MeRuntime::Use::PrepareWorld : amr::MeRuntime::Use::Runtime);
            const auto blobs = amr::body_blob_counters();
            log("SP00 amb1=" + std::to_string(blobs.used) + " bodies=" + std::to_string(blobs.bodies) +
                " misses=" + blobs.misses);
            log(ok ? "SP00 loaded" : "SP00 failed");
            if (ok && (live || sceIoGetstat(AMR_VITA_DATA_ROOT "/sp00/SP00.vsc", &stat) == 0)) {
                ok = render_sp00(file, runtime, live, profile);
                log(ok ? "SP00 renderer finished" : "SP00 renderer failed");
            }
        }
    } catch (const amr::VmError& error) {
        ok = false;
        log("VM error: " + error.message);
    } catch (const std::exception& error) {
        ok = false;
        log(std::string("exception: ") + error.what());
    }
    std::fclose(file);
    if (!ok) return 1;
    // Keep the world resident for sampling until the user exits the title.
    while (true) sceKernelDelayThread(250000);
}
