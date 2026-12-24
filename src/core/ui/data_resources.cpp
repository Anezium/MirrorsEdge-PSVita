// Lists that the configuration fills: the maps and their checkpoints, the items of the menus, the unlocks...
// "[TdGame.UIDataStore_TdGameData] ElementProviderTypes=(ProviderTag="TdMaps",...)" names a class, and each
// section "[SP01a UIDataProvider_TdMaps]" of its configuration is one row.
#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "core/config.h"
#include "core/ui/data.h"
#include "core/world.h"

namespace amr::ui {

namespace {

struct Rows {
    Name tag;
    std::vector<Object*> list;
};

// UIDataStore_GameResource.ListElementProviders is a native map of the PC. The objects belong to the store.
std::unordered_map<const Object*, std::vector<Rows>>& resources() {
    static std::unordered_map<const Object*, std::vector<Rows>> all;
    return all;
}
const std::vector<Object*>* rows_of(const Object* store, const std::string& field) {  // 00cd46c0
    const auto it = resources().find(store);
    if (it == resources().end()) return nullptr;
    for (const auto& rows : it->second)
        if (same_text(names().str(rows.tag), field)) return &rows.list;
    return nullptr;
}

std::string text_of(const apt::Value& value) {
    if (!value.property || !value.data) return {};
    char out[32];
    switch (value.property->pk) {
    case PropKind::Str: return str_get(value.as<ScriptArray>(PropKind::Str));
    case PropKind::Name: return names().str(value.as<Name>(PropKind::Name));
    case PropKind::Int: return std::to_string(value.as<int32_t>(PropKind::Int));
    case PropKind::Bool: return value.flag() ? "True" : "False";
    case PropKind::Byte: return std::to_string(int(*value.data));
    case PropKind::Float:
        std::snprintf(out, sizeof out, "%f", double(value.as<float>(PropKind::Float)));
        return out;
    default: return {};
    }
}

// One row: its properties by name.
class Resource : public Provider {
    static bool shown(const Property* p) { return p->pk != PropKind::Array && p->pk != PropKind::Delegate; }

    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {  // 00ccdde0
        for (auto* type = self->cls; type && !same_text(names().str(type->name), "UIResourceDataProvider");
             type = type->super_class())
            for (const auto* p : type->all_props) {
                const auto same = [&](const Field& f) { return f.name == names().str(p->name); };
                if (shown(p) && std::none_of(out.begin(), out.end(), same)) out.push_back({names().str(p->name), FieldType::Property, {}});
            }
    }
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t, FieldValue& out) const override {  // 00cb36b0
        return !field.empty() && !same_text(field, "None") && cell(rt, self, field, 0, names().make_split(field), out);
    }
    void tags(Runtime& rt, Object* self, const std::string&, std::vector<Name>& out) const override {
        std::vector<Field> all;
        fields(rt, self, all);
        for (const auto& field : all) out.push_back(names().make_split(field.name));
    }
    bool cell(Runtime&, Object* self, const std::string&, int32_t, Name tag, FieldValue& out) const override {  // 00ccd9b0
        const auto value = apt::property(self, names().str(tag).c_str());
        if (!value.data || !shown(value.property)) return false;
        out.type = FieldType::Property;
        out.set = true;
        if (auto* object = value.object(); object && apt::is_a(object, "Surface")) {
            out.image = object;
            return true;
        }
        const auto low = value.field("MinValue"), high = value.field("MaxValue");
        if (low.data && high.data) {  // UIRangeData
            out.type = FieldType::RangeProperty;
            out.current = value.field("CurrentValue").as<float>(PropKind::Float);
            out.minimum = low.as<float>(PropKind::Float);
            out.maximum = high.as<float>(PropKind::Float);
            out.nudge = value.field("NudgeValue").as<float>(PropKind::Float);
            out.whole_numbers = value.field("bIntRange").flag();
            return true;
        }
        out.text = text_of(value);
        return true;
    }
};

class Resources : public Provider {
public:
    void initialize(Runtime& rt, Object* self) const override {  // 00ccf8b0, then 00cd13d0
        auto& all = resources()[self];
        all.clear();
        const auto* db = rt.world.game_config();
        const auto types = apt::property(self, "ElementProviderTypes");
        for (int32_t i = 0; i < types.array().num; ++i) {
            const auto entry = types.element(i);
            auto* type = rt.world.linker().find_class(str_get(entry.field("ProviderClassName").as<ScriptArray>(PropKind::Str)));
            if (!type) continue;
            if (const auto slot = entry.field("ProviderClass"); slot.data)
                std::memcpy(const_cast<uint8_t*>(slot.data), &type, sizeof type);
            Rows rows{entry.field("ProviderTag").as<Name>(PropKind::Name), {}};
            const auto* file = db ? db->file_for_config(names().str(type->config_name)) : nullptr;
            const std::string end = " " + names().str(type->name);
            if (file)
                for (const auto& section : file->sections) {  // the rows have the order of the file
                    if (section.name.size() <= end.size() ||
                        !same_text(section.name.substr(section.name.size() - end.size()), end)) continue;
                    const auto name = section.name.substr(0, section.name.size() - end.size());
                    auto* row = rt.vm.new_object(type, self, names().make_split(name));
                    if (!row) continue;
                    apply_object_config(rt.world.linker(), *db, row, name);
                    provider(row).initialize(rt, row);
                    rows.list.push_back(row);
                }
            all.push_back(std::move(rows));
        }
    }
    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {  // 00cd1b80
        const auto it = resources().find(self);
        if (it == resources().end()) return;
        for (const auto& rows : it->second)
            out.push_back({names().str(rows.tag), FieldType::ProviderCollection, rows.list});
    }
    Object* resolve_list(Runtime&, Object* self, const std::string& field) const override {  // 00cd50e0
        return rows_of(self, field) ? self : nullptr;
    }
    void tags(Runtime& rt, Object* self, const std::string& field, std::vector<Name>& out) const override {
        if (const auto* list = rows_of(self, field); list && !list->empty())
            provider(list->front()).tags(rt, list->front(), field, out);
    }
    bool rows(Runtime&, Object* self, const std::string& field, std::vector<int32_t>& out) const override {  // 00cd1890
        const auto* list = rows_of(self, field);
        if (!list) return false;
        for (size_t i = 0; i < list->size(); ++i) out.push_back(int32_t(i));
        return true;
    }
    bool enabled(Runtime& rt, Object* self, const std::string& field, int32_t row) const override {  // 00cd19e0
        const auto* list = rows_of(self, field);
        if (!list || row < 0 || size_t(row) >= list->size()) return false;
        bool off = false;
        rt.world.event_parms(list->at(size_t(row)), "IsProviderDisabled", [](Function*, uint8_t*) {},
                             [&](Function* fn, const uint8_t* parms) {
            for (const auto* p : fn->own_props)
                if (p->pk == PropKind::Bool && (p->prop_flags & CPF_ReturnParm) != 0) off = bool_get(p, parms + p->offset);
        });
        return !off;
    }
    bool cell(Runtime& rt, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) const override {
        const auto* list = rows_of(self, field);
        if (!list || row < 0 || size_t(row) >= list->size()) return false;
        auto* one = list->at(size_t(row));
        return provider(one).cell(rt, one, field, row, tag, out);
    }
};

// ---- the maps of the story ----

const apt::Value checkpoint(const Object* store, int32_t map, int32_t index) {
    const auto* maps = rows_of(store, "TdMaps");
    if (!maps || map < 0 || size_t(map) >= maps->size()) return {};
    return apt::property(maps->at(size_t(map)), "Checkpoints").element(index);
}
int32_t checkpoint_count(const Object* store, int32_t map) {
    const auto* maps = rows_of(store, "TdMaps");
    return maps && map >= 0 && size_t(map) < maps->size()
        ? apt::property(maps->at(size_t(map)), "Checkpoints").array().num : 0;
}
std::string map_text(const Object* store, int32_t map, const char* name) {
    const auto* maps = rows_of(store, "TdMaps");
    return maps && map >= 0 && size_t(map) < maps->size() ? get_text(maps->at(size_t(map)), name) : std::string();
}

class GameData : public Resources {
    static bool points(const std::string& field) { return same_text(field, "CheckpointsForMap"); }

    void fields(Runtime& rt, Object* self, std::vector<Field>& out) const override {  // 01286d70
        Resources::fields(rt, self, out);
        out.push_back({"CurrentMap", FieldType::Property, {}});
        out.push_back({"SkipTitleScreen", FieldType::Property, {}});
        out.push_back({"CurrentMapForCheckpoints", FieldType::Property, {}});
        out.push_back({"CheckpointsForMap", FieldType::Collection, {}});
    }
    bool get(Runtime& rt, Object* self, const std::string& field, int32_t index, FieldValue& out) const override {  // 01293e10
        if (same_text(field, "CurrentMap")) out.text = map_text(self, get_int(self, "CurrentMap"), "MapName");
        else if (same_text(field, "CurrentMapForCheckpoints")) out.text = std::to_string(get_int(self, "CurrentMapForCheckpoints"));
        else if (same_text(field, "SkipTitleScreen")) out.text = std::to_string(get_int(self, "SkipTitleScreen"));
        else return Resources::get(rt, self, field, index, out);
        out.type = FieldType::Property;
        out.set = true;
        return true;
    }
    bool set(Runtime&, Object* self, const std::string& field, int32_t, const FieldValue& value) const override {  // 0128f980
        for (const char* name : {"CurrentMap", "CurrentMapForCheckpoints", "SkipTitleScreen"})
            if (same_text(field, name)) {
                set_int(self, name, int32_t(std::strtol(value.text.c_str(), nullptr, 10)));
                return true;
            }
        return false;
    }
    Object* resolve_list(Runtime& rt, Object* self, const std::string& field) const override {
        return points(field) ? self : Resources::resolve_list(rt, self, field);
    }
    void tags(Runtime& rt, Object* self, const std::string& field, std::vector<Name>& out) const override {
        if (!points(field)) return Resources::tags(rt, self, field, out);
        out.push_back(names().make("CheckpointFriendlyName"));
        out.push_back(names().make("CheckpointImageMarkup"));
    }
    bool rows(Runtime& rt, Object* self, const std::string& field, std::vector<int32_t>& out) const override {  // 01294280
        if (points(field)) {
            const int32_t count = checkpoint_count(self, get_int(self, "CurrentMapForCheckpoints"));
            for (int32_t i = 0; i < count; ++i) out.push_back(i);
            return true;
        }
        std::vector<int32_t> all;
        if (!Resources::rows(rt, self, field, all)) return false;
        for (const int32_t row : all)
            if (!same_text(field, "TdMaps") || open(rt, self, field, row)) out.push_back(row);
        return true;
    }
    bool enabled(Runtime& rt, Object* self, const std::string& field, int32_t row) const override {  // 0129ab60
        return points(field) || open(rt, self, field, row);
    }
    bool cell(Runtime& rt, Object* self, const std::string& field, int32_t row, Name tag, FieldValue& out) const override {  // 01294610
        if (!points(field)) return Resources::cell(rt, self, field, row, tag, out);
        const auto point = checkpoint(self, get_int(self, "CurrentMapForCheckpoints"), row);
        const auto name = names().str(tag);
        if (!point.data || (!same_text(name, "CheckpointFriendlyName") && !same_text(name, "CheckpointImageMarkup"))) return false;
        out.type = FieldType::Property;
        out.text = text_of(point.field(name.c_str()));
        out.set = true;
        return true;
    }

    // 0129ab00: the script of the store looks at the profile, for a map that is not reached yet.
    static bool open(Runtime& rt, Object* self, const std::string& field, int32_t row) {
        const Name name = names().make_split(field);
        bool yes = false;
        rt.world.event_parms(self, "IsElementEnabled", [&](Function* fn, uint8_t* parms) {
            for (const auto* p : fn->own_props) {
                if ((p->prop_flags & CPF_Parm) == 0 || (p->prop_flags & CPF_ReturnParm) != 0) continue;
                if (p->pk == PropKind::Name) std::memcpy(parms + p->offset, &name, sizeof name);
                if (p->pk == PropKind::Int) std::memcpy(parms + p->offset, &row, sizeof row);
            }
        }, [&](Function* fn, const uint8_t* parms) {
            for (const auto* p : fn->own_props)
                if (p->pk == PropKind::Bool && (p->prop_flags & CPF_ReturnParm) != 0) yes = bool_get(p, parms + p->offset);
        });
        return yes;
    }
};

// ---- the script natives of the maps ----

#define GAME(name) void name(Vm& vm, Frame& f, Object* self, uint8_t* r)
#define TEXT(value) do { const std::string text = (value); if (r) put_str(r, text); } while (0)

// 00603400: a map is asked by its file, with or without the folder and the extension.
std::string file_stem(const std::string& path) {
    const auto cut = path.find_last_of("/\\");
    auto name = cut == std::string::npos ? path : path.substr(cut + 1);
    const auto dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}
GAME(MapIndexFromFile) {  // 012948c0
    const auto want = file_stem(vm.get_str(f));
    vm.finish(f);
    int32_t found = -1;
    if (const auto* maps = rows_of(self, "TdMaps"))
        for (size_t i = 0; i < maps->size(); ++i)
            if (same_text(file_stem(get_text(maps->at(i), "Filename")), want)) found = int32_t(i);
    if (r) put_int(r, found);
}
GAME(FileFromMap) {  // 01294c40
    const int32_t map = vm.get_int(f);
    vm.finish(f);
    TEXT(map_text(self, map, "Filename"));
}
GAME(NameFromMap) {  // 01294d30
    const int32_t map = vm.get_int(f);
    vm.finish(f);
    TEXT(map_text(self, map, "MapName"));
}
GAME(MapCheckpoints) {  // 01295730
    const int32_t map = vm.get_int(f);
    vm.finish(f);
    if (r) put_int(r, checkpoint_count(self, map));
}
GAME(CheckpointName) {  // 01295a20
    const int32_t index = vm.get_int(f);
    vm.finish(f);
    TEXT(text_of(checkpoint(self, get_int(self, "CurrentMapForCheckpoints"), index).field("CheckpointName")));
}
GAME(CheckpointNameOfMap) {  // 01295b30
    const int32_t map = vm.get_int(f), index = vm.get_int(f);
    vm.finish(f);
    TEXT(text_of(checkpoint(self, map, index).field("CheckpointName")));
}
GAME(CheckpointImage) {  // 01295c40
    const int32_t index = vm.get_int(f);
    vm.finish(f);
    TEXT(text_of(checkpoint(self, get_int(self, "CurrentMapForCheckpoints"), index).field("CheckpointImageMarkup")));
}

// ---- TdStringList ----

class StringList : public Provider {
public:
    static int32_t find(const Object* self, const std::string& field) {  // 01286520
        const auto list = apt::property(self, "StringData");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (same_text(names().str(list.element(i).field("Tag").as<Name>(PropKind::Name)), field)) return i;
        return -1;
    }
    static int32_t find_text(const Object* self, const std::string& field, const std::string& text) {  // 012880e0
        const auto list = apt::property(self, "StringData").element(find(self, field)).field("Strings");
        for (int32_t i = 0; i < list.array().num; ++i)
            if (same_text(text_of(list.element(i)), text)) return i;
        return -1;
    }

private:
    static apt::Value entry(const Object* self, const std::string& field) {
        return apt::property(self, "StringData").element(find(self, field));
    }
    void fields(Runtime&, Object* self, std::vector<Field>& out) const override {  // 01288010
        const auto list = apt::property(self, "StringData");
        for (int32_t i = 0; i < list.array().num; ++i)
            out.push_back({text_of(list.element(i).field("Tag")), FieldType::Collection, {}});
    }
    bool get(Runtime&, Object* self, const std::string& field, int32_t, FieldValue& out) const override {  // 0128b430
        const auto one = entry(self, field);
        if (!one.data) return false;
        out.type = FieldType::Collection;
        out.text = text_of(one.field("CurrentValue"));
        out.set = true;
        if (!out.text.empty())
            if (const int32_t row = find_text(self, field, out.text); row >= 0) out.rows.push_back(row);
        return true;
    }
    bool set(Runtime&, Object* self, const std::string& field, int32_t, const FieldValue& value) const override {  // 0128b530
        const auto one = entry(self, field);
        if (!one.data) return false;
        std::string text = value.text;
        if (!value.rows.empty()) {
            const auto chosen = one.field("Strings").element(value.rows[0]);
            if (!chosen.data) return false;
            text = text_of(chosen);
        } else if (text.empty()) {
            return false;
        }
        str_set(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(one.field("CurrentValue").data)), text);
        return true;
    }
    Object* resolve_list(Runtime&, Object* self, const std::string&) const override { return self; }  // 0128b400
    bool rows(Runtime&, Object* self, const std::string& field, std::vector<int32_t>& out) const override {  // 0128b390
        const auto one = entry(self, field);
        for (int32_t i = 0; i < one.field("Strings").array().num; ++i) out.push_back(i);
        return one.data != nullptr;
    }
    bool cell(Runtime&, Object* self, const std::string&, int32_t row, Name tag, FieldValue& out) const override {  // 012865b0
        const auto text = entry(self, names().str(tag)).field("Strings").element(row);
        if (!text.data) return false;
        out.type = FieldType::Property;
        out.text = text_of(text);
        out.set = true;
        return true;
    }
};
GAME(FindText) {
    const Name field = vm.get_name(f);
    const auto text = vm.get_str(f);
    vm.finish(f);
    if (r) put_int(r, StringList::find_text(self, names().str(field), text));
}
GAME(FieldIndex) {
    const Name field = vm.get_name(f);
    vm.finish(f);
    if (r) put_int(r, StringList::find(self, names().str(field)));
}

// 012845d0. Filtered or not, the list of this store counts the same rows (00cd17f0).
GAME(ProviderCount) {
    const Name field = vm.get_name(f);
    vm.get_bool(f);
    vm.finish(f);
    const auto* list = rows_of(self, names().str(field));
    const int32_t count = list ? int32_t(list->size()) : 0;
    if (r) std::memcpy(r, &count, sizeof count);
}

#undef TEXT
#undef GAME

}  // namespace

void add_resources(Runtime& rt) {
    provider_class("UIResourceDataProvider", std::make_unique<Resource>());
    provider_class("UIDataStore_GameResource", std::make_unique<Resources>());
    provider_class("UIDataStore_TdGameData", std::make_unique<GameData>());
    provider_class("UIDataStore_TdStringList", std::make_unique<StringList>());
    static const struct { const char* name; NativeFn run; } natives[] = {
        {"UIDataStore_TdGameData.GetMapIndexFromFileName", MapIndexFromFile},
        {"UIDataStore_TdGameData.GetFileNameFromMapIndex", FileFromMap},
        {"UIDataStore_TdGameData.GetMapNameFromMapIndex", NameFromMap},
        {"UIDataStore_TdGameData.GetMapNumCheckpoints", MapCheckpoints},
        {"UIDataStore_TdGameData.GetCheckpointNameFromIndex", CheckpointName},
        {"UIDataStore_TdGameData.GetCheckpointNameFromIndexAndMap", CheckpointNameOfMap},
        {"UIDataStore_TdGameData.GetCheckpointImageMarkupFromIndex", CheckpointImage},
        {"UIDataStore_TdGameResource.GetProviderCount", ProviderCount},
        {"UIDataStore_TdStringList.FindStr", FindText},
        {"UIDataStore_TdStringList.GetFieldIndex", FieldIndex}};
    for (const auto& native : natives) rt.vm.register_native(std::string("TdGame.") + native.name, native.run);
}

}  // namespace amr::ui
