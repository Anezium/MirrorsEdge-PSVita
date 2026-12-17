#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/scene_binding.h"
#include "vita/alice_file.h"
#include "vita/me_audio_bridge.h"
#include "vita/skin_workers.h"

namespace amr::vita {

// The Vita selector is deliberately a file probe, not a config value: removing
// sp01_z0/live.flag returns the same VPK to the untouched SP00 path.
bool sp01_live_flag_present(const std::string& root);

struct Sp01VitaOptions {
    // Root keeps the existing game/{Engine,TdGame}/{Config,Localization} layout.
    std::string root;
    // Empty means root + "/sp01_z0" (the on-device layout). Host tests pass the
    // cook output explicitly because it must not be written into the GOG tree.
    std::string stage;
    std::string language = "FRA";
    bool hud = true;
};

struct Sp01VitaTelemetry {
    std::vector<std::string> active_maps;
    std::vector<std::string> visible_maps;
    std::vector<std::string> pending_loads;
    std::vector<std::string> pending_unloads;
    size_t mover_bindings = 0;
    size_t resolved_movers = 0;
    size_t visible_movers = 0;
    size_t pt1_resident = 0;
    size_t pt2_arrivals_resident = 0;
    uint64_t linker_graph_bytes = 0;
    uint64_t collision_bytes = 0;
    uint64_t movement_volume_bytes = 0;
    uint64_t audio_frames_submitted = 0;
    uint64_t audio_frames_queued = 0;
    int audio_voices = 0;
    std::string checkpoint;
};

// SP01 first-person rig capture. Unlike the SP00 helper, the Celeste NPC is
// optional both as an actor and as a cooked asset pair; Faith remains required
// once load() is requested.
class Sp01VitaCharacters {
public:
    bool load(World& world, const std::string& dir, std::string& error);
    bool capture(World& world);
    bool skin(AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc);
    bool npc_available() const { return !npcs.empty(); }

    AliceMesh upper;
    std::vector<AliceMesh> parts, npcs;
    std::vector<uint8_t> visible;

private:
    AliceAnim stand_;
    std::vector<BoneXform> pose_, npc_pose_;
    Mat4 placement_, npc_placement_;
    float npc_time_ = 0;
    std::vector<Mat4> palette_, npc_palette_;
    std::vector<float> normals_, npc_normals_;
    std::unique_ptr<SkinWorkers> workers_;
    uint64_t revision_ = ~uint64_t(0);
    Object* celeste_ = nullptr;
    void bind_celeste(World& world);
};

// Owning SP01 story adapter. It keeps the boot order in one place so the
// renderer entry point only selects this object instead of SP00 and forwards
// pad/camera/binding calls. The adapter is platform-neutral except for the
// audio port bridge, whose host tests use the usual audio_out stub.
class Sp01VitaSession {
public:
    Sp01VitaSession() = default;
    ~Sp01VitaSession();
    Sp01VitaSession(const Sp01VitaSession&) = delete;
    Sp01VitaSession& operator=(const Sp01VitaSession&) = delete;

    // Boots, prepares collision/streaming/natives, creates the optional HUD and
    // binds localized audio. Login is start(), so a boot failure never leaves a
    // half-signed-in player behind. A failed object is not reusable.
    bool boot(const Sp01VitaOptions& options, std::string& error);
    bool start(std::string& error);
    bool started() const { return started_; }

    bool tick_pad(const PadSample& sample);
    bool player_view(PlayerCameraPOV& view, std::string& error) const;
    float near_clip() const;
    MeHudAction press_hud(MeHudKey key);
    void tick_hud(float dt);

    void set_checkpoint_observer(sp01::Session::CheckpointObserver observer);
    void set_stream_observer(std::function<void(const StreamingEvent&)> observer);
    void poll_stream_events();

    // SceneBindingPlan remains owned by the renderer because it is compiled
    // against that scene's immutable draw list. The adapter supplies the live
    // world and streaming state, and validates the loaded binding count instead
    // of SP00's fixed 29-mover gate.
    const std::vector<SceneBindingState>& sync_bindings(SceneBindingPlan& plan);
    bool bindings_complete() const;
    Sp01VitaTelemetry telemetry() const;

    bool load_characters(std::string& error);
    bool capture_characters(std::string& error);

    MeRuntime& runtime() { return runtime_; }
    sp01::Session& story() { return *story_; }
    MeHud* hud() { return story_ ? story_->hud() : nullptr; }
    MeAudioBridge& audio() { return audio_; }
    Sp01VitaCharacters& characters() { return characters_; }
    const MePost& post() const { return post_; }
    const sp01::Levels& levels() const { return levels_; }
    const std::string& stage() const { return stage_; }

private:
    MeRuntime runtime_;
    sp01::Levels levels_;
    std::unique_ptr<sp01::Session> story_;
    MeAudioBridge audio_;
    Sp01VitaCharacters characters_;
    MePost post_;
    std::string stage_;
    bool started_ = false;
    size_t stream_cursor_ = 0;
    std::function<void(const StreamingEvent&)> stream_observer_;
    double hud_ms_ = 0;
    size_t mover_bindings_ = 0, resolved_movers_ = 0, visible_movers_ = 0;
};

}  // namespace amr::vita
