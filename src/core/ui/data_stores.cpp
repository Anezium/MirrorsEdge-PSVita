// The data stores of the interface: finding one by its name, reading a markup such as
// "<Strings:TdGameUI.TdMainMenu.Continue>", and the stores that hold texts.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>

#include "core/config.h"
#include "core/me_hud.h"
#include "core/me_parkour.h"
#include "core/me_world.h"
#include "core/player.h"
#include "core/ui/data.h"
#include "core/world.h"

namespace amr::ui {

namespace {

std::map<uint64_t, std::unique_ptr<Provider>>& table() {
    static std::map<uint64_t, std::unique_ptr<Provider>> entries;
    return entries;
}

ScriptArray* array_of(Object* object, const char* name) {
    const Property* p = nullptr;
    auto* at = slot(object, name, &p);
    return at && p->pk == PropKind::Array ? reinterpret_cast<ScriptArray*>(at) : nullptr;
}

std::vector<Object*> objects_of(const Object* object, const char* name) {
    std::vector<Object*> out;
    const auto list = apt::property(object, name);
    for (int32_t i = 0; i < list.array().num; ++i) out.push_back(list.element(i).object());
    return out;
}

void add_object(ScriptArray& list, Object* object) {
    array_resize(list, list.num + 1, sizeof object);
    std::memcpy(static_cast<uint8_t*>(list.data) + size_t(list.num - 1) * sizeof object, &object, sizeof object);
}

Name tag_of(const Object* store) {  // 158 GetDataStoreID, the default value of Tag
    return apt::property(store, "Tag").as<Name>(PropKind::Name);
}

// The scene of a widget, or the scene itself.
Object* scene_data(Runtime& rt, Object* scene) {  // 00c5a580
    if (!scene) return nullptr;
    if (auto* data = rt.world.get_object(scene, "SceneData")) return data;
    auto* data = make(rt, "Engine.SceneDataStore", scene);
    provider(data).initialize(rt, data);
    rt.world.set_object(scene, "SceneData", data);
    return data;
}

class Strings : public Provider {
    // 00cc0d00: file.section.key. What is not found gives an empty text, and still counts as an answer.
    bool get(Runtime& rt, Object*, const std::string& field, int32_t, FieldValue& out) const override {
        const auto first = field.find('.');
        const auto second = first == std::string::npos ? first : field.find('.', first + 1);
        if (second == std::string::npos) return false;
        const auto third = field.find('.', second + 1);
        out.type = FieldType::Property;
        out.text = rt.localize(field.substr(first + 1, second - first - 1),
                               field.substr(second + 1, third == std::string::npos ? third : third - second - 1),
                               field.substr(0, first));
        out.set = true;
        return out.text.compare(0, 2, "<?") != 0;
    }
    bool parse(Runtime&, Object* self, const std::string& markup, Target& out) const override {  // 00cb9eb0
        out = {self, markup, -1};
        return true;
    }
};

// 00cbb230: "Package.Object;XL=16;YL=16", a surface of the packages.
class Images : public Provider {
    bool get(Runtime& rt, Object*, const std::string& field, int32_t, FieldValue& out) const override {
        if (field.empty()) return false;
        const auto cut = field.find(';');
        auto* image = rt.world.linker().find(field.substr(0, cut));
        if (!image || !apt::is_a(image, "Surface")) return false;
        out.type = FieldType::Property;
        out.image = image;
        auto number = [&](const char* key) {
            const auto at = field.find(key);
            return at == std::string::npos ? 0.f : float(std::atof(field.c_str() + at + 3));
        };
        out.current = number("XL=");
        out.maximum = number("YL=");
        out.set = true;
        return true;
    }
    bool parse(Runtime&, Object* self, const std::string& markup, Target& out) const override {
        out = {self, markup, -1};
        return true;
    }
};

// Engine.UIDataStore_StringAliasMap and the two of the game: the picture of a button by its meaning.
class AliasMap : public Provider {
protected:
    static int32_t find(const Object* self, const std::string& field, const char* set) {  // 00cc2450
        const auto list = apt::property(self, "MenuInputMapArray");
        int32_t found = -1;
        for (int32_t i = 0; i < list.array().num; ++i) {
            const auto entry = list.element(i);
            // The map of the PC keeps the last entry with the same set and field.
            if (same_text(names().str(entry.field("FieldName").as<Name>(PropKind::Name)), field) &&
                same_text(names().str(entry.field("Set").as<Name>(PropKind::Name)), set)) found = i;
        }
        return found;
    }
    static std::string text(const Object* self, int32_t index) {
        const auto entry = apt::property(self, "MenuInputMapArray").element(index);
        return entry.data ? str_get(entry.field("MappedText").as<ScriptArray>(PropKind::Str)) : std::string();
    }
    virtual std::string alias(Runtime&, Object* self, const std::string& field) const {  // 00cc2510
        return text(self, find(self, field, "None"));
    }

    bool get(Runtime& rt, Object* self, const std::string& field, int32_t, FieldValue& out) const override {  // 00cb37b0
        out.type = FieldType::Property;
        out.text = alias(rt, self, field);
        out.set = true;
        return true;
    }
    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {  // 00ccb0b0
        const auto list = apt::property(self, "MenuInputMapArray");
        for (int32_t i = 0; i < list.array().num; ++i)
            out.push_back({names().str(list.element(i).field("FieldName").as<Name>(PropKind::Name)), FieldType::Property, {}});
    }
    void registered(Runtime& rt, Object* self, Object* player) const override {  // 00cd66f0
        if (player) set_int(self, "PlayerIndex", 0);
        rt.world.event_parms(self, "Registered", [&](Function* fn, uint8_t* parms) {
            if (!fn->own_props.empty()) std::memcpy(parms + fn->own_props[0]->offset, &player, sizeof player);
        }, nullptr);
    }
};

// 01287d90. The buttons of the platform, then the entries that name none.
class GameAliasMap : public AliasMap {
    std::string alias(Runtime&, Object* self, const std::string& field) const override {
        // FakePlatform: 1 the Xbox, 2 the PlayStation 3. This console has the buttons of the second.
        const int32_t fake = get_int(self, "FakePlatform", -1);
        int32_t found = find(self, field, fake == 1 ? "360" : "PS3");
        if (found < 0) found = find(self, field, "None");
        if (found < 0) found = find(self, "", "None");
        return text(self, found);
    }
};

// 012bb060 and 00c1bba0: the key of the pad that has this command alone or among others, the last binding first.
// The command may also be bound with "_Gamepad" behind its name.
std::string pad_key(const Object* input, const std::string& command) {
    const auto list = apt::property(input, "Bindings");
    if (command.empty()) return {};
    for (const char* suffix : {"", "_Gamepad"})
        for (int32_t i = list.array().num; i-- > 0;) {
            const auto bound = list.element(i);
            const std::string key = names().str(bound.field("Name").as<Name>(PropKind::Name));
            if (!same_text(key.substr(0, 9), "XBoxTypeS")) continue;
            const std::string all = str_get(bound.field("Command").as<ScriptArray>(PropKind::Str));
            for (size_t at = 0, end; at <= all.size(); at = end + 1) {
                end = std::min(all.find('|', at), all.size());
                const size_t from = all.find_first_not_of(" \t", at), to = all.find_last_not_of(" \t", end - 1);
                if (from < end && end > at && same_text(all.substr(from, to + 1 - from), command + suffix)) return key;
            }
        }
    return {};
}

// The button of this console that does the command, where it is not the one of the PlayStation 3. The pad has two
// shoulders, L and R, and the arrows do what R1, R3 and the time button do there. Empty: the same button.
std::string own_button(Runtime& rt, const std::string& command, bool swapped) {
    if (same_text(command, "GBA_Jump")) return swapped ? "R" : "L";
    if (same_text(command, "GBA_Crouch")) return swapped ? "L" : "R";
    if (same_text(command, "GBA_Fire")) return rt.localize("TdButtonFont", "PS3_X", "TdGameUI");
    for (const auto& [name, arrow] : {std::pair{"GBA_LookBehind", "GMS_Right"}, {"GBA_ReactionTime", "GMS_Left"},
                                      {"GBA_ZoomWeapon", "GMS_Up"}})
        if (same_text(command, name)) return rt.localize("TdGameMappedStrings", arrow, "TdGameUI");
    return {};
}

Object* player_input(World& w) {  // 00cb3820, then down to the input of the only player
    const auto players = apt::property(w.game_engine(), "GamePlayers");
    auto* player = players.array().num > 0 ? players.element(0).object() : nullptr;
    auto* controller = player ? w.get_object(player, "Actor") : nullptr;
    return controller ? w.get_object(controller, "PlayerInput") : nullptr;
}

// 01298d50 with 0128ab50 behind it. The PC keeps the answers until ClearBoundKeyCache; here each text asks once.
class BindingsMap : public AliasMap {
    std::string alias(Runtime& rt, Object* self, const std::string& field) const override {
        const auto entries = apt::property(self, "MenuInputMapArray");
        bool known = false;
        for (int32_t i = 0; i < entries.array().num && !known; ++i)
            known = same_text(names().str(entries.element(i).field("FieldName").as<Name>(PropKind::Name)), field);
        if (!known) return {};
        const std::string text = bound_text(rt, self, player_input(rt.world), field);
        const bool swapped = rt.vm.me_state && rt.vm.me_state->input && rt.vm.me_state->input->shoulders_swapped();
        const std::string own = text.empty() ? text : own_button(rt, field, swapped);
        return own.empty() ? text : own;
    }
};

// Controller types of the options: the scripts call this when they have written the bindings.
void BindingsChanged(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.finish(f);
    auto* state = vm.me_state;
    auto* input = vm.world ? player_input(*vm.world) : nullptr;
    if (!state || !state->input || !input) return;
    state->input->bind(input);
    if (state->hud) state->hud->set_shoulders_swapped(state->input->shoulders_swapped());
}

// 00cb1280...: a scene hands its questions to a provider of named fields.
class SceneStore : public Provider {
    Object* default_provider(Runtime& rt, Object* self) const override {
        return rt.world.get_object(self, "SceneDataProvider");
    }
    void initialize(Runtime& rt, Object* self) const override {  // 00cd7550
        if (rt.world.get_object(self, "SceneDataProvider")) return;
        auto* data = make(rt, "Engine.UIDynamicFieldProvider", self);
        rt.world.set_object(self, "SceneDataProvider", data);
        rt.world.event(data, "InitializeRuntimeFields");
    }
    void fields(Runtime& rt, Object* self, std::vector<Field>& out) const override {
        if (auto* data = default_provider(rt, self)) provider(data).fields(rt, data, out);
    }
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t index, FieldValue& out) const override {
        auto* data = default_provider(rt, self);
        return data && provider(data).get(rt, data, field, index, out);
    }
    bool set(Runtime& rt, Object* self, const std::string& field, int32_t index, const FieldValue& value) const override {
        auto* data = default_provider(rt, self);
        return data && provider(data).set(rt, data, field, index, value);
    }
};

}  // namespace

std::string bound_text(Runtime& rt, Object* store, const Object* input, const std::string& command) {
    return key_text(rt, store, input ? pad_key(input, command) : std::string());
}

std::string button_text(Runtime& rt, const std::string& key, const std::string& command, bool swapped) {
    const std::string own = own_button(rt, command, swapped);
    return own.empty() ? key_text(rt, find_store(rt.stores, "StringAliasBindings"), key) : own;
}

std::string key_text(Runtime& rt, Object* store, const std::string& key) {
    const auto map = apt::property(store, "ControllerMapArray");
    for (int32_t i = 0; !key.empty() && i < map.array().num; ++i) {
        const auto entry = map.element(i);
        if (same_text(names().str(entry.field("KeyName").as<Name>(PropKind::Name)), "GMS_" + key))
            return rt.localize("TdButtonFont", str_get(entry.field("PS3Mapping").as<ScriptArray>(PropKind::Str)), "TdGameUI");
    }
    return {};
}

// ---- the stores of a client ----

// 00cb56c0. A player of the console is alone, so its group is the first one.
Object* find_store(const Object* client, const std::string& tag) {
    if (tag.empty()) return nullptr;
    const auto groups = apt::property(client, "PlayerDataStores");
    if (groups.array().num > 0) {
        const auto stores = groups.element(0).field("DataStores");
        for (int32_t i = 0; i < stores.array().num; ++i)
            if (auto* store = stores.element(i).object(); store && same_text(names().str(tag_of(store)), tag)) return store;
    }
    for (auto* store : objects_of(client, "GlobalDataStores"))
        if (store && same_text(names().str(tag_of(store)), tag)) return store;
    return nullptr;
}

// 00cb57a0, for the global list and for a player.
bool add_store(Runtime& rt, Object* client, Object* store, Object* player) {
    if (!client || !store || find_store(client, names().str(tag_of(store)))) return false;
    if (!player) {
        add_object(*array_of(client, "GlobalDataStores"), store);
    } else {
        auto* groups = array_of(client, "PlayerDataStores");
        const Property* p = nullptr;
        slot(client, "PlayerDataStores", &p);
        const auto* inner = prop_inner(p);
        const auto* type = prop_struct_type(inner);
        if (!groups->num) array_resize(*groups, 1, prop_element_stride(inner));
        auto* group = static_cast<uint8_t*>(groups->data);
        std::memcpy(group + apt::find_property(type, "PlayerOwner")->offset, &player, sizeof player);
        add_object(*reinterpret_cast<ScriptArray*>(group + apt::find_property(type, "DataStores")->offset), store);
    }
    provider(store).registered(rt, store, player);
    return true;
}

// 00cc0240
bool remove_store(Runtime& rt, Object* client, Object* store) {
    if (!client || !store) return false;
    auto drop = [&](ScriptArray& list) {
        auto** first = static_cast<Object**>(list.data);
        auto** last = first + list.num;
        auto** at = std::find(first, last, store);
        if (at == last) return false;
        std::copy(at + 1, last, at);
        --list.num;
        return true;
    };
    if (drop(*array_of(client, "GlobalDataStores"))) {
        provider(store).unregistered(rt, store, nullptr);
        return true;
    }
    auto* groups = array_of(client, "PlayerDataStores");
    if (groups->num > 0) {
        const auto group = apt::property(client, "PlayerDataStores").element(0);
        auto* player = group.field("PlayerOwner").object();
        auto* list = reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(group.field("DataStores").data));
        if (drop(*list)) {
            provider(store).unregistered(rt, store, player);
            if (!list->num) {
                array_free(*list);
                groups->num = 0;
            }
        }
    }
    return true;
}

// 00cca460
Object* create_store(Runtime& rt, Object* client, Class* type) {
    const auto* base = rt.world.linker().find_class("Engine.UIDataStore");
    bool good = false;
    for (auto* c = type; c; c = c->super_class()) good |= c == base;
    if (!good) return nullptr;
    auto* store = rt.vm.new_object(type, client, type->name);
    if (store) provider(store).initialize(rt, store);
    return store;
}

// ---- what the files share ----

bool same_text(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
        return low(x) == low(y);
    });
}

uint8_t* slot(Object* object, const char* name, const Property** property) {
    const auto* p = object && object->cls && object->props ? apt::find_property(object->cls, name) : nullptr;
    if (property) *property = p;
    return p ? object->props + p->offset : nullptr;
}
int32_t get_int(const Object* object, const char* name, int32_t fallback) {
    return apt::property(object, name).as<int32_t>(PropKind::Int, fallback);
}
void set_int(Object* object, const char* name, int32_t value) {
    if (auto* at = slot(object, name)) std::memcpy(at, &value, sizeof value);
}
std::string get_text(const Object* object, const char* name) {
    return str_get(apt::property(object, name).as<ScriptArray>(PropKind::Str));
}
void set_text(Object* object, const char* name, const std::string& value) {
    if (auto* at = slot(object, name)) str_set(*reinterpret_cast<ScriptArray*>(at), value);
}
Object* make(Runtime& rt, const char* type, Object* outer, const char* name) {
    auto* cls = rt.world.linker().find_class(type);
    auto* object = cls ? rt.vm.new_object(cls, outer, name ? names().make_split(name) : cls->name) : nullptr;
    if (!object) throw std::runtime_error(std::string("interface: no class ") + type);
    return object;
}

const Provider& provider(const Object* self) {
    static const Provider nothing;
    for (auto* type = self ? self->cls : nullptr; type; type = type->super_class())
        if (const auto it = table().find(name_key(type->name)); it != table().end()) return *it->second;
    return nothing;
}
void provider_class(const char* name, std::unique_ptr<Provider> entry) {
    table()[name_key(names().make_split(name))] = std::move(entry);
}

bool cut_provider(std::string& markup, std::string& first) {
    auto at = markup.find(':');
    if (at == std::string::npos) at = markup.find('.');
    if (at == std::string::npos) {
        first = std::move(markup);
        markup.clear();
        return false;
    }
    first = markup.substr(0, at);
    markup.erase(0, at + 1);
    return true;
}

int32_t cut_index(std::string& field) {
    const auto at = field.find(';');
    if (at == std::string::npos) return -1;
    const int32_t index = int32_t(std::strtol(field.c_str() + at + 1, nullptr, 10));
    field.erase(at);
    return index;
}

bool Provider::get(Runtime&, Object*, const std::string&, int32_t, FieldValue&) const { return false; }

// 00cc0a90: the first part names a field that holds other providers, and the rest is for one of them.
bool Provider::parse(Runtime& rt, Object* self, const std::string& markup, Target& out) const {
    std::string rest = markup, first;
    if (!cut_provider(rest, first)) {
        if (first.empty()) return false;
        out.provider = default_provider(rt, self);
        out.index = cut_index(first);
        out.field = first;
        return true;
    }
    const int32_t index = cut_index(first);
    std::vector<Field> all;
    fields(rt, self, all);
    for (const auto& field : all) {
        if (!same_text(field.name, first)) continue;
        if (field.type != FieldType::Provider && field.type != FieldType::ProviderCollection) return false;
        const size_t at = size_t(std::max(index, 0));
        if (index < -1 || at >= field.providers.size()) return false;
        auto* next = field.providers[at];
        return next && provider(next).parse(rt, next, rest, out);
    }
    return false;
}

bool Provider::writable(Runtime&, Object* self) const {
    const auto access = apt::property(self, "WriteAccessType");
    return access.data && *access.data != 0;
}
void Provider::registered(Runtime& rt, Object* self, Object* player) const {  // 00cb11f0
    rt.world.event_parms(self, "Registered", [&](Function* fn, uint8_t* parms) {
        if (!fn->own_props.empty()) std::memcpy(parms + fn->own_props[0]->offset, &player, sizeof player);
    }, nullptr);
}
void Provider::unregistered(Runtime& rt, Object* self, Object* player) const {  // 00cb1230
    rt.world.event_parms(self, "Unregistered", [&](Function* fn, uint8_t* parms) {
        if (!fn->own_props.empty()) std::memcpy(parms + fn->own_props[0]->offset, &player, sizeof player);
    }, nullptr);
}

// ---- the block "data" of Runtime ----

// "<Store:field>" or "Store:field". The name of the store ends at the first ':'.
Object* Runtime::store(const std::string& markup, Object* scene, std::string* field) {
    std::string text = markup;
    if (!text.empty() && text.front() == '<') text.erase(0, 1);
    if (!text.empty() && text.back() == '>') text.pop_back();
    const auto cut = text.find(':');
    if (cut == std::string::npos) return nullptr;
    const auto tag = text.substr(0, cut);
    if (field) *field = text.substr(cut + 1);
    if (same_text(tag, "SceneData")) return scene_data(*this, scene);  // 00c5ab50
    return find_store(stores, tag);
}

bool Runtime::read(const std::string& markup, Object* scene, FieldValue& out) {
    std::string field;
    auto* from = store(markup, scene, &field);
    Target at;
    if (!from || !provider(from).parse(*this, from, field, at) || !at.provider) return false;  // 00cb5950
    return provider(at.provider).get(*this, at.provider, at.field, at.index, out);
}

bool Runtime::write(const std::string& markup, Object* scene, const FieldValue& value) {
    std::string field;
    auto* from = store(markup, scene, &field);
    Target at;
    if (!from || !provider(from).parse(*this, from, field, at) || !at.provider) return false;  // 00cb5a30
    const auto& to = provider(at.provider);
    return to.writable(*this, at.provider) && to.set(*this, at.provider, at.field, at.index, value);
}

std::string Runtime::localize(const std::string& section, const std::string& key, const std::string& package) {
    const auto* config = world.game_config();
    return config ? amr::localize(*config, section, key, package) : std::string();
}

// ---- registration ----

void add_stores(Runtime& rt) {
    provider_class("UIDataStore_Strings", std::make_unique<Strings>());
    provider_class("UIDataStore_Images", std::make_unique<Images>());
    provider_class("UIDataStore_StringAliasMap", std::make_unique<AliasMap>());
    provider_class("UIDataStore_TdStringAliasMap", std::make_unique<GameAliasMap>());
    provider_class("UIDataStore_TdStringAliasBindingsMap", std::make_unique<BindingsMap>());
    rt.vm.register_native("TdGame.UIDataStore_TdStringAliasBindingsMap.ClearBoundKeyCache", BindingsChanged);
    provider_class("SceneDataStore", std::make_unique<SceneStore>());
}

// 00ccd750: the stores of the configuration, in its order. The players' ones wait for a player.
void start_stores(Runtime& rt, Object* client, Object* player) {
    auto make_all = [&](const char* list, Object* owner) {
        const auto names_of = apt::property(client, list);
        std::vector<std::string> types;
        for (int32_t i = 0; i < names_of.array().num; ++i)
            types.push_back(str_get(names_of.element(i).as<ScriptArray>(PropKind::Str)));
        for (const auto& type : types)
            if (auto* cls = rt.world.linker().find_class(type))
                if (auto* made = create_store(rt, client, cls)) add_store(rt, client, made, owner);
    };
    make_all("GlobalDataStoreClasses", nullptr);
    if (player) make_all("PlayerDataStoreClassNames", player);
}

}  // namespace amr::ui
