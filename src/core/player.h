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

#include <string>

#include "vm.h"

namespace amr {

class World;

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
    int ticks() const { return ticks_; }

    // Raw input axes as the input device writes them before PlayerInput runs:
    // aBaseY (forward), aStrafe, aTurn, aLookUp, aUp, aMouseX, aMouseY. A value
    // of 1 is a full deflection. Unknown names are ignored.
    void set_axis(const char* axis, float value);
    float axis(const char* axis) const;
    // Zeroes every axis, the state of the input device at the start of a frame.
    void begin_frame();

    // Engine.PlayerController.PlayerTick(DeltaTime) through the script event,
    // which dispatches to the controller state's PlayerTick (AlicePlayerController
    // overrides it and calls its super).
    void tick(float dt);

private:
    // The camera has no viewport; the engine's UpdateCamera would fill
    // CameraCache.POV each frame. The input projection reads it
    // (PlayerController.GetPlayerViewPoint -> Camera.GetCameraViewPoint), so
    // keep the POV on the pawn's eye and facing before PlayerTick runs.
    void sync_camera();

    World& world_;
    Vm& vm_;
    Object* object_ = nullptr;
    Object* controller_ = nullptr;
    Object* input_ = nullptr;
    Object* camera_ = nullptr;
    int ticks_ = 0;
};

}  // namespace amr
