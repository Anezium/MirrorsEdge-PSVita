// The local player: the host-side part of UGameEngine's local player spawn and
// the per-frame PlayerController.PlayerTick path.
//
// The cooked script has the whole client side: Engine.PlayerController.
// InitInputSystem creates `new(self) InputClass` (AliceGame.AlicePlayerInput),
// SpawnPlayerCamera spawns `CameraClass` (AliceGame.AlicePlayerCamera) and
// PlayerTick runs PlayerInput.PlayerInput -> PlayerMove -> ProcessMove. What
// the script cannot do is create the ULocalPlayer itself: that object is made
// by the engine's native Engine.LocalPlayer.SpawnPlayActor (SUB_8257CCC0) and
// is the UPlayer the controller's `Player` property points at. This class
// performs that step and drives PlayerTick once per frame after the world's
// actor ticks, as the engine's viewport tick does.
#pragma once

#include <array>
#include <string>
#include <unordered_set>
#include <vector>

#include "vm.h"

namespace amr {

class World;

// One physical sample; Vita bytes (centre 128, up 0), and the clamped
// simulation delta. Host transcripts use: dt lx ly rx ry context_down.
struct PadSample {
    float dt = 1.f / 30.f;
    int lx = 128, ly = 128, rx = 128, ry = 128;
    bool context_down = false;
    bool left_click = false;
};
bool parse_pad_script(const std::string& text, std::vector<PadSample>* out, std::string* why);
float pad_binding_axis(int value, bool invert, float deadzone, float speed = 1.f);
struct PlayerCameraPOV { Vec3 location{}; Rot3 rotation{}; float fov = 0.f; };
bool read_camera_cache(Object* camera, PlayerCameraPOV* out);
bool is_first_person_view(Vm& vm, Object* controller);
void register_ability_camera_natives(Vm& vm);
void register_live_camera_natives(Vm& vm);
void register_previous_ability_camera_natives(Vm& vm);
void clear_camera_preset_references(World& world, const std::unordered_set<Object*>& removed);
void release_world_camera_presets(World& world);

// A context-button sample, not a generic Use command. Shipped Xe-AliceInput.ini
// Engine.PlayerInput.Bindings (XboxTypeS_X/C) executes StartContextAction on
// press, with no context release command. Other commands on those keys are out
// of this bounded adapter's scope. Vita's proposed binding is SQUARE.
struct ContextActionResult {
    bool accepted = false;      // usable local controller; sample was consumed
    bool changed = false;       // press/release edge, not a repeated hold
    bool pressed = false;
    bool dispatched = false;    // a press called the state-resolved script event
    bool script_ok = false;     // event returned without VM error, NOT event success
    bool context_started = false; // observed bContextActionStarted after dispatch
};

// Device samples contain no transforms, actor pointers or route state. Capture
// after writing the frame's input and before PlayerTick mutates the axes.
struct LocalInputSample {
    // aBaseY, aStrafe, aTurn, aLookUp, aUp, aMouseX, aMouseY, in that order.
    std::array<float, 7> axes{};
    bool context_down = false;
};

// Player FExec fallback, restricted to supported reflected parameter kinds.
void native_should_show_skip_ui(Vm&, Frame&, Object*, uint8_t*);
bool player_script_exec(World& world, Object* controller, std::string_view command);

enum class InputKeyPhase { Pressed, Released, Repeat };
enum class InputKeyEvent { Pressed, Released, Repeat };
bool update_input_key_level(Object* input, Name key, InputKeyEvent event);
bool input_key_is_down(Object* input, Name key);

class LocalPlayer {
public:
    LocalPlayer(World& world, Vm& vm);
    ~LocalPlayer();

    // Sets PlayerController.Player, then calls InitInputSystem (which creates
    // PlayerInput) and SpawnPlayerCamera (which creates PlayerCamera and calls
    // InitializeFor). Both must exist before GameInfo.PostLogin reaches
    // RestartPlayer: AliceGameInfo.SpawnDefaultPawnFor calls
    // NewPlayer.PlayerCamera.InitializeFor(ResultPawn). Returns false with *why
    // when Engine.LocalPlayer or the controller is unusable.
    bool create(Object* controller, std::string* why);

    Object* object() const { return object_; }
    Object* controller() const { return controller_; }
    Object* player_input() const { return input_; }
    Object* player_camera() const { return camera_; }
    // Clears the objects in `removed`. Returns true when the player lost its
    // engine object, controller or input, so the world must drop it.
    bool forget_unloaded_objects(const std::unordered_set<Object*>& removed);
    int ticks() const { return ticks_; }

    // Raw input axes as the input device writes them before PlayerInput runs:
    // aBaseY (forward), aStrafe, aTurn, aLookUp, aUp, aMouseX, aMouseY. A value
    // of 1 is a full deflection. Unknown names are ignored.
    void set_axis(const char* axis, float value);
    float axis(const char* axis) const;
    LocalInputSample sample_input() const;
    // Apply after begin_frame, through the same public axes/button edge path.
    ContextActionResult apply_input(const LocalInputSample& sample);
    // Zeroes every axis, the state of the input device at the start of a frame.
    void begin_frame();
    ContextActionResult apply_pad(const PadSample& sample);
    bool input_key(Name key, InputKeyPhase phase);
    // Same CameraCache.POV read by the cooked GetCameraViewPoint.
    bool camera_pov(PlayerCameraPOV* out) const;
    std::string pad_diagnostic(int frame, const PadSample& sample) const;

    // Supply down every frame from either replay or a pad adapter. Holds never
    // retrigger; release rearms only (EndContextAction is a script lifecycle
    // event, not the button-up handler). begin_frame clears axes, not buttons.
    // A failed press is consumed until release, just like a physical edge.
    ContextActionResult set_context_button(bool down);

    // Engine.PlayerController.PlayerTick(DeltaTime) through the script event,
    // which dispatches to the controller state's PlayerTick (AlicePlayerController
    // overrides it and calls its super).
    void tick(float dt);

private:
    // Legacy fixed-step probe POV. Live pad uses the cooked UpdateCamera
    // instead; both movement projection and rendering read CameraCache.POV.
    void sync_camera();

    World& world_;
    Vm& vm_;
    Object* object_ = nullptr;
    Object* controller_ = nullptr;
    Object* input_ = nullptr;
    Object* camera_ = nullptr;
    int ticks_ = 0;
    std::vector<Name> pressed_keys_;
    bool context_down_ = false;
    bool left_click_ = false;
    bool live_pad_ = false;
};

}  // namespace amr
