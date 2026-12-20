#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "game.h"
#include "level_collision.h"
#include "me_hud.h"
#include "me_parkour.h"
#include "me_runner_vision.h"
#include "player.h"
#include "world.h"

namespace amr {
struct MeRuntime;
class MeMatineeCast;
void register_me_pc_startup_natives(Vm& vm);
void register_me_player_natives(Vm& vm);
// Shared TdGame actions for both the tutorial and the story HUD.
bool me_player_input_action(World& world, Object* op);
uint32_t me_hud_milliseconds(double seconds);
void me_tutorial_message_action(World& world, MeHud& hud, Object* op, int input);
bool me_cutscene_menu(World& world, MeHudKey key, MeHudMenu menu);
void me_walk_off_ledge(World& w, Object* pawn);
void me_resample_walk(World& w, Object* pawn, Vec3 origin, float dt);
Vec3 me_walk_velocity(World& w, Object* pawn, Vec3 velocity, Vec3 acceleration,
                      Vec3 floor, float ground_speed, float dt, bool bot);

// Unit-disc response for a pair of normalized Vita stick axes.
std::array<float, 2> me_stick(float x, float y);

struct MeNativeState {
    std::array<float, 4> stick_axes{};
    // PlayerMove supplies acceleration for the next physics tick. Keep
    // its processed axes and orientation together across walking substeps.
    struct WalkInput {
        Object* pawn = nullptr;
        Object* controller = nullptr;
        int frame = -1;
        Rot3 rotation{};
        Vec3 origin{}, acceleration{};
        float forward = 0, strafe = 0;
        int turn = 0;
        bool sprint_allowed = false;
    } walk;
    struct Tilt {
        bool only = false, forward_back = false, desired = false;
    };
    std::unordered_map<Object*, Tilt> tilt;
    Object* ts_system = nullptr;
    MeHud* hud = nullptr;
    MeMatineeCast* matinee_cast = nullptr;
    MeRunnerVision runner_vision;
    Object* scene_client = nullptr;
    Object* tutorial_message = nullptr;
    float near_clip = 10.f;
    double hit_flash_time = -1.0;
};

struct MeHudLiveTelemetry {
    float health_ratio = 1.f;
    float hit_flash = 0.f;
    float reaction_ratio = 0.f;
    bool reaction_active = false;
    bool enemy_targeted = false;
    int32_t weapon_ammo = -1;
    std::string active_objective_id;
    std::string active_checkpoint;
};

inline void me_volume_key(std::vector<uint8_t>& key) {
    key.insert(key.end(), {'M','E','V','O','L','0','0','1'});
}

// Construct after the runtime and destroy before it. The active collision
// provider must outlive all script callbacks, including player teardown.
class MeWorld {
public:
    explicit MeWorld(MeRuntime& runtime);
    ~MeWorld();
    bool prepare(const std::string& directory, std::string& error);
    MeHud& enable_hud(MeHudLanguage language);
    MeHudAction press_hud(MeHudKey key);
    GameStartup start();
    bool tick_pad(const PadSample& sample);
    bool player_view(PlayerCameraPOV& view, std::string& error);
    MeHudLiveTelemetry hud_telemetry();
    float near_clip() const { return state_.near_clip; }

    LevelCollisionWorld collision, volumes;
    World world;
    const std::vector<std::string>& levels() const { return levels_; }

private:
    MeRuntime& runtime_;
    MeNativeState state_;
    std::vector<std::string> levels_;
    std::unique_ptr<LocalPlayer> player_;
    MeParkourInput input_;
    std::unique_ptr<MeHud> hud_;
    std::unique_ptr<MeMatineeCast> matinee_cast_;
    uint32_t caption_instance_ = 0;
    int caption_leaf_ = -1;
};
}  // namespace amr
