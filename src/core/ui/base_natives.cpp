// The native functions of the scripts that belong to scenes, states, focus, events and positions.
#include <algorithm>

#include "core/config.h"
#include "core/me_world.h"
#include "core/player.h"
#include "core/ui/base.h"

namespace amr::ui {

const ConfigKey* engine_setting(Runtime& r, const char* section, const char* key) {
    const auto* config = r.world.game_config();
    const auto* file = config ? config->file_for_config("Engine") : nullptr;
    const auto* list = file ? file->section(section) : nullptr;
    return list ? list->find(key) : nullptr;
}

namespace {

Runtime* running = nullptr;

#define UI_NATIVE(name) void name(Vm& vm, Frame& f, Object* self, uint8_t* out)

int32_t player_or_best(Vm& vm, Frame& f, Object* self) {
    const int32_t player = vm.get_int(f);
    return vm.last_parm_given() ? player : best_player(*running, self);
}
bool flag_or(Vm& vm, Frame& f, bool otherwise) {
    const bool on = vm.get_bool(f);
    return vm.last_parm_given() ? on : otherwise;
}
Object** object_out(Vm& vm, Frame& f, Object** spare) {
    auto* at = vm.get_ref(f, reinterpret_cast<uint8_t*>(spare));
    return at ? reinterpret_cast<Object**>(at) : spare;
}

// ---- Engine.UIScreenObject ----

UI_NATIVE(ActivateState) {
    auto* state = vm.get_object(f);
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    const bool done = running->ops(self).activate_state(*running, self, state, player);
    if (out) put_bool(out, done);
}
UI_NATIVE(DeactivateState) {
    auto* state = vm.get_object(f);
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    const bool done = running->ops(self).deactivate_state(*running, self, state, player);
    if (out) put_bool(out, done);
}
template<bool (*Change)(Runtime&, Object*, const Class*, int32_t, Object**)>
UI_NATIVE(ChangeStateByClass) {
    auto* type = static_cast<Class*>(vm.get_object(f));
    const int32_t player = vm.get_int(f);
    Object* spare = nullptr;
    auto** which = object_out(vm, f, &spare);
    vm.finish(f);
    Object* found = nullptr;
    const bool done = Change(*running, self, type, player, &found);
    if (done) *which = found;
    if (out) put_bool(out, done);
}
UI_NATIVE(HasActiveStateOfClass) {  // 0x00c598f0
    auto* type = static_cast<Class*>(vm.get_object(f));
    const int32_t player = vm.get_int(f);
    int32_t spare = 0;
    auto* index = reinterpret_cast<int32_t*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&spare)));
    vm.finish(f);
    auto* state = active_state(self, type, player);
    if (state && index) {
        const auto stack = apt::property(self, "StateStack").array();
        for (int32_t i = 0; i < stack.num; ++i)
            if (static_cast<Object**>(stack.data)[i] == state) *index = i;
    }
    if (out) put_bool(out, state != nullptr);
}
UI_NATIVE(IsEnabled) {  // 0x00c63650
    const int32_t player = player_or_best(vm, f, self);
    const bool owners = flag_or(vm, f, false);
    vm.finish(f);
    if (out) put_bool(out, enabled(*running, self, player, owners));
}
UI_NATIVE(IsFocused) {  // 0x00c63770
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    if (out) put_bool(out, active_state(self, running->impl().types.focused, player) != nullptr);
}
UI_NATIVE(SetEnabled) {
    const bool on = vm.get_bool(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    const bool done = running->ops(self).set_enabled(*running, self, on, player);
    if (out) put_bool(out, done);
}
UI_NATIVE(CanAcceptFocus) {
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    if (out) put_bool(out, running->ops(self).can_accept_focus(*running, self, player));
}
UI_NATIVE(SetFocus) {
    auto* sender = vm.get_object(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    const bool done = running->ops(self).set_focus(*running, self, sender, player);
    if (out) put_bool(out, done);
}
UI_NATIVE(SetFocusToChild) {
    auto* child = vm.get_object(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    const bool done = running->ops(self).set_focus_to_child(*running, self, child, player);
    if (out) put_bool(out, done);
}
UI_NATIVE(KillFocus) {
    auto* sender = vm.get_object(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    const bool done = running->ops(self).kill_focus(*running, self, sender, player);
    if (out) put_bool(out, done);
}
UI_NATIVE(GetFocusedControl) {
    const bool deep = vm.get_bool(f);
    const int32_t player = player_or_best(vm, f, self);
    vm.finish(f);
    if (out) put_object(out, focused_control(self, deep, player));
}
UI_NATIVE(FindChild) {
    const Name tag = vm.get_name(f);
    const bool deep = vm.get_bool(f);
    vm.finish(f);
    if (out) put_object(out, find_child(*running, self, tag, deep));
}
bool child_of_class(Object* o, const Class* type, bool deep) {  // UIScreenObject.ContainsChildOfClass
    for (int32_t i = 0; i < children_of(*running, o).num; ++i) {
        auto* child = child_of(*running, o, i);
        if (child && (child->is_a(type) || (deep && child_of_class(child, type, true)))) return true;
    }
    return false;
}
UI_NATIVE(ContainsChildOfClass) {
    auto* type = static_cast<Class*>(vm.get_object(f));
    const bool deep = flag_or(vm, f, true);
    vm.finish(f);
    if (out) put_bool(out, type && child_of_class(self, type, deep));
}
UI_NATIVE(FindEventsOfClass) {
    auto* type = static_cast<Class*>(vm.get_object(f));
    ScriptArray spare{};
    auto* list = reinterpret_cast<ScriptArray*>(vm.get_ref(f, reinterpret_cast<uint8_t*>(&spare)));
    auto* state = vm.get_object(f);
    const bool exact = vm.get_bool(f);
    vm.finish(f);
    if (!type || !list) return;
    for (auto* event : events_of(*running, self, type, state)) {
        if (exact && event->cls != type) continue;
        array_resize(*list, list->num + 1, sizeof(Object*));
        static_cast<Object**>(list->data)[list->num - 1] = event;
    }
    if (list == &spare) array_resize(spare, 0, sizeof(Object*));
}
UI_NATIVE(ActivateEventByClass) {  // 0x00c6c750
    const int32_t player = vm.get_int(f);
    auto* type = static_cast<Class*>(vm.get_object(f));
    auto* activator = vm.get_object(f);
    const bool now = vm.get_bool(f);
    ScriptArray outputs{}, events{};
    vm.get_ref(f, reinterpret_cast<uint8_t*>(&outputs));
    vm.get_ref(f, reinterpret_cast<uint8_t*>(&events));
    vm.finish(f);
    if (type) fire(*running, self, player, type, activator, now);
}
UI_NATIVE(GetActivePlayerCount) {
    vm.finish(f);
    if (out) put_int(out, player_count(*running));
}
UI_NATIVE(GetBestPlayerIndex) {
    vm.finish(f);
    if (out) put_int(out, best_player(*running, self));
}
UI_NATIVE(GetPlayerOwner) {  // 0x00c58f90
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    auto* owner = running->impl().player;
    if (player > 0) owner = nullptr;
    if (out) put_object(out, owner);
}
UI_NATIVE(GetPosition) {
    const auto face = Face(vm.get_byte(f));
    auto scale = Scale(vm.get_byte(f));
    if (!vm.last_parm_given()) scale = Scale::None;
    const bool zero_origin = vm.get_bool(f);
    const bool no_padding = vm.get_bool(f);
    vm.finish(f);
    if (out) put_float(out, face < FaceCount ? get_position(*running, self, face, scale, zero_origin, no_padding) : 0.f);
}
UI_NATIVE(InitializeObject) {
    auto* scene = vm.get_object(f);
    auto* owner = vm.get_object(f);
    vm.finish(f);
    running->ops(self).initialize(*running, self, scene, owner);
}
UI_NATIVE(PlaySceneSound) {
    const Name cue = vm.get_name(f);
    const int32_t player = vm.get_int(f);
    vm.finish(f);
    running->sound(cue, player);
    if (out) put_bool(out, !cue.none());
}
UI_NATIVE(RequestSceneUpdate) {
    uint32_t what = 0;
    for (const uint32_t flag : {uint32_t(Runtime::Docking), uint32_t(Runtime::Positions), uint32_t(Runtime::Navigation),
                                uint32_t(Runtime::Styles)})
        if (vm.get_bool(f)) what |= flag;
    vm.finish(f);
    running->request(self, what);
}

// ---- scenes and their client ----

UI_NATIVE(IsSceneActive) {
    const bool top = vm.get_bool(f);
    vm.finish(f);
    const auto list = apt::property(running->client, "ActiveScenes").array();
    const bool on = top ? list.num && static_cast<Object**>(list.data)[list.num - 1] == self : scene_active(*running, self);
    if (out) put_bool(out, on);
}
UI_NATIVE(GetPreviousScene) {  // 0x00c5f630
    const bool same_player = flag_or(vm, f, true);
    vm.finish(f);
    const auto list = apt::property(running->client, "ActiveScenes").array();
    auto** scenes = static_cast<Object**>(list.data);
    int32_t at = 0;
    while (at < list.num && scenes[at] != self) ++at;
    Object* found = nullptr;
    while (!found && --at >= 0)
        if (scenes[at] && (!same_player || running->world.get_object(scenes[at], "PlayerOwner") ==
                                               running->world.get_object(self, "PlayerOwner"))) found = scenes[at];
    if (out) put_object(out, found);
}
UI_NATIVE(WorldOfInterface) {
    vm.finish(f);
    if (out) put_object(out, running->world.world_info());
}
UI_NATIVE(OpenScene) {
    auto* scene = vm.get_object(f);
    vm.get_object(f);  // the player: there is one
    Object* spare = nullptr;
    auto** opened = object_out(vm, f, &spare);
    vm.finish(f);
    Object* made = nullptr;
    const bool done = running->open(scene, 0, &made);
    *opened = made;
    if (out) put_bool(out, done);
}
UI_NATIVE(InitializeScene) {
    auto* scene = vm.get_object(f);
    auto* player = vm.get_object(f);
    Object* spare = nullptr;
    auto** opened = object_out(vm, f, &spare);
    vm.finish(f);
    auto* made = initialize_scene(*running, scene, player);
    if (made) *opened = made;
    if (out) put_bool(out, made != nullptr);
}
UI_NATIVE(CloseScene) {
    auto* scene = vm.get_object(f);
    vm.finish(f);
    const bool done = running->close(scene);
    if (out) put_bool(out, done);
}
UI_NATIVE(OpenDiskAccessScene) {
    auto* scene = vm.get_object(f);
    Object* spare = nullptr;
    auto** opened = object_out(vm, f, &spare);
    vm.finish(f);
    const bool done = open_disk_scene(*running, scene, opened);
    if (out) put_bool(out, done);
}
UI_NATIVE(CloseDiskAccessScene) {
    vm.finish(f);
    const bool done = close_disk_scene(*running);
    if (out) put_bool(out, done);
}
UI_NATIVE(FindSceneByTag) {
    const Name tag = vm.get_name(f);
    auto* player = vm.get_object(f);
    vm.finish(f);
    if (out) put_object(out, scene_by_tag(*running, tag, player));
}

UI_NATIVE(IsUIActive) {
    const int32_t flags = vm.get_int(f);  // none given: 0, and the answer is no
    vm.finish(f);
    if (out) put_bool(out, interface_active(*running, uint32_t(flags)));
}
UI_NATIVE(CanUnpauseInternalUI) {  // 0x00c1edb0
    vm.finish(f);
    if (out) put_bool(out, !interface_active(*running, 4));
}
UI_NATIVE(Nothing) { vm.finish(f); }  // the mouse cursor of the PC
UI_NATIVE(RequestInputProcessingUpdate) {  // 0x00adb3e0
    vm.finish(f);
    running->impl().input_due = true;
}

UI_NATIVE(GetSceneClient) {
    vm.finish(f);
    if (out) put_object(out, running->client);
}
UI_NATIVE(GetCurrentUIController) {
    vm.finish(f);
    if (out) put_object(out, running->interaction);
}
UI_NATIVE(PlayerIndexOfPad) {  // 0x00c30a90, and 0x00c30b30 the other way: one player with the first pad
    const int32_t value = vm.get_int(f);
    vm.finish(f);
    if (out) put_int(out, value == 0 && running->impl().player ? 0 : -1);
}

// ---- events ----

UI_NATIVE(GetOwnerScene) {
    vm.finish(f);
    auto* owner = owner_of_sequence(*running, self);
    if (out) put_object(out, owner ? scene_of(*running, owner) : nullptr);
}
UI_NATIVE(ConditionalActivateUIEvent) {
    const int32_t player = vm.get_int(f);
    auto* owner = vm.get_object(f);
    auto* activator = vm.get_object(f);
    const bool now = vm.get_bool(f);
    ScriptArray outputs{};
    vm.get_ref(f, reinterpret_cast<uint8_t*>(&outputs));
    vm.finish(f);
    const bool done = activate_event(*running, self, player, owner, activator, now);
    if (out) put_bool(out, done);
}

// ---- TdGame ----

UI_NATIVE(GetTdPlayerController) {  // 0x0129d590, 0x0129ee40
    const int32_t player = vm.get_int(f);
    const bool given = vm.last_parm_given();
    vm.finish(f);
    auto* owner = !given || player <= 0 ? running->impl().player : nullptr;
    if (out) put_object(out, owner ? running->world.get_object(owner, "Actor") : nullptr);
}
UI_NATIVE(IsGame) {  // 0x0129dff0
    vm.finish(f);
    if (out) put_bool(out, true);
}
UI_NATIVE(IsPlayingMovie) {  // 0x0129e1a0
    vm.finish(f);
    if (out) put_bool(out, running->world.get_bool(self, "bCurrentlyPlayingMovie"));
}
const ConfigKey* engine_setting(const char* section, const char* key) { return engine_setting(*running, section, key); }
UI_NATIVE(GetCurrentAudioDevice) {  // 0x0129ee90
    vm.finish(f);
    const auto* device = engine_setting("ALAudio.ALAudioDevice", "DeviceName");
    if (out) put_str(out, device ? device->value : "");
}
UI_NATIVE(SetAudioDeviceToUse) {  // 0x0129e660 keeps a name for the next start. This machine has one device.
    vm.get_str(f);
    vm.finish(f);
}
UI_NATIVE(IsStreamingLevels) {  // 0x0129e780
    vm.finish(f);
    if (out) put_bool(out, me_loading_level(running->world));
}
// 0x00c31e10: the map of the menus is the one that the settings of the game start without a server.
UI_NATIVE(IsMenuLevel) {
    std::string map = vm.get_str(f);
    const bool given = vm.last_parm_given();
    vm.finish(f);
    const auto* info = running->world.world_info();
    if ((!given || map.empty()) && info) {
        const Object* top = info;
        while (top->outer) top = top->outer;
        map = names().str(top->name);
    }
    const auto* menu = engine_setting("URL", "LocalMap");
    if (out) put_bool(out, menu && same_map(map, menu->value));
}
UI_NATIVE(StartMovie) {
    const std::string name = vm.get_str(f);
    vm.get_bool(f);  // the player may stop this film with a key: for the one who shows it
    const bool block = vm.get_bool(f);
    vm.finish(f);
    start_film(*running, self, name, block);
}
UI_NATIVE(StopMovie) {
    vm.finish(f);
    stop_film(*running, self);
}
UI_NATIVE(FormatFloatTime) {
    const float seconds = vm.get_float(f);
    vm.finish(f);
    if (out) put_str(out, time_text(seconds));
}
UI_NATIVE(FormatTime) {  // 0x012d9e80
    const std::string seconds = vm.get_str(f);
    vm.finish(f);
    if (out) put_str(out, time_text(float(std::strtod(seconds.c_str(), nullptr))));
}
// 0x0129e1b0: a picture of the menus is read whole before it is shown.
UI_NATIVE(TextureFullyStreamed) {
    auto* texture = vm.get_object(f);
    vm.finish(f);
    if (out) put_bool(out, apt::is_a(texture, "Texture2D"));
}
UI_NATIVE(RequestFormattingUpdate) {  // 0x00c62650, 0x00c55ee0, 0x00c7c340
    vm.finish(f);
    running->request(self, Runtime::Formatting);
}
// Every widget below takes the state of this one: always when it is wanted, else for a widget that says so.
UI_NATIVE(ConditionalPropagateEnabledState) {  // 0x00c63370, 0x00c65340
    const int32_t player = vm.get_int(f);
    bool force = vm.get_bool(f);
    if (!vm.last_parm_given()) force = false;
    vm.finish(f);
    auto& r = *running;
    bool any = false;
    constexpr uint32_t kPropagate = 0x400;  // PrivateFlags
    if (force || (is_widget(r, self) && (uint32_t(apt::property(self, "PrivateFlags").as<int32_t>(PropKind::Int)) & kPropagate))) {
        const auto widgets = all_children(r, self);
        any = widgets.empty();
        const bool on = active_state(self, r.impl().types.enabled, player) != nullptr;
        for (auto* widget : widgets)
            if (r.world.get_bool(widget, "bInitialized") && r.ops(widget).set_enabled(r, widget, on, player)) any = true;
    }
    if (out) put_bool(out, any);
}
// WorldInfo.ForceGarbageCollection 0x00b51af0: the next tick collects the objects that nobody holds. Here the levels are
// given back when they leave, so a pause has nothing to wait for.
UI_NATIVE(NothingToCollect) {
    vm.get_bool(f);
    vm.finish(f);
}
UI_NATIVE(NoError) {  // Ts.TsSystem.GetLastError 0x0119a550: nothing here fails behind the back of a scene
    vm.finish(f);
    if (out) *out = 0;
}

UI_NATIVE(ActivateLevelEvent) {
    const Name event = vm.get_name(f);
    vm.finish(f);
    const bool found = level_event(*running, event);
    if (out) put_bool(out, found);
}

// The PC program answers no (0x00ae6810). The console pages of the same scenes want the pad of the PS3, and this
// machine has its buttons: 0 asks for any console, 2 for that one.
UI_NATIVE(IsConsoleBuild) {
    const uint8_t type = vm.get_byte(f);
    vm.finish(f);
    if (out) put_bool(out, type == 0 || type == 2);
}

// 0x00e58aa0: scenes give their own material another parent. Its values are read when it is drawn.
UI_NATIVE(SetParent) {
    auto* parent = vm.get_object(f);
    vm.finish(f);
    if (parent != self) running->world.set_object(self, "Parent", parent);
}

// The provider of the state of the game shows the fields of one object, 0x00cb13e0.
UI_NATIVE(BindProviderInstance) {
    auto* source = vm.get_object(f);
    vm.finish(f);
    auto& w = running->world;
    const auto* type = static_cast<const Class*>(w.get_object(self, "DataClass"));
    const bool fits = source && (!type || source->is_a(type));
    if (fits) {
        w.set_object(self, "DataSource", source);
        event_call(*running, self, "ProviderInstanceBound", {source});
    }
    if (out) put_bool(out, fits);
}
UI_NATIVE(UnbindProviderInstance) {  // 0x00cb1470
    vm.finish(f);
    auto& w = running->world;
    if (auto* source = w.get_object(self, "DataSource")) {
        w.set_object(self, "DataSource", nullptr);
        event_call(*running, self, "ProviderInstanceUnbound", {source});
    }
    if (out) put_bool(out, true);
}

#undef UI_NATIVE

}  // namespace

bool same_map(std::string map, std::string menu) {  // the test of 0x00c31e10, on names cut by 0x010e6e60
    for (auto* name : {&map, &menu}) {
        const size_t folder = name->find_last_of("/\\");
        if (folder != std::string::npos) name->erase(0, folder + 1);
        name->erase(std::min(name->find_last_of('.'), name->size()));
        for (char& c : *name) c = char(std::tolower(uint8_t(c)));
    }
    return map == menu;
}

bool interface_active(Runtime& r, uint32_t flags) {  // 0x00c237a0
    auto& w = r.world;
    const auto list = apt::property(r.client, "ActiveScenes").array();
    if (flags & 0x20u) return list.num > 0;
    for (int32_t i = 0; i < list.num; ++i) {
        auto* scene = static_cast<Object**>(list.data)[i];
        if (!scene) continue;
        if (flags & 1u && w.get_name(scene, "SceneTag") == names().make("Transient")) return true;
        if (flags & 2u && w.get_byte(scene, "SceneInputMode")) return true;
        if (flags & 4u && w.get_bool(scene, "bPauseGameWhileActive")) return true;
        if (flags & 8u && w.get_bool(scene, "bDisplayCursor")) return true;
        if (flags & 0x10u && w.get_bool(scene, "bEnableScenePostProcessing") && !w.get_bool(scene, "bHidden") &&
            w.get_float(scene, "Opacity") > 0.f) return true;
    }
    return false;
}
namespace {

// The console of the engine takes the commands that change the map or end the game, before the scripts of the player.
void PlayerConsoleCommand(Vm& vm, Frame& f, Object* self, uint8_t* out) {
    const auto command = vm.get_str(f);
    vm.get_bool(f);
    vm.finish(f);
    auto word = command.substr(0, command.find(' '));
    std::transform(word.begin(), word.end(), word.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    const bool engine = word == "open" || word == "start" || word == "disconnect" || word == "quit" || word == "exit";
    if (engine && running->command)
        running->command(command);
    else if (!player_script_exec(running->world, self, command))
        vm.log().push_back("interface: no script has the command " + command);
    if (out) put_str(out, "");
}

}  // namespace

void add_natives(Runtime& r) {
    running = &r;
    const struct { const char* path; NativeFn run; } replaced[] = {
        {"Engine.PlayerController.ConsoleCommand", PlayerConsoleCommand},
        {"TdGame.TdGameUISceneClient.OpenDiskAccessScene", OpenDiskAccessScene},
        {"TdGame.TdGameUISceneClient.CloseDiskAccessScene", CloseDiskAccessScene}};
    for (const auto& native : replaced)
        if (const auto* own = r.world.linker().find(native.path, "Function")) {
            const auto before = r.vm.native_of(static_cast<const Function*>(own));
            if (before && before != native.run) r.impl().before.push_back({native.path, before});
            r.vm.register_native(native.path, native.run);
        }
    const struct { const char* path; NativeFn run; } natives[] = {
        {"Engine.WorldInfo.ForceGarbageCollection", NothingToCollect},
        {"Engine.UIScreenObject.ActivateState", ActivateState},
        {"Engine.UIScreenObject.DeactivateState", DeactivateState},
        {"Engine.UIScreenObject.ActivateStateByClass", ChangeStateByClass<activate_class>},
        {"Engine.UIScreenObject.DeactivateStateByClass", ChangeStateByClass<deactivate_class>},
        {"Engine.UIScreenObject.HasActiveStateOfClass", HasActiveStateOfClass},
        {"Engine.UIScreenObject.IsEnabled", IsEnabled},
        {"Engine.UIScreenObject.IsFocused", IsFocused},
        {"Engine.UIScreenObject.SetEnabled", SetEnabled},
        {"Engine.UIScreenObject.CanAcceptFocus", CanAcceptFocus},
        {"Engine.UIObject.CanAcceptFocus", CanAcceptFocus},
        {"TdGame.TdUIButtonBar.CanAcceptFocus", CanAcceptFocus},
        {"TdGame.TdUIButtonBarButton.CanAcceptFocus", CanAcceptFocus},
        {"Engine.UIScreenObject.SetFocus", SetFocus},
        {"Engine.UIScreenObject.SetFocusToChild", SetFocusToChild},
        {"Engine.UIScreenObject.KillFocus", KillFocus},
        {"Engine.UIScreenObject.GetFocusedControl", GetFocusedControl},
        {"Engine.UIScreenObject.FindChild", FindChild},
        {"Engine.UIScreenObject.ContainsChildOfClass", ContainsChildOfClass},
        {"Engine.UIScreenObject.FindEventsOfClass", FindEventsOfClass},
        {"Engine.UIScreenObject.ActivateEventByClass", ActivateEventByClass},
        {"Engine.UIScreenObject.GetActivePlayerCount", GetActivePlayerCount},
        {"Engine.UIScreenObject.GetBestPlayerIndex", GetBestPlayerIndex},
        {"Engine.UIScreenObject.GetPlayerOwner", GetPlayerOwner},
        {"Engine.UIScreenObject.GetPosition", GetPosition},
        {"Engine.UIScreenObject.Initialize", InitializeObject},
        {"Engine.UIScreenObject.PlayUISound", PlaySceneSound},
        {"Engine.UIInteraction.PlayUISound", PlaySceneSound},
        {"Engine.UIScreenObject.RequestSceneUpdate", RequestSceneUpdate},
        {"Engine.UIScene.IsSceneActive", IsSceneActive},
        {"Engine.UIScene.GetPreviousScene", GetPreviousScene},
        {"Engine.UIScene.GetWorldInfo", WorldOfInterface},
        {"TdGame.TdUIObject.GetWorldInfo", WorldOfInterface},
        {"Engine.SequenceObject.GetWorldInfo", WorldOfInterface},
        {"Engine.Engine.GetCurrentWorldInfo", WorldOfInterface},
        {"Engine.UISceneClient.OpenScene", OpenScene},
        {"Engine.UIDynamicDataProvider.BindProviderInstance", BindProviderInstance},
        {"Engine.UIDynamicDataProvider.UnbindProviderInstance", UnbindProviderInstance},
        {"Engine.UISceneClient.InitializeScene", InitializeScene},
        {"Engine.UISceneClient.CloseScene", CloseScene},
        {"Engine.UISceneClient.IsUIActive", IsUIActive},
        {"Engine.GameUISceneClient.FindSceneByTag", FindSceneByTag},
        {"Engine.GameUISceneClient.CanUnpauseInternalUI", CanUnpauseInternalUI},
        {"Engine.GameUISceneClient.RequestCursorRenderUpdate", Nothing},
        {"Engine.GameUISceneClient.RequestInputProcessingUpdate", RequestInputProcessingUpdate},
        {"Engine.UIRoot.GetSceneClient", GetSceneClient},
        {"Engine.UIRoot.GetCurrentUIController", GetCurrentUIController},
        {"Engine.UIInteraction.GetPlayerIndex", PlayerIndexOfPad},
        {"Engine.UIInteraction.GetPlayerControllerId", PlayerIndexOfPad},
        {"Engine.UIEvent.GetOwnerScene", GetOwnerScene},
        {"Engine.UIEvent.ConditionalActivateUIEvent", ConditionalActivateUIEvent},
        {"TdGame.TdUIScene.GetTdPlayerController", GetTdPlayerController},
        {"TdGame.TdUIObject.GetTdPlayerController", GetTdPlayerController},
        {"TdGame.TdUIScene.IsGame", IsGame},
        {"TdGame.TdUIScene.ActivateLevelEvent", ActivateLevelEvent},
        {"Engine.MaterialInstanceConstant.SetParent", SetParent},
        {"Engine.WorldInfo.IsConsoleBuild", IsConsoleBuild},
        {"TdGame.TdUIScene.IsPlayingMovie", IsPlayingMovie},
        {"TdGame.TdUIScene.GetCurrentAudioDevice", GetCurrentAudioDevice},
        {"TdGame.TdUIScene.SetAudioDeviceToUse", SetAudioDeviceToUse},
        {"TdGame.TdUIScene.IsStreamingLevels", IsStreamingLevels},
        {"Engine.UIInteraction.IsMenuLevel", IsMenuLevel},
        {"TdGame.TdUIScene.StartMovie", StartMovie},
        {"TdGame.TdUIScene.StopMovie", StopMovie},
        {"TdGame.TdUIScene_Start.StopMovie", StopMovie},
        {"TdGame.TdUtils.FormatFloatTime", FormatFloatTime},
        {"TdGame.TdUtils.FormatTime", FormatTime},
        {"TdGame.TdUIScene.TextureFullyStreamed", TextureFullyStreamed},
        {"Engine.UIScreenObject.ConditionalPropagateEnabledState", ConditionalPropagateEnabledState},
        {"Engine.UIScreenObject.RequestFormattingUpdate", RequestFormattingUpdate},
        {"Ts.TsSystem.GetLastError", NoError}};
    for (const auto& native : natives) r.vm.register_native(native.path, native.run);
}

}  // namespace amr::ui
