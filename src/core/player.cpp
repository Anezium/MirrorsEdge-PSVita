// Local player creation and PlayerTick (player.h).
#include "player.h"

#include <cstring>

#include "linker.h"
#include "props.h"
#include "world.h"

namespace amr {
namespace {

// The axes the input device writes on the script PlayerInput object. The order
// matches the P_GET family of PlayerInput, and the names are the ones
// Engine.PlayerInput.PlayerInput and AlicePlayerInput.PlayerInput read.
const char* const kAxes[] = {"aBaseY", "aStrafe", "aTurn", "aLookUp",
                             "aUp",   "aMouseX", "aMouseY"};
// The accumulators UPlayerInput clears before it runs the script event: the
// cooked PlayerInput adds into aForward/aStrafe (AlicePlayerInput.PlayerInput
// uses +=) and multiplies the raw axes into aTurn/aLookUp.
const char* const kFrameAxes[] = {"aBaseX", "aBaseY", "aBaseZ", "aForward", "aStrafe",
                                  "aTurn",  "aLookUp", "aUp",     "aMouseX",  "aMouseY"};

Property* prop_on(Object* o, const char* name) {
    return o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
}

float get_float_on(Object* o, const char* name) {
    Property* p = prop_on(o, name);
    float v = 0.f;
    if (p && p->pk == PropKind::Float && o->props) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

void set_float_on(Object* o, const char* name, float v) {
    Property* p = prop_on(o, name);
    if (p && p->pk == PropKind::Float && o->props) std::memcpy(o->props + p->offset, &v, 4);
}

int32_t get_int_on(Object* o, const char* name) {
    Property* p = prop_on(o, name);
    int32_t v = 0;
    if (p && p->pk == PropKind::Int && o->props) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

void set_object_on(Object* o, const char* name, Object* v) {
    Property* p = prop_on(o, name);
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(o->props + p->offset, &v, sizeof v);
}

Object* get_object_on(Object* o, const char* name) {
    Property* p = prop_on(o, name);
    Object* v = nullptr;
    if (p && (p->pk == PropKind::Object || p->pk == PropKind::Component) && o->props)
        std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

void fill_dt(Function* fn, uint8_t* parms, const void* arg) {
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Float) {
            std::memcpy(parms + p->offset, arg, 4);
            return;
        }
}

}  // namespace

LocalPlayer::LocalPlayer(World& world, Vm& vm) : world_(world), vm_(vm) {}

LocalPlayer::~LocalPlayer() {
    if (world_.local_player() == this) world_.set_local_player(nullptr);
}

bool LocalPlayer::create(Object* controller, std::string* why) {
    auto fail = [&](const char* m) {
        if (why) *why = m;
        return false;
    };
    if (!controller) return fail("no PlayerController");
    Class* cls = vm_.linker().find_class("Engine.LocalPlayer");
    if (!cls || cls->intrinsic || !cls->cdo) return fail("Engine.LocalPlayer is not a usable class");
    if (object_) return fail("the local player already exists");

    object_ = vm_.new_object(cls, world_.game_engine(), names().make("LocalPlayer_0"));
    if (!object_) return fail("could not create Engine.LocalPlayer");
    set_object_on(object_, "Outer", world_.game_engine());

    // ULocalPlayer defaults: the controller link, the network speed the login
    // path reads (GameInfo.PostLogin asks Player.CurrentNetSpeed) and the
    // controller id the input system uses for player 0.
    set_object_on(object_, "Actor", controller);
    int32_t net_speed = get_int_on(object_, "ConfiguredLanSpeed");
    if (net_speed <= 0) net_speed = get_int_on(cls->cdo, "ConfiguredLanSpeed");
    if (net_speed <= 0) net_speed = 1000000;
    Property* cs = prop_on(object_, "CurrentNetSpeed");
    if (cs && cs->pk == PropKind::Int)
        std::memcpy(object_->props + cs->offset, &net_speed, 4);
    Property* cid = prop_on(object_, "ControllerId");
    if (cid && cid->pk == PropKind::Int) {
        int32_t zero = 0;
        std::memcpy(object_->props + cid->offset, &zero, 4);
    }
    set_object_on(controller, "Player", object_);
    controller_ = controller;

    // The two events the engine's local-player spawn calls on the controller.
    // InitInputSystem asserts PlayerInput == None and creates it; the camera is
    // spawned separately from it in this build (Engine.PlayerController.
    // SpawnPlayerCamera), and RestartPlayer needs it before SpawnDefaultPawnFor.
    if (!world_.event(controller_, "InitInputSystem"))
        return fail("PlayerController.InitInputSystem is missing");
    input_ = get_object_on(controller_, "PlayerInput");
    if (!input_) return fail("InitInputSystem did not create a PlayerInput");
    if (input_->name.none()) input_->name = names().make("PlayerInput");
    // The script's `new(self) PlayerInputClass` sets the C++ outer; the
    // script-visible Outer property is set here so PlayerInput.Outer (the
    // controller PlayerInput calls for MoveInputIgnored/HandleWalking) resolves.
    set_object_on(input_, "Outer", controller_);
    if (!world_.event(controller_, "SpawnPlayerCamera"))
        return fail("PlayerController.SpawnPlayerCamera is missing");
    camera_ = get_object_on(controller_, "PlayerCamera");
    if (!camera_) return fail("SpawnPlayerCamera did not create a PlayerCamera");

    world_.set_local_player(this);
    return true;
}

void LocalPlayer::set_axis(const char* axis, float value) {
    if (!input_ || !axis) return;
    for (const char* name : kAxes)
        if (!std::strcmp(axis, name)) {
            set_float_on(input_, name, value);
            return;
        }
}

float LocalPlayer::axis(const char* axis) const {
    if (!input_ || !axis) return 0.f;
    for (const char* name : kAxes)
        if (!std::strcmp(axis, name)) return get_float_on(input_, name);
    return 0.f;
}

LocalInputSample LocalPlayer::sample_input() const {
    LocalInputSample sample;
    for (size_t i = 0; i < sample.axes.size(); ++i) sample.axes[i] = axis(kAxes[i]);
    sample.context_down = context_down_;
    return sample;
}

ContextActionResult LocalPlayer::apply_input(const LocalInputSample& sample) {
    for (size_t i = 0; i < sample.axes.size(); ++i) set_axis(kAxes[i], sample.axes[i]);
    return set_context_button(sample.context_down);
}

void LocalPlayer::begin_frame() {
    if (!input_) return;
    for (const char* name : kFrameAxes) set_float_on(input_, name, 0.f);
}

ContextActionResult LocalPlayer::set_context_button(bool down) {
    ContextActionResult result;
    result.pressed = down;
    if (!world_.is_live(controller_)) return result;
    result.accepted = true;
    result.changed = down != context_down_;
    context_down_ = down;
    if (!result.changed || !down) return result;
    // World::event resolves the active PlayerController state. A successful
    // call can return early at a cooked property gate; never rescue it with Use
    // or direct Kismet activation.
    result.dispatched = true;
    result.script_ok = world_.event(controller_, "StartContextAction");
    Object* pawn = get_object_on(controller_, "Pawn");
    Object* context = get_object_on(pawn, "CurrentContextActor");
    Property* started = prop_on(context, "bContextActionStarted");
    result.context_started = started && started->pk == PropKind::Bool && context->props &&
                             bool_get(started, context->props + started->offset);
    return result;
}

void LocalPlayer::sync_camera() {
    if (!camera_ || !camera_->props || !controller_) return;
    Property* cc = prop_on(camera_, "CameraCache");
    if (!cc || cc->pk != PropKind::Struct || !cc->ref) return;
    Struct* cache = static_cast<Struct*>(cc->ref);
    Property* povp = cache->find_prop(names().make("POV"));
    if (!povp || povp->pk != PropKind::Struct || !povp->ref) return;
    Struct* pov = static_cast<Struct*>(povp->ref);
    uint8_t* base = camera_->props + cc->offset + povp->offset;
    Object* pawn = get_object_on(controller_, "Pawn");
    if (pawn) {
        Vec3 loc = world_.get_vec(pawn, "Location");
        loc.z += world_.get_float(pawn, "EyeHeight");
        if (Property* p = pov->find_prop(names().make("Location")))
            if (p->pk == PropKind::Struct) std::memcpy(base + p->offset, &loc, sizeof loc);
    }
    // The view rotates with the controller's control rotation (the engine's
    // camera modifiers would add the third-person offsets). ProjectInputToCamera-
    // Space zeroes pitch and roll, so only the yaw matters for movement.
    {
        Rot3 rot = world_.get_rot(controller_, "Rotation");
        rot.pitch = 0;
        rot.roll = 0;
        if (Property* p = pov->find_prop(names().make("Rotation")))
            if (p->pk == PropKind::Struct) std::memcpy(base + p->offset, &rot, sizeof rot);
    }
    if (Property* p = pov->find_prop(names().make("FOV"))) {
        if (p->pk == PropKind::Float) {
            float fov = get_float_on(camera_, "DefaultFOV");
            std::memcpy(base + p->offset, &fov, 4);
        }
    }
}

void LocalPlayer::tick(float dt) {
    if (!controller_) return;
    sync_camera();
    ++ticks_;
    world_.event(controller_, "PlayerTick", fill_dt, &dt);
}

}  // namespace amr
