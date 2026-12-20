#include "me_training.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "actor_collision.h"
#include "anim.h"
#include "animtree.h"
#include "me_sp01.h"
#include "natives_engine.h"
#include "particle_source.h"
#include "ue_math.h"

namespace amr {
namespace {

void remove_from_navigation(Vm& vm, Frame& frame, Object* pickup, uint8_t*) {
    vm.finish(frame);
    auto& w = *vm.world;
    // ADroppedPickup::RemoveFromNavigation (0x00fa2e90). A newer pickup
    // may already have taken over this navigation point.
    auto* point = w.get_object(pickup, "PickupCache");
    if (point && w.get_object(point, "InventoryCache") == pickup)
        w.set_object(point, "InventoryCache", nullptr);
}

void set_lighting_channels(Vm& vm, Frame& frame, Object* component, uint8_t*) {
    auto* channels = vm.world->prop_of(component, "LightingChannels");
    uint32_t mask = 0;
    if (!channels || channels->pk != PropKind::Struct || channels->size() != sizeof mask ||
        !component->props)
        vm.fail(&frame, "SetLightingChannels requires a primitive component");
    // SetupTemplate disables dynamic lighting on the partner's mesh. Evaluate
    // the argument first: it may read the component's previous channel mask.
    vm.get_struct(frame, &mask, sizeof mask);
    vm.finish(frame);
    std::memcpy(component->props + channels->offset, &mask, sizeof mask);
}

void tick_head_focus(Vm& vm, Frame& frame, Object* focus, uint8_t*) {
    vm.get_float(frame);
    vm.finish(frame);
    auto& w = *vm.world;
    // TdHeadFocusHandler.Tick (PC 0x1227930). Keep the scripted focus target
    // and local head angles in sync even for the teamless tutorial controller.
    w.set_bool(focus, "bHasBeenUpdatedThisFrame", false);
    auto* control = w.get_object(focus, "HeadControl");
    auto* pawn = w.get_object(focus, "AiPawn");
    if (!control || !w.get_bool(control, "bInitialized") || !w.is_live(pawn)) return;
    if (!w.get_bool(focus, "bIsActivated")) {
        w.set_rot(focus, "HeadOffset", {});
        return;
    }
    Vec3 point{};
    if (auto* actor = w.get_object(focus, "FocusActor"); actor && w.is_live(actor)) {
        auto at = w.get_vec(actor, "Location");
        auto offset = w.get_vec(focus, "ActorOffset");
        point = {at.x + offset.x, at.y + offset.y, at.z + offset.z};
    } else if (auto* player = w.get_object(focus, "FocusPlayer"); player && w.is_live(player)) {
        point = w.get_vec(player, "Location");
        point.z += w.get_float(player, "BaseEyeHeight");
    } else {
        return;
    }
    w.set_vec(focus, "PointOfInterest", point);
    for (const char* key : {"EyeControl", "LeftEyeControl", "RightEyeControl"})
        if (auto* eye = w.get_object(control, key)) w.set_vec(eye, "TargetLocation", point);

    // Use eye height for the head origin so this pre-pose tick does not build
    // a second skeletal pose. Initialize converts the template limits to UU.
    auto at = w.get_vec(pawn, "Location");
    at.z += w.get_float(pawn, "BaseEyeHeight");
    const auto facing = w.get_rot(pawn, "Rotation");
    const float dir[] = {point.x - at.x, point.y - at.y, point.z - at.z};
    int32_t aim[3];
    vector_to_rot(dir, aim);
    auto limit = [&](int32_t delta, const char* low, const char* high) {
        const auto min = apt::property(focus, low).as<int32_t>(PropKind::Int);
        const auto max = apt::property(focus, high).as<int32_t>(PropKind::Int);
        return std::clamp(int32_t(int16_t(delta)), min, max);
    };
    w.set_rot(focus, "HeadOffset", {
        limit(aim[0] - facing.pitch, "MinPitchLimit", "MaxPitchLimit"),
        limit(aim[1] - facing.yaw, "MinYawLimit", "MaxYawLimit"), 0});
}

void is_child_bone_of(Vm& vm, Frame& frame, Object* component, uint8_t* result) {
    const auto child = names().str(vm.get_name(frame));
    const auto parent = names().str(vm.get_name(frame));
    vm.finish(frame);
    // UTdSkeletalMeshComponent::IsChildBoneOf follows the reference
    // skeleton's parent indices. The same bone is not its own descendant.
    const auto* tree = animtree_runtime(*vm.world, component);
    const auto* mesh = tree ? tree->mesh() : nullptr;
    uint32_t found = 0;
    if (mesh) {
        const auto& bones = mesh->bones;
        for (int i = 0; i < int(bones.size()); ++i) {
            if (bones[i].name != child) continue;
            int current = i;
            while (current > 0) {
                const int next = bones[current].parent;
                if (next < 0 || next >= current) break;
                if (bones[next].name == parent) {
                    found = 1;
                    break;
                }
                current = next;
            }
            break;
        }
    }
    if (result) std::memcpy(result, &found, sizeof found);
}

Vec3 normalized(Vec3 value) {
    const float n2 = value.x * value.x + value.y * value.y + value.z * value.z;
    if (n2 < 1.e-8f) return {};
    const float scale = 1.f / detmath::sqrt(n2);
    return {value.x * scale, value.y * scale, value.z * scale};
}

}  // namespace

void tick_me_melee(World& w, Object* pawn) {
    if (!w.is_live(pawn)) return;
    const auto moves = apt::property(pawn, "Moves");
    auto* move = moves.element(w.get_byte(pawn, "MovementState")).object();
    if (!move || !w.prop_of(move, "bHitDetection")) return;
    auto* victim = w.get_object(move, "TargetPawn");
    // 0x1208a4b rechecks an empty target while approaching, even before
    // the hit window opens. Never switch away from a selected target.
    if (!victim && w.get_bool(move, "bTargeting")) {
        victim = me_melee_target(w, w.get_object(pawn, "Controller"),
                                 w.get_float(move, "TargetingMaxDistance"));
        if (victim) w.set_object(move, "TargetPawn", victim);
    }
    if (!w.get_bool(move, "bHitDetection") || !w.is_live(victim) || w.get_bool(victim, "bHidden")) return;
    // UTdMove_MeleeBase::tick, PC 0x1208a10. Rotate the trace
    // offset into world space, starting at the animated attack bone.
    auto* mesh = apt::property(pawn, "Mesh1p").object();
    auto* tree = mesh ? animtree_runtime(w, mesh) : nullptr;
    Vec3 point{};
    if (!tree || !tree->bone_transform(w.get_name(move, "HitDetectionBone"), 0, &point, nullptr))
        return;
    const auto r = w.get_rot(pawn, "Rotation");
    float x[3], y[3], z[3];
    rot_axes(r.pitch, r.yaw, r.roll, x, y, z);
    const auto offset = w.get_vec(move, "TraceOffset");
    point.x += x[0] * offset.x + y[0] * offset.y + z[0] * offset.z;
    point.y += x[1] * offset.x + y[1] * offset.y + z[1] * offset.z;
    point.z += x[2] * offset.x + y[2] * offset.y + z[2] * offset.z;
    const auto last = w.get_vec(move, "HitDetectionLastStart");
    w.set_vec(move, "HitDetectionStart", point);
    // 0x11f2eb0 constrains the recent bone displacement about the pawn's
    // forward axis before the ten-unit trace with the move's own extent.
    const Vec3 delta{point.x - last.x, point.y - last.y, point.z - last.z};
    auto dir = normalized(delta);
    constexpr float limit = 35.f * 0.01745329238474369f;
    if (dir.x * x[0] + dir.y * x[1] + dir.z * x[2] < limit) {
        const float dot = delta.x * x[0] + delta.y * x[1] + delta.z * x[2];
        const Vec3 side = normalized({delta.x - dot * x[0], delta.y - dot * x[1], delta.z - dot * x[2]});
        const float s = detmath::sin(limit);
        dir = normalized({x[0] + s * side.x, x[1] + s * side.y, x[2] + s * side.z});
    }
    const Vec3 end{point.x + 10.f * dir.x, point.y + 10.f * dir.y, point.z + 10.f * dir.z};
    CollisionHit hit;
    if (actor_trace(w, pawn, point, end, w.get_vec(move, "TraceExtent"), true, &hit) &&
        hit.actor == victim) {
        // The script checks the attack cone, distance and attack type,
        // builds the actual damage packet and closes its own hit window.
        w.call_with_object(move, names().make("TriggerDamage"), victim, "TriggerDamage");
    }
    w.set_vec(move, "HitDetectionLastStart", point);
}

void retain_me_training_assets(World& world) {
    // TdBotPawn.SetupTemplate loads these by string when the factory fires,
    // long after the tutorial packages released their export bytes.
    auto& lk = world.linker();
    auto* cls = lk.find_class("TdGame.AITemplate_Tutorial");
    if (!cls || !cls->cdo) return;
    std::vector<Object*> assets;
    const auto mesh = apt::property(cls->cdo, "SkeletalMesh").as<ScriptArray>(PropKind::Str);
    if (auto* skel = lk.find(str_get(mesh), "SkeletalMesh")) assets.push_back(skel);
    // Both the template and Kismet supply animation sets. Several actions
    // share one set, so keep each clip only once across all challenges.
    std::vector<Object*> retained_sets;
    auto retain_set = [&](Object* set) {
        if (!set || std::find(retained_sets.begin(), retained_sets.end(), set) != retained_sets.end())
            return;
        retained_sets.push_back(set);
        const auto sequences = apt::property(set, "Sequences");
        for (int j = 0; j < sequences.array().num; ++j)
            if (auto* seq = sequences.element(j).object()) assets.push_back(seq);
    };
    // TdPawn.UpdateAnimSets adds both the common set and the specific
    // weapon set. The first shot resolves StandFire from the latter.
    const auto weapon = apt::property(cls->cdo, "MainWeaponClass").as<ScriptArray>(PropKind::Str);
    if (auto* type = lk.find_class(str_get(weapon)); type && type->cdo) {
        for (auto* key : {"Mesh1p", "Mesh3p"}) {
            auto* component = apt::property(type->cdo, key).object();
            if (auto* skel = world.get_object(component, "SkeletalMesh")) assets.push_back(skel);
        }
        for (auto* key : {"AnimationSetCharacter1p", "AnimationSetFemale3p", "AnimationSetMale3p"})
            retain_set(apt::property(type->cdo, key).object());
        if (auto* pawn = lk.find_class("TdGame.TdTutorialPawn"); pawn && pawn->cdo) {
            const bool light = world.get_byte(type->cdo, "WeaponType") == 2;
            retain_set(apt::property(pawn->cdo, light ? "CommonArmedLight1p" : "CommonArmedHeavy1p").object());
            retain_set(apt::property(pawn->cdo, light ? "CommonArmedLight3p" : "CommonArmedHeavy3p").object());
        }
    }
    // AnimationSets is a fixed array of strings on AITemplate.
    const auto* sets = world.prop_of(cls->cdo, "AnimationSets");
    if (!sets || sets->pk != PropKind::Str || sets->elem_size != sizeof(ScriptArray))
        throw std::runtime_error("unexpected tutorial bot animation set layout");
    for (int i = 0; i < sets->array_dim; ++i) {
        ScriptArray path;
        std::memcpy(&path, cls->cdo->props + sets->offset + i * sets->elem_size, sizeof path);
        if (!path.data || path.num <= 1) continue;
        retain_set(lk.find(str_get(path), "AnimSet"));
    }
    // The front disarm replaces both of Faith's ordinary weapon sets
    // with the partner-specific first- and third-person clips.
    if (auto* action = lk.find_class("TdGame.SeqAct_TdAddAdditionalAnimSets")) {
        for (auto* op : lk.objects()) {
            if (!op || op->cls != action || !op->props) continue;
            const auto extra = apt::property(op, "AnimationSets");
            for (int j = 0; j < extra.array().num; ++j) retain_set(extra.element(j).object());
        }
    }
    animtree_retain_native_assets(lk, assets, "TdTutorial", true);
}

void update_me_training_opponent(World& world) {
    auto* game = world.get_object(world.world_info(), "Game");
    auto* ai = world.get_object(game, "AiTutorialController");
    if (!ai || !world.is_live(ai) || world.get_object(ai, "Team")) return;
    // At the end of a canned move ScriptActivated(false) restores
    // Team.Enemy. The tutorial actor has no Team and tracks Player
    // directly. Reacquire only when Kismet requests the next attack.
    if (world.get_bool(ai, "bAttackInitiated") && !world.get_bool(ai, "scriptingActivated") &&
        !world.get_object(ai, "Enemy")) {
        auto* player = world.get_object(ai, "Player");
        if (world.is_live(player))
            world.call_with_object(ai, names().make("SetEnemy"), player, "SetEnemy");
    }
    // TdAIController.Tick returns before PreSuperTick when Team is None.
    // IsFacingPlayer still uses EnemyDot to distinguish a hit from behind.
    // Use the ordinary combat-distance native, including its facing test.
    world.event(ai, "UpdateCombatDistances");
}

bool advance_me_training_root(World& w, Object* pawn, Object* node,
                              const AnimSequence& seq, float previous, float current) {
    // TriggerCannedAnim requests both root channels for the rear disarm.
    // The front disarm deliberately keeps both actors in place.
    if (w.get_byte(pawn, "MovementState") != 36 || !w.get_bool(pawn, "bIsUsingRootRotation") ||
        !w.get_bool(pawn, "bIsUsingRootMotion") || seq.tracks.empty()) return false;
    auto* slot = w.get_object(pawn, "CustomCannedNode3p");
    auto* tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
    if (!tree || tree->custom_sequence(slot) != node) return false;
    // The two bodies share an authored frame (+Z forward, -Y up). Keep
    // translation in that starting frame while the partner turns to face
    // the player. The slot's first root pose remains on the skeleton.
    const auto& root = seq.tracks.front();
    Vec3 a{}, b{};
    Quat qa{}, qb{};
    sample_track(root, previous, seq.length, false, &a, &qa, AnimBasis::PcRoot);
    sample_track(root, current, seq.length, false, &b, &qb, AnimBasis::PcRoot);
    auto yaw = [](Quat q) { return ue_round(detmath::atan2(-q.y, q.w) * (65536.f / 3.1415926535897932f)); };
    auto rotation = w.get_rot(pawn, "Rotation");
    const int start_yaw = yaw(qa);
    const float forward = b.z - a.z, right = b.x - a.x;
    if (forward != 0.f || right != 0.f || a.y != b.y) {
        const int base = rotation.yaw - start_yaw + (root.rot.empty() ? 0 : yaw(root.rot.front()));
        const float x = UeMath::get().cos_u(base), y = UeMath::get().sin_u(base);
        const Vec3 delta{x * forward - y * right, y * forward + x * right, a.y - b.y};
        // Actor.Move sweeps the active cylinder without resetting its base.
        w.event_parms(pawn, "Move", [&](Function* fn, uint8_t* args) {
            auto* p = fn->find_prop(names().make("Delta"));
            if (!p || p->pk != PropKind::Struct || p->size() != sizeof delta)
                throw VmError{"unexpected Actor.Move ABI"};
            std::memcpy(args + p->offset, &delta, sizeof delta);
        }, {}, true);
    }
    rotation.yaw = int16_t(rotation.yaw + yaw(qb) - start_yaw);
    w.set_rot(pawn, "Rotation", rotation);
    w.set_rot(pawn, "DesiredRotation", rotation);
    return true;
}

namespace {

constexpr uint8_t kWalking = 1;
constexpr uint8_t kAnimationPlayback = 74;

bool set_training_move(World& w, Object* pawn, uint8_t state) {
    return w.event_parms(pawn, "SetMove", [&](Function* fn, uint8_t* args) {
        auto* p = fn->find_prop(names().make("NewMove"));
        if (!p || p->pk != PropKind::Byte) throw VmError{"unexpected TdPawn.SetMove ABI"};
        args[p->offset] = state;
    }) && w.get_byte(pawn, "MovementState") == state;
}

bool place_animation_pawn(World& w, Object* action, Object* pawn) {
    // PC 012594A7 passes (bTest=false, bNoCheck=true, bAttachedMove=false).
    // The first SWAT take starts against the wall, before collision is disabled.
    if (w.get_bool(action, "bOverridePosition") &&
        !actor_animation_far_move(w, pawn, w.get_vec(action, "PawnLocation"))) return false;
    if (w.get_bool(action, "bOverrideRotation")) {
        const auto rotation = w.get_rot(action, "PawnRotation");
        w.set_rot(pawn, "Rotation", rotation);
        w.set_rot(pawn, "DesiredRotation", rotation);
    }
    return true;
}

bool configure_animation(World& w, Object* ai, Object* action, const char* event) {
    return w.event_parms(ai, event, [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            const auto param = p->name == names().make("OverrideAll") ? names().make("bForcePlay") : p->name;
            auto* source = action->cls->find_prop(param);
            if (!source) throw VmError{"missing bot animation argument " + names().str(param)};
            const auto* data = action->props + source->offset;
            if (p->pk == PropKind::Bool && source->pk == PropKind::Bool)
                bool_set(p, args + p->offset, bool_get(source, data));
            else if (p->pk == PropKind::Int && source->pk == PropKind::Byte) {
                const int32_t state = *data;
                std::memcpy(args + p->offset, &state, sizeof state);
            } else if (p->pk == source->pk && p->size() == source->size())
                std::memcpy(args + p->offset, data, p->size());
            else
                throw VmError{"unexpected bot animation argument " + names().str(param)};
        }
    });
}

void start_me_training_anim(World& w, Object* action, Object* pawn) {
    w.set_bool(action, "bStartedAnimation", false);
    w.set_bool(action, "bStoppedAnimation", true);
    auto* ai = w.get_object(pawn, "Controller");
    if (!w.is_live(ai) || w.get_object(ai, "myPawn") != pawn) return;
    if (w.get_byte(pawn, "MovementState") == kAnimationPlayback &&
        !set_training_move(w, pawn, kWalking)) return;
    if (!place_animation_pawn(w, action, pawn)) return;
    // SetAnimationProperties configures TdMove_AnimationPlayback from
    // the authored action. SetMove then plays the actual custom slot and
    // the animation end event returns the pawn to walking.
    if (!configure_animation(w, ai, action, "SetAnimationProperties")) return;
    if (!set_training_move(w, pawn, kAnimationPlayback)) return;
    w.set_bool(action, "bStartedAnimation", true);
    w.set_bool(action, "bStoppedAnimation", false);
}

MeActionAnim update_me_training_anim(World& w, Object* action, bool stop) {
    auto* game = w.get_object(w.world_info(), "Game");
    auto* ai = w.get_object(game, "AiTutorialController");
    auto* pawn = w.get_object(ai, "myPawn");
    auto* slot = w.get_object(pawn, "CustomCannedNode3p");
    auto* tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
    auto* seq = tree ? tree->custom_sequence(slot) : nullptr;
    bool complete = false;
    if (w.is_live(pawn) && seq && w.get_bool(action, "bStartedAnimation") &&
        tree->played_animation(slot) == w.get_name(action, "AnimationName")) {
        if (w.get_byte(pawn, "MovementState") == kAnimationPlayback) {
            if (!stop && w.get_bool(seq, "bPlaying")) return MeActionAnim::Playing;
            set_training_move(w, pawn, kWalking);
        }
        complete = !stop && !w.get_bool(seq, "bPlaying") &&
                   tree->normalized_position(seq) >= 1.f - 1.e-4f;
    }
    w.set_bool(action, "bStartedAnimation", false);
    w.set_bool(action, "bStoppedAnimation", true);
    return complete ? MeActionAnim::Finished : MeActionAnim::Aborted;
}

void bot_animation_collision(World& w, Object* pawn, bool enabled) {
    // 012595B9 / 01259836. Keep bCollideActors so the pawn can still
    // receive touches while the authored action owns its movement.
    w.set_bool(pawn, "bCollideWorld", enabled);
    w.set_bool(pawn, "bBlockActors", enabled);
    w.set_bool(pawn, "bIgnoreEncroachers", true);
    actor_refresh_collision_components(pawn);
    w.event(pawn, "CollisionChanged");
    actor_set_physics(w, pawn, enabled ? 1 : 4);
}

bool in_playback(World& w, Object* ai) {
    const auto* frame = ai ? w.vm().current_state_frame(ai) : nullptr;
    return frame && frame->state && frame->state->name == names().make("AnimationPlayback");
}

bool start_patrol_animation(World& w, Object* action, Object* pawn) {
    auto* ai = w.get_object(pawn, "myController");
    if (!w.is_live(ai) || w.get_object(ai, "myPawn") != pawn) return false;
    auto* mesh = w.get_object(pawn, "Mesh");
    auto* sets = w.prop_of(mesh, "AnimSets");
    if (!sets || sets->pk != PropKind::Array || !prop_inner(sets) ||
        prop_element_stride(prop_inner(sets)) != sizeof(Object*)) return false;
    auto& list = *reinterpret_cast<ScriptArray*>(mesh->props + sets->offset);
    const auto extra = apt::property(action, "AdditionalAnimSets");
    for (int i = 0, n = extra.array().num; i < n; ++i) {
        auto* set = extra.element(i).object();
        if (!set || (list.num && static_cast<Object**>(list.data)[list.num - 1] == set)) continue;
        const int idx = list.num;
        array_resize(list, idx + 1, sizeof(Object*));
        static_cast<Object**>(list.data)[idx] = set;
    }
    if (!place_animation_pawn(w, action, pawn)) return false;
    if (w.get_bool(action, "bDisableCollision")) bot_animation_collision(w, pawn, false);
    // OnStartCustomAnimation enters the controller state. Its script
    // decides whether to interrupt another action and when to leave move 74.
    if (configure_animation(w, ai, action, "OnStartCustomAnimation")) return true;
    if (w.get_bool(action, "bDisableCollision")) bot_animation_collision(w, pawn, true);
    return false;
}
}  // namespace

void start_me_action_anim(World& w, Object* action, const std::vector<Object*>& targets) {
    bool found = false;
    for (auto* pawn : targets) {
        if (!w.is_live(pawn) || !apt::is_a(pawn, "TdBotPawn")) continue;
        if (apt::is_a(pawn, "TdBotPawn_Tutorial")) {
            start_me_training_anim(w, action, pawn);
            return;
        }
        found |= start_patrol_animation(w, action, pawn);
    }
    w.set_bool(action, "bStartedAnimation", found);
    w.set_bool(action, "bStoppedAnimation", !found);
}

MeActionAnim update_me_action_anim(World& w, Object* action, bool stop) {
    if (auto* controller = w.get_object(w.get_object(w.world_info(), "Game"), "AiTutorialController");
        controller && apt::is_a(controller, "TdAI_Tutorial"))
        return update_me_training_anim(w, action, stop);
    const auto targets = apt::property(action, "Targets");
    const int count = targets.array().num;
    if (!w.get_bool(action, "bStartedAnimation")) {
        w.set_bool(action, "bStoppedAnimation", false);
        return MeActionAnim::Aborted;
    }
    bool interrupted = stop || !count;
    bool active = false;
    for (int i = 0; i < count; ++i) {
        auto* pawn = targets.element(i).object();
        auto* ai = w.is_live(pawn) ? w.get_object(pawn, "myController") : nullptr;
        if (!w.is_live(ai) || w.get_object(ai, "myPawn") != pawn) {
            interrupted = true;
            continue;
        }
        if (in_playback(w, ai)) {
            if (stop) w.event(ai, "OnStopCustomAnimation");
            else active = true;
        }
        interrupted |= w.get_bool(ai, "bAnimationPlaybackInterrupted");
    }
    if (active) return MeActionAnim::Playing;
    // Explicit Stop takes the alternate terminal branch at 012598F5.
    if (!stop && w.get_bool(action, "bDisableCollision")) {
        for (int i = 0; i < count; ++i) {
            auto* pawn = targets.element(i).object();
            if (w.is_live(pawn) && apt::is_a(pawn, "TdBotPawn")) bot_animation_collision(w, pawn, true);
        }
    }
    w.set_bool(action, "bStartedAnimation", false);
    w.set_bool(action, "bStoppedAnimation", false);
    return interrupted ? MeActionAnim::Aborted : MeActionAnim::Finished;
}

void register_me_training_natives(Vm& vm) {
    sp01::register_bot_natives(vm);
    if (!vm.register_native("Engine.DroppedPickup.RemoveFromNavigation", remove_from_navigation) ||
        !vm.register_native("Engine.PrimitiveComponent.SetLightingChannels", set_lighting_channels) ||
        !vm.register_native("TdGame.TdSkeletalMeshComponent.IsChildBoneOf", is_child_bone_of) ||
        !vm.register_native("TdGame.TdHeadFocusHandler.Tick", tick_head_focus))
        throw std::runtime_error("missing SP00 training native declaration");
}
}  // namespace amr
