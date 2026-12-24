#include <cstdio>
#include <cstring>
#include <memory>
#include <unordered_map>

#include "core/config.h"
#include "core/linker.h"
#include "core/ui/base.h"
#include "core/ui/data.h"
#include "core/world.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

ScriptArray& array_at(const uint8_t* at) { return *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(at)); }
std::string line_of(const ui::FieldValue& v) {
    std::string out = std::to_string(int(v.type)) + "\t'" + v.text + "\t";
    for (const int32_t row : v.rows) out += " " + std::to_string(row);
    for (const float part : {v.current, v.minimum, v.maximum, v.nudge}) {
        uint32_t n;
        std::memcpy(&n, &part, sizeof n);
        out += "\t" + std::to_string(n);
    }
    return out + "\t" + std::to_string(int(v.whole_numbers));
}

// A tree of providers for the bench, where each one says what it is asked.
struct Asked : ui::Provider {
    struct One {
        std::vector<ui::Field> fields;
        int number = 0;
    };
    mutable std::unordered_map<const Object*, One> all;
    void fields(ui::Runtime&, Object* self, std::vector<ui::Field>& out) const override { out = all[self].fields; }
    bool get(ui::Runtime&, Object* self, const std::string& field, int32_t index, ui::FieldValue&) const override { return tell("get", self, field, index); }
    bool set(ui::Runtime&, Object* self, const std::string& field, int32_t index, const ui::FieldValue&) const override { return tell("set", self, field, index); }
    bool tell(const char* what, Object* self, const std::string& field, int32_t index) const {
        std::printf("asked\t%s\t%d\t'%s\t%d\n", what, all[self].number, field.c_str(), index);
        return field.size() % 3 != 0;
    }
};

}  // namespace

// The way of a field through a tree of providers, "Alpha;2.Beta:Gamma;1".
int ui_path_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_data(runtime);
    auto made = std::make_unique<Asked>();
    auto& asked = *made;
    ui::provider_class("UIDataProvider", std::move(made));
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    static const char* const kNames[] = {"Alpha", "beta", "Gamma", "Alpha_2", "Alpha_02"};
    static const char* const kParts[] = {"Alpha", "ALPHA", "Beta", "Gamma", "Alpha_2", "Alpha_02", "", "Other"};
    static const char* const kTails[] = {"", "", "", "", ";0", ";1", ";2", ";-1", ";-2", ";", ";x", ";1x", "; 1", ";1;2"};
    for (int n = 0; n < count; ++n) {
        std::printf("round\n");
        std::vector<Object*> tree;
        for (int i = 0; i < 7; ++i) {
            auto* o = vm.new_object(linker.find_class("Engine.UIDataProvider"), nullptr, names().make("P" + std::to_string(i)));
            asked.all[o].number = i;
            tree.push_back(o);
        }
        for (int i = 6; i >= 0; --i) {
            const uint8_t access = uint8_t(dice(3));
            const Property* p = nullptr;
            auto* at = ui::slot(tree[size_t(i)], "WriteAccessType", &p);
            if (!at) return std::fprintf(stderr, "no access\n"), 1;
            *at = access;
            std::printf("provider\t%d\t%d", i, int(access));
            for (uint32_t k = dice(5); k; --k) {
                ui::Field field{kNames[dice(5)], dice(4) ? dice(2) ? ui::FieldType::Provider : ui::FieldType::ProviderCollection : ui::FieldType(dice(5)), {}};
                std::printf("\t%s,%d,", field.name.c_str(), int(field.type));
                for (uint32_t c = dice(4); c && i < 6; --c) {
                    const uint32_t to = uint32_t(i) + 1 + dice(uint32_t(6 - i));
                    field.providers.push_back(tree[to]);
                    std::printf(" %u", to);
                }
                asked.all[tree[size_t(i)]].fields.push_back(field);
            }
            std::printf("\n");
        }
        for (int step = 0; step < 60; ++step) {
            std::string path;
            for (uint32_t parts = 1 + dice(5); parts; --parts) {
                path += std::string(kParts[dice(dice(3) ? 6 : 8)]) + kTails[dice(sizeof kTails / sizeof *kTails)];
                if (parts > 1) path += dice(4) ? "." : ":";
            }
            const bool write = dice(2);
            std::printf("run\t%s\t'%s\n", write ? "set" : "get", path.c_str());
            ui::FieldValue value;
            const auto& ops = runtime.store_ops(tree[0]);
            const bool done = write ? ops.set(runtime, tree[0], path, value) : ops.get(runtime, tree[0], path, value);
            std::printf("answer\t%d\n", int(done));
        }
    }
    return 0;
}

int ui_field_bench(Linker& linker, const ConfigDb& config, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.set_game_config(config);
    ui::Runtime runtime(world, vm);
    std::string error;
    if (!runtime.bind_layout(&error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    ui::add_data(runtime);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    static const char* const kNames[] = {"None", "Alpha", "Beta", "Gamma", "Delta"};
    static const char* const kTexts[] = {"", "edge", "EDGE", "a.b", "Zed", "12"};
    static const char* const kCalls[] = {"AddField", "AddField", "RemoveField", "FindFieldIndex", "ClearFields", "GetCollectionValueSchema",
                                         "GetCollectionValueArray", "GetCollectionValueArray", "SetCollectionValueArray", "InsertCollectionValue",
                                         "InsertCollectionValue", "InsertCollectionValue", "InsertCollectionValue", "RemoveCollectionValue",
                                         "RemoveCollectionValueByIndex", "ReplaceCollectionValue", "ReplaceCollectionValueByIndex",
                                         "ClearCollectionValueArray", "GetCollectionValue", "FindCollectionValueIndex", "get", "set", "set",
                                         "InitializeRuntimeFields"};
    for (int n = 0; n < count; ++n) {
        std::printf("round\n");
        auto* store = vm.new_object(linker.find_class("Engine.UIDataStore_Registry"), nullptr, names().make("Store"));
        ui::provider(store).initialize(runtime, store);
        auto* o = world.get_object(store, "RegistryDataProvider");
        auto* scene = vm.new_object(linker.find_class("Engine.SceneDataStore"), nullptr, names().make("Scene"));
        if (!o || !scene) return std::fprintf(stderr, "no provider\n"), 1;
        world.set_object(scene, "SceneDataProvider", o);
        for (int step = 0; step < 50; ++step) {
            const std::string call = kCalls[dice(sizeof kCalls / sizeof *kCalls)];
            if (call == "get" || call == "set") {
                const std::string field = kNames[1 + dice(4)];
                ui::FieldValue value;
                if (call == "set") {
                    value.type = ui::FieldType(dice(4)), value.text = kTexts[dice(6)];
                    for (uint32_t i = dice(4); i; --i) value.rows.push_back(int32_t(dice(9)));
                    value.current = float(dice(90)) / 8.f, value.minimum = float(dice(9)), value.maximum = float(dice(99)), value.nudge = .5f;
                    value.whole_numbers = dice(2);
                }
                // The provider itself, or one of the two stores that stand before it.
                Object* const doors[] = {o, store, scene};
                const uint32_t door = dice(3);
                auto* asked = doors[door];
                std::printf("run\t%s%s\t%s\t%s\n", call.c_str(), door == 0 ? "" : door == 1 ? " registry" : " scene", field.c_str(), line_of(value).c_str());
                const bool done = call == "get" ? ui::provider(asked).get(runtime, asked, field, -1, value) : ui::provider(asked).set(runtime, asked, field, -1, value);
                std::printf("answer\t%d\n", int(done));
                if (done && call == "get") std::printf("value\t%s\n", line_of(value).c_str());
                continue;
            }
            std::string line, out;
            const auto fill = [&](Function* fn, uint8_t* parms) {
                for (const auto* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || p == fn->return_prop) continue;
                    auto* at = parms + p->offset;
                    const std::string name = names().str(p->name);
                    if (p->pk == PropKind::Name) {
                        const uint32_t pick = dice(12);  // few fields and cells, so that the calls meet
                        const Name one = names().make(name == "FieldName" ? kNames[pick ? 1 + pick % 3 : 0] : kNames[pick % 4]);
                        std::memcpy(at, &one, sizeof one);
                        line += "\t" + names().str(one);
                    } else if (p->pk == PropKind::Bool) {
                        const bool on = dice(3) == 0;
                        bool_set(p, at, on);
                        line += "\t" + std::to_string(int(on));
                    } else if (p->pk == PropKind::Byte) {
                        *at = uint8_t(dice(4));
                        line += "\t" + std::to_string(int(*at));
                    } else if (p->pk == PropKind::Int) {
                        const int32_t number = call == "InsertCollectionValue" ? int32_t(dice(2)) - 1 : int32_t(dice(5)) - 1;
                        std::memcpy(at, &number, sizeof number);
                        line += "\t" + std::to_string(number);
                    } else if (p->pk == PropKind::Str) {
                        const std::string text = kTexts[dice(6)];
                        str_set(array_at(at), text);
                        line += "\t'" + text;
                    } else if (p->pk == PropKind::Array) {
                        const bool texts = prop_inner(p)->pk == PropKind::Str;
                        const uint32_t size = dice(4);
                        array_resize(array_at(at), int32_t(size), prop_element_stride(prop_inner(p)));
                        line += "\t";
                        for (uint32_t i = 0; i < size; ++i) {
                            const std::string text = texts ? kTexts[dice(6)] : kNames[1 + dice(4)];
                            if (texts) str_set(static_cast<ScriptArray*>(array_at(at).data)[i], text);
                            else static_cast<Name*>(array_at(at).data)[i] = names().make(text);
                            line += (i ? "|" : "") + text;
                        }
                        line += "/" + std::to_string(size);
                    }
                }
                std::printf("run\t%s%s\n", call.c_str(), line.c_str());
            };
            const auto read = [&](Function* fn, const uint8_t* parms) {
                if (const auto* p = fn->return_prop) {
                    int32_t value;
                    std::memcpy(&value, parms + p->offset, sizeof value);
                    std::printf("answer\t%d\n", p->pk == PropKind::Bool ? int(bool_get(p, parms + p->offset)) : value);
                }
                for (const auto* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_OutParm) || p == fn->return_prop) continue;
                    const auto* at = parms + p->offset;
                    std::string text;
                    if (p->pk == PropKind::Int) text = std::to_string(*reinterpret_cast<const int32_t*>(at));
                    if (p->pk == PropKind::Str) text = str_get(array_at(at));
                    if (p->pk == PropKind::Array)
                        for (int32_t i = 0; i < array_at(at).num; ++i)
                            text += (i ? "|" : "") + (prop_inner(p)->pk == PropKind::Str ? str_get(static_cast<ScriptArray*>(array_at(at).data)[i])
                                                                                       : names().str(static_cast<Name*>(array_at(at).data)[i]));
                    std::printf("out\t'%s\n", text.c_str());
                }
            };
            if (!world.event_parms(o, call.c_str(), fill, read)) return std::fprintf(stderr, "%s: no such function\n", call.c_str()), 1;
            std::vector<ui::Field> fields;
            ui::provider(o).fields(runtime, o, fields);
            for (const auto& one : fields) out += "\t" + one.name + ":" + std::to_string(int(one.type));
            std::printf("fields%s\n", out.c_str());
        }
    }
    return 0;
}

}  // namespace amr
