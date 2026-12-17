#include "me_sp01.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>
#include <utility>

#include "actor_collision.h"
#include "animtree.h"
#include "audio_runtime.h"
#include "kismet.h"
#include "me_placement.h"
#include "natives_engine.h"
#include "props.h"

namespace amr::sp01 {
namespace {
// PC startup bindings from me_world.cpp are private to its SP00 loader.
// Keep the same wrappers here until the two loaders share a registration API.
void from_rotator(Vm& vm, Frame& f, Object*, uint8_t* result) {
    Rot3 angles{};
    vm.get_struct(f, &angles, sizeof angles);
    vm.finish(f);
    // PC 0x01147d10 constructs a rotation matrix, then an XYZW quaternion.
    static_assert(sizeof(Quat) == 16);
    const Quat value = quat_from_rot(angles);
    if (result) std::memcpy(result, &value, sizeof value);
}

void online_subsystem(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    if (!vm.world) vm.fail(&f, "missing game world for online subsystem query");
    auto* engine = vm.world->game_engine();
    auto* value = vm.world->get_object(engine, "OnlineSubsystem");
    if (result) std::memcpy(result, &value, sizeof value);
}

void physx_enhanced(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // 0x00eedf10 returns the hardware PhysX flag. Our CPU collision provider
    // does not implement the optional accelerated PC effects backend.
    const uint32_t available = 0;
    if (result) std::memcpy(result, &available, sizeof available);
}

MeNativeState& state(Vm& vm, Frame& f) {
    if (!vm.me_state) vm.fail(&f, "no active PC session");
    return *vm.me_state;
}

// The PC wrappers at 0x01198690/0x01198700 store/load the same pointer
// (0x020553d0). Keep the script-selected service local to its owning VM.
void set_ts(Vm& vm, Frame& f, Object*, uint8_t*) {
    auto* system = vm.get_object(f);
    vm.finish(f);
    state(vm, f).ts_system = system;
}

void get_ts(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    auto* system = state(vm, f).ts_system;
    if (result) std::memcpy(result, &system, sizeof system);
}

template<bool MeNativeState::Tilt::*option>
void tilt_option(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool requested = vm.get_bool(f);
    vm.finish(f);
    state(vm, f).tilt[self].*option = requested;
}

void tilt_active(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    // The current input path supplies SceCtrl axes, not SceMotion samples.
    const uint32_t active = 0;
    if (result) std::memcpy(result, &active, sizeof active);
}

void activate_tilt(Vm& vm, Frame& f, Object*, uint8_t*) {
    const bool enabled = vm.get_bool(f);
    vm.finish(f);
    if (enabled) vm.fail(&f, "tilt activation requested without a motion provider");
}

void check_view_target(Vm& vm, Frame& f, Object* self, uint8_t*) {
    uint8_t scratch[512]{};
    Property* ref = nullptr;
    auto* value = vm.get_ref(f, scratch, &ref);
    vm.finish(f);
    auto* type = ref && ref->pk == PropKind::Struct ? prop_struct_type(ref) : nullptr;
    auto* target = type ? type->find_prop(names().make("Target")) : nullptr;
    if (!value || !target || target->pk != PropKind::Object || !vm.world)
        vm.fail(&f, "expected Camera.TViewTarget by reference");
    auto& world = *vm.world;
    auto* controller = world.get_object(self, "PCOwner");
    Object* actor = nullptr;
    std::memcpy(&actor, value + target->offset, sizeof actor);
    // Same offline fallback as PlayerController.GetViewTarget. During the
    // first camera update the owner has not yet possessed a pawn.
    if (!world.is_live(actor)) {
        auto* pawn = world.get_object(controller, "Pawn");
        actor = world.is_live(pawn) ? pawn : controller;
        if (!world.is_live(actor)) vm.fail(&f, "no live camera owner or target");
        std::memcpy(value + target->offset, &actor, sizeof actor);
    }
    auto* current = world.prop_of(self, "ViewTarget");
    if (current && self->props && value == self->props + current->offset)
        world.set_object(controller, "ViewTarget", actor);
}

void set_audio_group_volume(Vm& vm, Frame& f, Object*, uint8_t*) {
    const auto group = vm.get_name(f);
    const float gain = vm.get_float(f);
    vm.finish(f);
    // PC 0x00fa2e30 forwards the group and gain to the current audio device.
    // Updating mixer settings does not make an unconfigured backend ready.
    if (auto* audio = audio_instance(vm)) audio->set_group_volume(names().str(group), gain);
}

void stop_sounds(Vm& vm, Frame& f, Object*, uint8_t*) {
    const float fade = vm.get_float(f);
    const auto group = vm.get_name(f);
    vm.finish(f);
    if (auto* audio = audio_instance(vm)) audio->stop_group(group, fade);
}

void set_near_clip(Vm& vm, Frame& f, Object*, uint8_t*) {
    const float value = vm.get_float(f);
    vm.finish(f);
    state(vm, f).near_clip = value;
}

void modified_post(Vm& vm, Frame& f, Object* info, uint8_t* result) {
    vm.finish(f);
    if (!result) return;
    auto* base = vm.world->prop_of(info, "DefaultPostProcessSettings");
    auto* pc = vm.world->prop_of(info, "DefaultPostProcessSettingsModifierPC");
    auto* settings = prop_struct_type(base);
    auto* modifier = prop_struct_type(pc);
    if (!settings || !modifier) vm.fail(&f, "missing PC post-process settings");
    const auto* src = info->props + base->offset;
    const auto* changes = info->props + pc->offset;
    struct_copy(settings, result, src);
    // GOG 0x00c0f820: offsets are additive; the 16 RGB slopes have
    // identity 1 rather than 0. Never accumulate changes on WorldInfo.
    auto add = [](uint8_t* dst, const uint8_t* delta, int count, float identity) {
        for (int i = 0; i < count; ++i) {
            float a, b;
            std::memcpy(&a, dst + i*4, 4);
            std::memcpy(&b, delta + i*4, 4);
            a = a + b - identity;
            std::memcpy(dst + i*4, &a, 4);
        }
    };
    for (auto* p : modifier->all_props) {
        auto* target = settings->find_prop(p->name);
        if (!target || target->pk != p->pk || target->size() != p->size())
            vm.fail(&f, "invalid PC post-process modifier: " + names().str(p->name));
        auto* dst = result + target->offset;
        const auto* delta = changes + p->offset;
        if (p->name == names().make("Curves")) {
            auto* curve = prop_struct_type(p);
            if (!curve || curve != prop_struct_type(target)) vm.fail(&f, "incompatible curve types");
            for (const char* name : {"Ms", "Bs"}) {
                auto* part = curve->find_prop(names().make(name));
                if (!part || part->size() < 16 * 12) vm.fail(&f, "invalid PC color curves");
                add(dst + part->offset, delta + part->offset, 16*3, name[0] == 'M' ? 1.f : 0.f);
            }
        } else if (p->pk == PropKind::Float || (p->pk == PropKind::Struct && p->size() == 12)) {
            add(dst, delta, p->size()/4, 0.f);
        } else {
            vm.fail(&f, "unknown PC post-process modifier type");
        }
    }
}

void set_sound_mode(Vm& vm, Frame& f, Object*, uint8_t*) {
    const uint8_t mode = vm.get_byte(f);
    const float fade = vm.get_float(f);
    vm.finish(f);
    // 0x011c2980 does not create a device when sound is disabled.
    auto* audio = audio_instance(vm);
    if (!audio || !audio->ready()) return;
    auto& w = *vm.world;
    Object* device = audio->device_object();
    if (!device && !w.event_parms(w.game_engine(), "GetAudioDevice", {},
            [&](Function* fn, const uint8_t* args) {
                std::memcpy(&device, args + fn->return_prop->offset, sizeof device);
            }, true)) vm.fail(&f, "cannot resolve active audio device");
    if (!device) vm.fail(&f, "missing active audio device");
    if (w.get_byte(device, "CurrentMode") == mode) return;
    // The PC device stores absolute double-precision fade endpoints.
    const double start = w.time(), end = start + fade;
    auto* a = w.prop_of(device, "SoundModeStartTime");
    auto* b = w.prop_of(device, "SoundModeEndTime");
    if (!a || !b || a->size() != sizeof start || b->size() != sizeof end)
        vm.fail(&f, "unexpected PC sound mode clock");
    std::memcpy(device->props + a->offset, &start, sizeof start);
    std::memcpy(device->props + b->offset, &end, sizeof end);
    w.set_byte(device, "CurrentMode", mode);
}

void register_pc_startup(Vm& vm) {
    const struct { const char* path; NativeFn fn; } entries[] = {
        {"Core.Object.QuatFromRotator", from_rotator},
        {"Engine.Camera.CheckViewTarget", check_view_target},
        {"Engine.GameInfo.IsPhysXEnhanced", physx_enhanced},
        {"Engine.WorldInfo.GetModifiedPostProcessSettings", modified_post},
        {"TdGame.TdPlayerController.SetNearClippingPlane", set_near_clip},
        {"Engine.PlayerController.SetAudioGroupVolume", set_audio_group_volume},
        {"TdGame.TdPlayerController.SetSoundModeNative", set_sound_mode},
        {"TdGame.TdPlayerController.StopSounds", stop_sounds},
        {"Engine.GameEngine.GetOnlineSubsystem", online_subsystem},
        {"Tp.TpSystemBase.Get", online_subsystem},
        {"Ts.TsSystem.GetTsSystem", get_ts},
        {"Ts.TsSystem.SetTsSystem", set_ts},
    };
    for (const auto& entry : entries)
        if (!vm.register_native(entry.path, entry.fn))
            throw std::runtime_error(std::string("missing PC declaration: ") + entry.path);
    // Both classes register the same five PC wrappers (0x00ade710..950).
    using Tilt = MeNativeState::Tilt;
    for (const std::string owner : {"Engine.PlayerController.", "TdGame.TdPlayerController."}) {
        if (!vm.register_native(owner + "SetOnlyUseControllerTiltInput", tilt_option<&Tilt::only>) ||
            !vm.register_native(owner + "SetUseTiltForwardAndBack", tilt_option<&Tilt::forward_back>) ||
            !vm.register_native(owner + "SetControllerTiltDesiredIfAvailable", tilt_option<&Tilt::desired>) ||
            !vm.register_native(owner + "SetControllerTiltActive", activate_tilt) ||
            !vm.register_native(owner + "IsControllerTiltActive", tilt_active))
            throw std::runtime_error("incomplete PC tilt input bindings for " + owner);
    }
}
}  // namespace

Levels parse_levels(std::istream& stream) {
    Levels levels;
    std::set<std::string> seen;
    for (std::string s; stream >> s;) {
        if (s.size() <= 5 || s.compare(0, 5, "Edge_") || s.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos ||
            !seen.insert(NameTable::lower(s)).second)
            throw std::runtime_error("invalid or duplicate Edge level: " + s);
        levels.push_back(s);
    }
    if (stream.bad() || !stream.eof() || levels.empty() || levels.front() != "Edge_p")
        throw std::runtime_error("expected persistent-first Edge manifest");
    return levels;
}

Levels read_levels(const std::string& file) {
    std::ifstream stream(file);
    if (!stream) throw std::runtime_error("cannot read " + file);
    return parse_levels(stream);
}

Levels packages(const Levels& levels) {
    Levels names{"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"};
    names.insert(names.end(), levels.begin(), levels.end());
    return names;
}

void boot(MeRuntime& rt, const std::string& data, const std::string& plain,
          const Levels& levels, const std::string& language) {
    std::string why;
    auto& lk = rt.linker;
    if (!lk.packages().empty() || levels.empty() || levels.front() != "Edge_p")
        throw std::logic_error("expected fresh Edge runtime");
    if (!load_pc_config(data + "/game", language, &rt.config, &why)) throw std::runtime_error(why);
    for (const auto& name : packages(levels)) {
        auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p || !p->summary().is_me()) throw std::runtime_error(name + ": expected v536/43 " + why);
        lk.add_package(std::move(p));
    }
    const bool linked = lk.link();
    const auto& s = lk.stats();
    if (!lk.errors().empty()) throw std::runtime_error(lk.errors().front());
    if (!linked || lk.profile() != GameProfile::MirrorsEdge || s.imports_unresolved ||
        s.fields_failed || s.scripts_failed || s.scripts_ok != s.scripts)
        throw std::runtime_error("incomplete Edge link");
    auto& st = rt.instances;
    const bool built = instantiate_all(lk, &st, [&] { rt.applied = apply_config(lk, rt.config, rt.config); });
    if (!st.errors.empty()) throw std::runtime_error(st.errors.front());
    if (!built || st.failures || st.cdos != s.classes || st.tags_failed || st.size_mismatch ||
        st.unknown_props || st.bad_array_index || st.unsupported_props || st.enum_value_missing ||
        rt.applied.import_failed || rt.applied.objects_missing)
        throw std::runtime_error("incomplete Edge instances/config");
    for (const auto& p : lk.packages()) {
        if (!p->io_error().empty()) throw std::runtime_error(p->io_error());
        p->release_bodies();
    }
    rt.vm = std::make_unique<Vm>(lk);
    rt.vm->register_core_natives();
}

namespace {
ScriptArray array(Object* obj, const char* field, PropKind kind) {
    auto* p = obj && obj->cls ? obj->cls->find_prop(names().make(field)) : nullptr;
    if (!p || !obj->props || p->pk != kind || p->elem_size != sizeof(ScriptArray) ||
        (kind == PropKind::Array && prop_element_stride(prop_inner(p)) != sizeof(Object*)))
        throw std::runtime_error(std::string("bad Edge field: ") + field);
    ScriptArray value;
    std::memcpy(&value, obj->props + p->offset, sizeof value);
    return value;
}
}  // namespace

Object* checkpoint(World& world, const std::string& name) {
    if (name.empty()) return nullptr;
    auto* cls = world.linker().find_class("TdGame.TdCheckpoint");
    const auto key = NameTable::lower(name);
    for (auto* actor : world.actors()) {
        if (actor && actor->is_a(cls) &&
            NameTable::lower(str_get(array(actor, "CheckpointName", PropKind::Str))) == key)
            return actor;
    }
    return nullptr;
}

namespace {
void get_client(Vm& vm, Frame& f, Object*, uint8_t* result) {
    vm.finish(f);
    auto* client = static_cast<StoryState&>(state(vm, f)).client;
    if (result) std::memcpy(result, &client, sizeof client);
}

// 00ad35b0: a store tag and optional LocalPlayer. The map store is
// global (DefaultEngine.ini GlobalDataStoreClasses), not player-local.
void find_store(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    const auto tag = vm.get_name(f);
    vm.get_object(f);
    vm.finish(f);
    auto& story = static_cast<StoryState&>(state(vm, f));
    Object* store = self == story.client && tag == vm.world->get_name(story.data, "Tag")
                        ? story.data : nullptr;
    if (result) std::memcpy(result, &store, sizeof store);
}

// 41238: 011a0ea0 -> 012a4a90. Empty FString yields None, otherwise
// return the first world checkpoint matching ActiveCheckpoint (_wcsicmp).
void find_current(Vm& vm, Frame& f, Object* self, uint8_t* result) {
    vm.finish(f);
    auto* found = checkpoint(*vm.world, str_get(array(self, "ActiveCheckpoint", PropKind::Str)));
    if (result) std::memcpy(result, &found, sizeof found);
}

// 00d19f40 -> 00d18f20. ShutDown disables cloth on components that never
// acquired a PhysX cloth object. Enabling it would require a real solver.
void set_cloth(Vm& vm, Frame& f, Object* self, uint8_t*) {
    const bool enable = vm.get_bool(f);
    vm.finish(f);
    if (enable) vm.fail(&f, "cloth simulation requires a PhysX cloth provider");
    vm.world->set_bool(self, "bEnableClothSimulation", false);
}
}  // namespace

Levels restore_levels(World& world, Object* start) {
    auto* wi = world.world_info();
    if (!wi || !start || !wi->package || start->package != wi->package)
        throw std::runtime_error("expected a persistent checkpoint");
    const auto refs = array(start, "StreamingLevels", PropKind::Array);
    std::set<Object*> wanted;
    for (int i = 0; i < refs.num; ++i) {
        auto* level = static_cast<Object**>(refs.data)[i];
        if (!level || !wanted.insert(level).second) throw std::runtime_error("invalid checkpoint level");
    }
    Levels levels{wi->package->name()};
    const auto all = array(wi, "StreamingLevels", PropKind::Array);
    for (int i = 0; i < all.num; ++i) {
        auto* level = static_cast<Object**>(all.data)[i];
        if (wanted.erase(level)) levels.push_back(names().str(world.get_name(level, "PackageName")));
    }
    if (!wanted.empty()) throw std::runtime_error("checkpoint descriptor not in WorldInfo");
    return levels;
}

Session::Session(MeRuntime& runtime)
    : scene(runtime), runtime_(runtime), previous_extent_(retail_extent_enabled()) {}

Session::~Session() {
    if (scene.world.kismet()) scene.world.kismet()->set_action_observer({});
    if (hud_)
        if (auto* audio = audio_instance(*runtime_.vm)) audio->set_voice_observer({});
    player_.reset();
    streaming.reset();
    set_retail_extent(previous_extent_);
    if (runtime_.vm->me_state == &state_) runtime_.vm->me_state = nullptr;
}

void Session::load_collision(const std::string& level, const std::string& directory) {
    auto& lk = runtime_.linker;
    LevelCollisionIdentity id;
    std::string why;
    if (!level_collision_identity(lk, level, "", &id, &why, &hashes_, 3))
        throw std::runtime_error(level + ": " + why);
    auto load = [&](LevelCollisionWorld& target, const char* suffix) {
        auto image = std::make_unique<CollisionGeometry>();
        const auto file = directory + "/" + level + suffix;
        if (!image->load_level_cooked(file, lk, id.key, id.sources, &why, 3) ||
            !target.adopt(level, std::move(image))) throw std::runtime_error(file + ": " + why);
    };
    load(scene.collision, ".alc");
    if (level == "Edge_Pt1" || level == "Edge_Pt1-Pt2_Slc" || level == "Edge_Pt2") {
        me_volume_key(id.key);
        load(scene.volumes, ".volumes.alc");
    }
}

void Session::prepare(const Levels& levels, const std::string& root) {
    auto& w = scene.world;
    auto& vm = *runtime_.vm;
    auto& lk = runtime_.linker;
    if (collision_world() || streaming_instance()) throw std::logic_error("active world");
    root_ = root;
    set_retail_extent(true);  // one-based SeqAct_Switch indices, not legacy replay slots
    std::string why;
    instance_me_meshes(w);
    if (!w.adopt_levels(levels, &why)) throw std::runtime_error(why);
    if (restore_levels(w, checkpoint(w, "Edge_Start")) != levels)
        throw std::runtime_error("manifest disagrees with Edge_Start");
    for (const auto& level : levels) load_collision(level, root + "/zone0");
    w.capture_volume_model_bounds(w.actors());
#ifdef __vita__
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
#else
    w.configure_touch_broadphase(TouchBroadphaseMode::Check);
#endif
    animtree_preload(lk);
    input_ = MeParkourInput(lk);
    // Keep the root tracks before releasing package bytes, but not the
    // zipline and beam pointers that the first input tick caches from Pt1.
    pt2_input_ = std::make_unique<MeParkourInput>(input_);
    const auto failures = take_native_export_errors();
    if (!failures.empty()) throw std::runtime_error(failures.front());
    actor_collision_reset();
    actor_collision_bind(lk);
    set_collision_world(&scene.collision);
    w.register_natives();
    register_engine_actor_natives(vm, w);
    register_anim_natives(vm, w);
    register_kismet_natives(vm, w);
    register_pc_startup(vm);
    register_me_player_natives(vm);
    register_me_parkour_natives(w, vm);
    vm.me_state = &state_;
    streaming = register_streaming(vm, w, [root](const std::string& name, std::string* error) {
        return Package::load_file(root + "/plain/" + name + ".upk", Package::Mode::kStream, error);
    }, false);
    streaming->set_stock_kismet_actions(true);
    register_audio_natives(vm, w);
    if (!vm.register_native("Engine.UIInteraction.GetDataStoreClient", get_client) ||
        !vm.register_native("Engine.DataStoreClient.FindDataStore", find_store) ||
        !vm.register_native("TdGame.TdCheckpointManager.FindCurrentCheckpoint", find_current) ||
        !vm.register_native("Engine.SkeletalMeshComponent.SetEnableClothSimulation", set_cloth))
        throw std::runtime_error("missing SP01 native declaration");
    if (!streaming->initialize(levels, &why)) throw std::runtime_error(why);
    for (const auto& pkg : lk.packages()) pkg->release_bytes();
    streaming->set_event_sink([this](const StreamingEvent& change) { stream_changed(change); });
    w.kismet()->set_action_observer([this](Object* op, int pin) {
        if (op->package == scene.world.world_info()->package) {
            if (op->cls->name == names().make("SeqAct_MultiLevelStreaming") ||
                op->cls->name == names().make("SeqAct_DisableLoadFromLastCheckpoint") ||
                op->cls->name == names().make("SeqAct_TdCheckpoint"))
                actions.emplace_back(op->export_index + 1, pin);
            if (op->cls->name == names().make("SeqAct_TdCheckpoint")) {
                auto targets = scene.world.kismet()->linked_object_values(op, "Checkpoint");
                if (targets.size() != 1 || !targets.front()) throw std::runtime_error("invalid checkpoint link");
                select_checkpoint(targets.front());
            }
        }
        tutorial_action(op, pin);
        if (action_observer_) action_observer_(op, pin);
    });
}

void Session::stream_changed(const StreamingEvent& change) {
    changes.push_back(change);
    const auto& name = change.package;
    if (!change.loaded) {
        scene.collision.drop(name);
        scene.volumes.drop(name);
        return;
    }
    if (scene.collision.level(name)) return;  // visibility change
    auto& w = scene.world;
    instance_me_meshes(w);
    load_collision(name, root_ + "/zone2");
    w.capture_volume_model_bounds(w.actors());
    for (const auto& pkg : w.linker().packages())
        if (pkg && pkg->name() == name) pkg->release_bytes();
}

std::string Session::active_checkpoint() const {
    return str_get(array(state_.manager, "ActiveCheckpoint", PropKind::Str));
}

void Session::select_checkpoint(Object* start) {
    auto& w = scene.world;
    if (!start || !start->is_a(w.linker().find_class("TdGame.TdCheckpoint")) ||
        start->package != w.world_info()->package) throw std::runtime_error("invalid story checkpoint");
    auto set = [&](const char* name, const std::string& value) {
        auto* p = w.prop_of(state_.manager, name);
        if (!p || p->pk != PropKind::Str) throw std::runtime_error(name);
        str_set(*reinterpret_cast<ScriptArray*>(state_.manager->props + p->offset), value);
    };
    set("ActiveMap", start->package->name());
    set("ActiveCheckpoint", str_get(array(start, "CheckpointName", PropKind::Str)));
    auto* weight = w.prop_of(start, "CheckpointWeight");
    auto* active = w.prop_of(state_.manager, "ActiveCheckpointWeight");
    if (!weight || !active || weight->pk != PropKind::Int || active->pk != PropKind::Int)
        throw std::runtime_error("invalid checkpoint weight fields");
    std::memcpy(state_.manager->props + active->offset, start->props + weight->offset, sizeof(int32_t));
    if (checkpoint_observer_) checkpoint_observer_(active_checkpoint());
}

namespace {
uint32_t hud_milliseconds(double seconds) {
    if (!(seconds > 0) || seconds > UINT32_MAX / 1000.) return 0;
    return uint32_t(std::max(1., std::round(seconds * 1000.)));
}
}  // namespace

void Session::tutorial_action(Object* op, int input) {
    if (!hud_ || !op || op->cls != tutorial_messages_ || !op->props) return;
    auto* p = scene.world.prop_of(op, "TutorialMessage");
    if (!p || p->pk != PropKind::Str) return;
    const auto key = str_get(*reinterpret_cast<const ScriptArray*>(op->props + p->offset));
    if (input != 0 || key.empty()) hud_->clear_prompt();
    else if (hud_->state().prompt.empty() || scene.world.get_bool(op, "bReplaceCurrentMessage"))
        hud_->prompt(key, hud_milliseconds(scene.world.get_float(op, "Duration")));
}

MeHud& Session::enable_hud(MeHudLanguage language) {
    auto* audio = audio_instance(*runtime_.vm);
    auto* messages = runtime_.linker.find_class("TdGame.SeqAct_TdTutorialMessage");
    if (!audio || !messages || !scene.world.kismet() || hud_ || player_)
        throw std::logic_error("HUD requires a prepared Edge story before login");
    hud_ = std::make_unique<MeHud>(runtime_.config, language);
    tutorial_messages_ = messages;
    auto* client = runtime_.linker.find_class("TdGame.TdGameUISceneClient");
    auto* message = runtime_.linker.find_class("TdGame.TdUIScene_TutorialHUDMessage");
    if (!client || !message) throw std::runtime_error("missing tutorial HUD classes");
    state_.scene_client = runtime_.vm->new_object(client, scene.world.game_engine(), names().make("SceneClient"));
    state_.tutorial_message = runtime_.vm->new_object(message, state_.scene_client, names().make("TutorialMessage"));
    scene.world.set_object(state_.tutorial_message, "SceneClient", state_.scene_client);
    state_.hud = hud_.get();
    hud_->enter_game();
    hud_->set_resume_only(true);
    audio->set_voice_observer([this](const AudioMixer::Event& e) {
        using Kind = AudioMixer::Event::Kind;
        if (e.kind == Kind::Start) {
            // SP01 voices live in several A_VO banks rather than the single
            // SP00 package prefix. MeHud::voice rejects rows without captions.
            if (e.wave.compare(0, 4, "A_VO") != 0) return;
            if (hud_->voice(e.wave.substr(e.wave.find_last_of('.') + 1), hud_milliseconds(e.duration))) {
                caption_instance_ = e.instance;
                caption_leaf_ = e.leaf;
            }
        } else if (e.instance == caption_instance_ && (e.leaf < 0 || e.leaf == caption_leaf_)) {
            hud_->stop_subtitles();
            caption_instance_ = 0;
        }
    });
    return *hud_;
}

MeHudAction Session::press_hud(MeHudKey key) {
    if (!hud_ || !player_) throw std::logic_error("no active Edge HUD");
    return hud_->press(key);
}

GameStartup Session::start() {
    if (!streaming || player_) throw std::logic_error("expected a prepared Edge world");
    auto& w = scene.world;
    auto make = [&](const char* type, Object* owner) {
        auto* cls = w.linker().find_class(type);
        if (!cls) throw std::runtime_error(type);
        auto* object = runtime_.vm->new_object(cls, owner, cls->name);
        if (!object) throw std::runtime_error(type);
        return object;
    };
    state_.client = make("Engine.DataStoreClient", w.game_engine());
    state_.data = make("TdGame.UIDataStore_TdGameData", state_.client);
    state_.manager = make("TdGame.TdCheckpointManager", state_.data);
    w.set_object(state_.data, "CheckpointManager", state_.manager);
    w.set_object(state_.manager, "GameData", state_.data);
    auto* start = checkpoint(w, "Edge_Start");
    select_checkpoint(start);
    player_ = std::make_unique<LocalPlayer>(scene.world, *runtime_.vm);
    auto game = start_game(w, *runtime_.vm, "?Name=Player?LoadCheckpoint=" + active_checkpoint(), player_.get());
    if (game.player_start == start && game.pawn) {
        for (auto* ev : w.kismet()->events())
            if (ev->cls->name == names().make("SeqEvt_TdCheckpointLoaded") &&
                w.get_object(ev, "Originator") == start)
                w.kismet()->activate_event(ev, start, game.pawn);
    }
    return game;
}

bool Session::tick(const PadSample& pad) {
    if (!player_ || scene.world.local_player() != player_.get()) throw std::logic_error("no active player");
    if (pt2_input_ && !scene.collision.level("Edge_Pt1")) {
        input_ = std::move(*pt2_input_);
        pt2_input_.reset();
        // Preserve button edges across the handoff without replaying presses.
        input_.update(held_, [](const char*) {});
    }
    const bool active = input_.tick(scene, pad);
    held_ = active ? pad.buttons : pad.buttons & MeStart;
    return active;
}

bool Session::player_view(PlayerCameraPOV& view, std::string& error) const {
    auto& w = scene.world;
    if (!w.event_errors().empty()) error = w.event_errors().begin()->first;
    else if (!w.vm().missing_natives().empty()) error = "missing " + *w.vm().missing_natives().begin();
    else if (auto failures = take_native_export_errors(); !failures.empty()) error = failures.front();
    else if (!player_ || w.local_player() != player_.get() || !player_->camera_pov(&view) ||
             !std::isfinite(near_clip()) || near_clip() <= 0) error = "invalid story camera";
    else return true;
    return false;
}
}  // namespace amr::sp01
