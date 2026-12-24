// Random level sequences for tools/kismet_bench/graphs.py: what our scheduler and our actions do with each of them, so
// that the PC program can run the same ones. ME_KISMET_GRAPHS=OUT,SEED,COUNT[,WORD...] asks for the file. `flat` leaves
// out the sequences inside a sequence, `start` the Stop and Pause of a Delay, `once` the links back to an earlier action, and `sound`
// puts in actions that play a sound. ME_KISMET_MAPS names the map whose actors are the targets.
#include <algorithm>
#include <array>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/instance.h"
#include "core/kismet.h"
#include "core/matinee.h"
#include "core/particle_life.h"
#include "core/me_campaign.h"
#include "core/me_fade.h"
#include "core/me_matinee.h"
#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_training.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/player.h"
#include "core/particle_source.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"

using namespace amr;

namespace {

uint32_t bits(float v) {
    uint32_t n;
    std::memcpy(&n, &v, sizeof n);
    return n;
}

std::string short_name(const Class* c) { return names().str(c->name); }

struct Graphs {
    std::FILE* out;
    MeRuntime& rt;
    World& world;
    uint32_t seed;
    bool nested, only_start, once, sound;
    Object* cue = nullptr;
    int graph = 0;
    std::vector<Object*> pool;
    std::set<std::string> told;

    struct Op {
        Object* o;
        std::string type;
        int parent;
    };
    std::vector<Op> ops;

    uint32_t dice(uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    }
    void chain(const Class* c) {
        std::string line;
        for (const Struct* at = c; at; at = at->super) line += "\t" + names().str(at->name);
        if (told.insert(line).second) std::fprintf(out, "chain%s\n", line.c_str());
    }
    apt::Value at(Object* o, const char* name) { return apt::property(o, name); }
    apt::Value resize(const apt::Value& list, int32_t n) {
        array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(list.data)), n, prop_element_stride(prop_inner(list.property)));
        return list;
    }
    template <class T> void put(const apt::Value& to, T value) {
        if (!to.data) throw std::runtime_error("a field is missing");
        std::memcpy(const_cast<uint8_t*>(to.data), &value, sizeof value);
    }
    void flag(const apt::Value& to, bool on) {
        if (!to.data) throw std::runtime_error("a flag is missing");
        bool_set(to.property, const_cast<uint8_t*>(to.data), on);
    }
    void text(const apt::Value& to, const char* s) { str_set(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(to.data)), s); }

    int add(const char* type, int parent) {
        auto* cls = rt.linker.find_class(type);
        if (!cls) throw std::runtime_error(type);
        const int i = int(ops.size());
        Object* outer = parent < 0 ? nullptr : ops[size_t(parent)].o;
        auto* o = rt.vm->new_object(cls, outer, names().make("KG" + std::to_string(graph) + "_" + std::to_string(i)));
        ops.push_back({o, short_name(cls), parent});
        chain(cls);
        if (outer) {
            world.set_object(o, "ParentSequence", outer);
            const auto list = at(outer, "SequenceObjects");
            const int32_t n = list.array().num;
            resize(list, n + 1);
            put(list.element(n), o);
        }
        return i;
    }
    std::string value(Object* o, const char* name) {
        const auto v = at(o, name);
        if (!v.data) throw std::runtime_error(std::string(name) + " is missing in " + o->cls->path());
        if (v.property->pk == PropKind::Bool) return std::to_string(int(v.flag()));
        if (v.property->pk == PropKind::Float) return std::to_string(bits(v.as<float>(PropKind::Float)));
        if (v.property->pk == PropKind::Array) {
            std::string s = "[";
            for (int32_t i = 0; i < v.array().num; ++i) s += (i ? "," : "") + std::to_string(v.element(i).as<int32_t>(PropKind::Int));
            return s;
        }
        return std::to_string(v.as<int32_t>(PropKind::Int));
    }
    std::string fields(const Op& op, bool all) {
        std::string s;
        const auto say = [&](const char* name) { s += std::string("\t") + name + "=" + value(op.o, name); };
        const bool action = op.o->is_a(rt.linker.find_class("Engine.SequenceAction"));
        const bool event = op.o->is_a(rt.linker.find_class("Engine.SequenceEvent"));
        if (op.type == "Sequence") return all ? "\tbEnabled=1" : s;
        if (op.type == "SeqVar_Bool") return s = "\tbValue=" + value(op.o, "bValue");
        if (all) {
            say("bLatentExecution");
            say("bAutoActivateOutputLinks");
            if (action) say("bCallHandler");
            if (op.type == "SeqAct_Delay") say("Duration");
            if (op.type == "SeqAct_Gate") say("AutoCloseCount");
            if (op.type == "SeqAct_PlaySound") say("ExtraDelay"), s += "\tcue=" + std::to_string(int(at(op.o, "PlaySound").object() != nullptr));
            if (op.type == "SeqCond_Increment") say("IncrementAmount"), say("ValueB");
            if (op.type == "SeqAct_Switch") say("IncrementAmount"), say("bLooping"), say("bAutoDisableLinks"), say("LinkCount");
            if (event) say("MaxTriggerCount"), say("ReTriggerDelay");
        }
        if (event) say("bEnabled"), say("TriggerCount");
        else say("bActive"), say("ActivateCount");
        if (op.type == "SeqAct_Delay") say("RemainingTime");
        if (op.type == "SeqAct_Gate") say("bOpen");
        if (op.type == "SeqAct_PlaySound") say("SoundDuration"), say("bStopped");
        if (op.type == "SeqAct_Switch") say("Indices");
        if (op.type == "SeqCond_Increment") say("ValueA");
        return s;
    }
    std::string impulses(Object* o) {
        std::string s;
        for (const char* list : {"InputLinks", "OutputLinks"}) {
            for (int32_t i = 0; i < at(o, list).array().num; ++i) {
                const auto link = at(o, list).element(i);
                s += std::to_string(int(link.field("bHasImpulse").flag()) + 2 * int(link.field("bDisabled").flag()));
            }
            s += ".";
        }
        return s;
    }

    void fill(int seq, int depth) {
        static const char* const types[] = {"Engine.SeqAct_Toggle", "Engine.SeqAct_Toggle", "Engine.SeqAct_Delay", "Engine.SeqAct_Delay",
                                            "Engine.SeqAct_Switch", "Engine.SeqAct_Gate", "Engine.SeqCond_Increment", "Engine.SeqCond_CompareBool"};
        const int events = 1 + int(dice(3));
        for (int i = 0; i < events; ++i) add("Engine.SeqEvent_RemoteEvent", seq);
        if (depth) {
            for (int i = 1 + int(dice(2)); i-- > 0;) add("Engine.SeqEvent_SequenceActivated", seq);
            for (int i = 1 + int(dice(2)); i-- > 0;) add("Engine.SeqAct_FinishSequence", seq);
        }
        for (int i = 2 + int(dice(6)); i-- > 0;) add(sound && dice(2) ? "Engine.SeqAct_PlaySound" : types[dice(8)], seq);
        for (int i = 1 + int(dice(2)); i-- > 0;) add("Engine.SeqVar_Bool", seq);
        if (nested && depth < 2)
            for (int i = depth ? int(dice(4) == 0) : int(dice(3)); i-- > 0;) {
                const int child = add("Engine.Sequence", seq);
                fill(child, depth + 1);
            }
    }
    std::vector<int> of(int parent, const std::set<std::string>& types) {
        std::vector<int> found;
        for (size_t i = 0; i < ops.size(); ++i)
            if (ops[i].parent == parent && types.count(ops[i].type)) found.push_back(int(i));
        return found;
    }
    float delay() { return dice(6) ? 0.f : float(1 + dice(8)) / 32.f; }

    void set_up(int i) {
        auto& op = ops[size_t(i)];
        auto* o = op.o;
        if (op.type == "SeqVar_Bool") return put(at(o, "bValue"), int32_t(dice(2)));
        int inputs = 1, outputs = 1 + int(dice(2));
        if (op.type == "Sequence") {
            inputs = i ? 1 + int(dice(2)) : 0;
            outputs = i ? 1 + int(dice(2)) : 0;
            flag(at(o, "bEnabled"), true);
        } else if (op.type.rfind("SeqEvent", 0) == 0) {
            inputs = 0;
            flag(at(o, "bEnabled"), true);
            put(at(o, "MaxTriggerCount"), int32_t(op.type == "SeqEvent_SequenceActivated" ? dice(4) : 0));
            put(at(o, "ReTriggerDelay"), 0.f);
        } else if (op.type == "SeqAct_Toggle" || op.type == "SeqAct_Delay") {
            inputs = 3;
        } else if (op.type == "SeqAct_Gate") {
            inputs = 4;
        } else if (op.type == "SeqAct_PlaySound") {
            inputs = 2, outputs = 3;
            put(at(o, "ExtraDelay"), float(dice(8)) / 16.f);
            put(at(o, "PlaySound"), dice(8) ? cue : nullptr);  // a cue without a wave: the extra time is all it has
        } else if (op.type == "SeqCond_Increment") {
            outputs = 5;
        } else if (op.type == "SeqCond_CompareBool") {
            outputs = 2;
        } else if (op.type == "SeqAct_Switch") {
            outputs = 2 + int(dice(3));
        }
        if (op.type == "SeqAct_Delay") put(at(o, "Duration"), float(dice(8)) / 16.f);
        if (op.type == "SeqAct_Gate") flag(at(o, "bOpen"), dice(2)), put(at(o, "AutoCloseCount"), int32_t(dice(4)));
        if (op.type == "SeqCond_Increment") put(at(o, "ValueB"), int32_t(1 + dice(9))), put(at(o, "IncrementAmount"), int32_t(1));
        if (op.type == "SeqAct_Switch") {
            flag(at(o, "bLooping"), dice(2));
            flag(at(o, "bAutoDisableLinks"), dice(5) == 0);
            put(at(o, "IncrementAmount"), int32_t(dice(3)));
            put(at(o, "LinkCount"), int32_t(outputs));
            put(resize(at(o, "Indices"), 1).element(0), int32_t(1 + dice(uint32_t(outputs))));
        }
        resize(at(o, "VariableLinks"), 0);
        resize(at(o, "EventLinks"), 0);
        resize(at(o, "InputLinks"), inputs);
        resize(at(o, "OutputLinks"), outputs);
        if (op.type == "SeqAct_Toggle" || op.type == "SeqCond_CompareBool") {
            const auto link = resize(at(o, "VariableLinks"), 1).element(0);
            text(link.field("LinkDesc"), "Bool");
            const auto vars = of(op.parent, {"SeqVar_Bool"});
            const auto list = resize(link.field("LinkedVariables"), int32_t(dice(uint32_t(vars.size()) + 1)));
            for (int32_t k = 0; k < list.array().num; ++k) put(list.element(k), ops[size_t(vars[size_t(k)])].o);
        }
        if (op.type == "SeqAct_Toggle") {
            const auto events = of(op.parent, {"SeqEvent_RemoteEvent"});
            const auto link = resize(at(o, "EventLinks"), 1).element(0);
            const auto list = resize(link.field("LinkedEvents"), dice(3) == 0);
            for (int32_t k = 0; k < list.array().num; ++k) put(list.element(k), ops[size_t(events[dice(uint32_t(events.size()))])].o);
            const auto targets = resize(at(o, "Targets"), pool.empty() ? 0 : int32_t(dice(4)));
            for (int32_t k = 0; k < targets.array().num; ++k) put(targets.element(k), dice(8) ? pool[dice(uint32_t(pool.size()))] : nullptr);
        }
    }
    void tell(int i) {
        auto& op = ops[size_t(i)];
        const auto id = [&](const Object* o) {
            for (size_t k = 0; k < ops.size(); ++k)
                if (ops[k].o == o) return int(k);
            return -1;
        };
        std::fprintf(out, "op\t%d\t%s\t%d%s\n", i, op.type.c_str(), op.parent, fields(op, true).c_str());
        if (op.type == "SeqVar_Bool") return;
        for (const char* list : {"InputLinks", "OutputLinks"})
            for (int32_t k = 0; k < at(op.o, list).array().num; ++k) {
                const auto link = at(op.o, list).element(k);
                std::fprintf(out, "link\t%d\t%s\t%d\t%u\t%d", i, list, int(link.field("bDisabled").flag()),
                             bits(link.field("ActivateDelay").as<float>(PropKind::Float)), id(link.field("LinkedOp").object()));
                if (const auto to = link.field("Links"); to.data)
                    for (int32_t n = 0; n < to.array().num; ++n)
                        std::fprintf(out, "\t%d\t%d", id(to.element(n).field("LinkedOp").object()),
                                     to.element(n).field("InputLinkIdx").as<int32_t>(PropKind::Int));
                std::fprintf(out, "\n");
            }
        const auto row = [&](const char* kind, const apt::Value& list, auto&& number) {
            std::fprintf(out, "%s\t%d", kind, i);
            for (int32_t k = 0; k < list.array().num; ++k) std::fprintf(out, "\t%d", number(list.element(k).object()));
            std::fprintf(out, "\n");
        };
        if (at(op.o, "VariableLinks").array().num) row("vars", at(op.o, "VariableLinks").element(0).field("LinkedVariables"), id);
        if (at(op.o, "EventLinks").array().num) row("events", at(op.o, "EventLinks").element(0).field("LinkedEvents"), id);
        if (op.type == "SeqAct_Toggle")
            row("targets", at(op.o, "Targets"), [&](const Object* o) {
                for (size_t k = 0; k < pool.size(); ++k)
                    if (pool[k] == o) return int(k);
                return -1;
            });
    }

    // The actors of the map, two of each class, a pawn and its controller, and what the scripts say of their handler.
    void actors() {
        std::map<const Class*, int> seen;
        const auto take = [&](Object* o) {
            if (o && std::find(pool.begin(), pool.end(), o) == pool.end()) pool.push_back(o);
        };
        for (auto* o : world.actors())
            if (o && o->props && world.is_live(o) && ++seen[o->cls] <= 2 && !o->is_a(rt.linker.find_class("Engine.Info"))) take(o);
        for (const char* type : {"Engine.PlayerController", "TdGame.TdPlayerPawn", "Engine.Pawn", "Engine.AIController"}) {
            auto* o = rt.vm->new_object(rt.linker.find_class(type), world.world_info()->outer, names().make(std::string("KGPool_") + short_name(rt.linker.find_class(type))));
            pool.push_back(o);
        }
        const size_t n = pool.size();
        world.set_object(pool[n - 3], "Controller", pool[n - 4]);
        world.set_object(pool[n - 4], "Pawn", pool[n - 3]);
        std::set<const Class*> asked;
        auto* toggle = rt.linker.find_class("Engine.SeqAct_Toggle");
        for (size_t i = 0; i < n; ++i) {
            auto* o = pool[i];
            chain(o->cls);
            const auto who = [&](const char* name) {
                const auto v = at(o, name);
                if (v.data)
                    for (size_t k = 0; k < n; ++k)
                        if (pool[k] == v.object()) return int(k);
                return -1;
            };
            const bool controller = o->is_a(rt.linker.find_class("Engine.Controller"));
            std::fprintf(out, "pool\t%zu\t%s\t%d\t%d\n", i, short_name(o->cls).c_str(),
                         controller ? who("Pawn") : o->is_a(world.pawn_class()) ? who("Controller") : -1, int(!world.is_live(o)));
            if (!asked.insert(o->cls).second) continue;
            auto* fn = rt.vm->find_function(o, names().make("OnToggle"));
            if (!fn) continue;
            int count = 0;
            const Property* parm = nullptr;
            for (auto* p : fn->own_props)
                if (p->prop_flags & CPF_Parm && !count++) parm = p;
            const auto* cls = parm && parm->pk == PropKind::Object && parm->ref && parm->ref->kind == ObjKind::Class ? static_cast<const Class*>(parm->ref) : nullptr;
            if (cls) chain(cls);
            std::fprintf(out, "function\t%s\t%d\t%s\n", short_name(o->cls).c_str(), count, cls ? short_name(cls).c_str() : "-");
        }
        (void)toggle;
    }

    void one() {
        ++graph;
        ops.clear();
        std::fprintf(out, "graph\t%d\n", graph);
        add("Engine.Sequence", -1);
        fill(0, 0);
        for (size_t i = 0; i < ops.size(); ++i) set_up(int(i));
        for (size_t i = 0; i < ops.size(); ++i) {
            auto& op = ops[i];
            if (op.type == "SeqVar_Bool") continue;
            std::vector<int> next;
            for (size_t k = 0; k < ops.size(); ++k)
                if (ops[k].parent == op.parent && (!once || k > i) && at(ops[k].o, "InputLinks").data && at(ops[k].o, "InputLinks").array().num) next.push_back(int(k));
            const auto inner = of(int(i), {"SeqEvent_SequenceActivated"}), ends = of(int(i), {"SeqAct_FinishSequence"});
            for (const char* list : {"InputLinks", "OutputLinks"})
                for (int32_t k = 0; k < at(op.o, list).array().num; ++k) {
                    const auto link = at(op.o, list).element(k);
                    flag(link.field("bDisabled"), dice(12) == 0);
                    put(link.field("ActivateDelay"), delay());
                    const auto& hooks = list[0] == 'I' ? inner : ends;
                    if (op.type == "Sequence" && !hooks.empty()) put(link.field("LinkedOp"), ops[size_t(hooks[size_t(k) % hooks.size()])].o);
                    if (const auto to = link.field("Links"); to.data) {
                        resize(to, next.empty() ? 0 : int32_t(dice(4) ? 1 + dice(2) : 0));
                        for (int32_t n = 0; n < to.array().num; ++n) {
                            auto* target = ops[size_t(next[dice(uint32_t(next.size()))])].o;
                            put(to.element(n).field("LinkedOp"), target);
                            put(to.element(n).field("InputLinkIdx"), only_start && short_name(target->cls) == "SeqAct_Delay" ? 0 : int32_t(dice(uint32_t(at(target, "InputLinks").array().num))));
                        }
                    }
                }
        }
        for (size_t i = 0; i < ops.size(); ++i) tell(int(i));
        Kismet k(rt.linker, *rt.vm, world);
        k.register_natives();
        k.set_trace(true);
        std::string why;
        if (!k.adopt_sequence(ops[0].o, &why)) throw std::runtime_error(why);
        std::vector<int> events;
        for (size_t i = 0; i < ops.size(); ++i)
            if (ops[i].type == "SeqEvent_RemoteEvent") events.push_back(int(i));
        for (int step = 0; step < 14; ++step) {
            const_cast<std::vector<std::pair<int, std::string>>&>(k.trace_lines()).clear();  // it holds a limited number
            for (int n = step % 3 ? int(dice(4) == 0) : 1 + int(dice(3)); n-- > 0;) {
                const int e = events[dice(uint32_t(events.size()))];
                std::vector<int> some;
                const bool all = dice(3) != 0;
                if (!all) some.push_back(int(dice(uint32_t(at(ops[size_t(e)].o, "OutputLinks").array().num))));
                std::fprintf(out, "fire\t%d\t%d", e, all ? -1 : some[0]);
                const bool ran = k.activate_event(ops[size_t(e)].o, nullptr, nullptr, all ? nullptr : &some);
                std::fprintf(out, "\t%d\n", int(ran));
            }
            const float dt = float(1 + dice(6)) / 64.f;
            k.tick(dt);
            std::fprintf(out, "tick\t%u\norder", bits(dt));
            for (const auto& entry : k.trace_lines()) {
                const auto& t = entry.second;
                if (const auto h = t.find(" handler "); h != std::string::npos) {
                    for (size_t p = 0; p < pool.size(); ++p)
                        if (const auto path = pool[p]->path(); t.size() > path.size() && !t.compare(t.size() - path.size() - 1, std::string::npos, " " + path)) {
                            std::fprintf(out, "\t>%zu", p);
                            break;
                        }
                } else if (t.find(" activate ") != std::string::npos) {
                    const auto g = t.find(" KG");
                    if (g == std::string::npos) continue;
                    std::fprintf(out, "\t%d", std::atoi(t.c_str() + t.find('_', g) + 1));
                }
            }
            std::fprintf(out, "\n");
            for (size_t i = 0; i < ops.size(); ++i) {
                std::fprintf(out, "is\t%zu%s", i, fields(ops[i], false).c_str());
                if (ops[i].type != "SeqVar_Bool") std::fprintf(out, "\tlinks=%s", impulses(ops[i].o).c_str());
                std::fprintf(out, "\n");
            }
        }
    }
};

// One map alone, with the scripts of the game.
struct Map {
    MeRuntime rt;
    std::unique_ptr<World> world;
    Map(const std::string& map, const std::string& data, const std::string& plain) {
        std::string why;
        auto wanted = campaign::chapter_packages(campaign::chapter_for_map("Escape_p")->zones.front());
        wanted.resize(8);  // the scripts and the start-up package
        wanted.push_back(map);
        for (const auto& name : wanted) {
            auto p = Package::load_file(plain + "/" + name + ".upk", Package::Mode::kStream, &why);
            if (!p) p = Package::load_file(data + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
            if (!p) throw std::runtime_error(name + ": " + why);
            rt.linker.add_package(std::move(p));
        }
        rt.linker.link();
        if (!load_pc_config(data + "/game", "INT", &rt.config, &why)) throw std::runtime_error(why);
        instantiate_all(rt.linker, &rt.instances, [&] { rt.applied = apply_config(rt.linker, rt.config, rt.config); });
        (void)take_native_export_errors();  // a map alone misses the meshes and sounds of its neighbours
        rt.vm = std::make_unique<Vm>(rt.linker);
        rt.vm->register_core_natives();
        world = std::make_unique<World>(rt.linker, *rt.vm);
        rt.vm->world = world.get();
        if (!world->adopt_levels({map}, &why)) throw std::runtime_error(map + ": " + why);
        register_kismet_natives(*rt.vm, *world);
        world->register_natives();
        register_engine_actor_natives(*rt.vm, *world);
        register_anim_natives(*rt.vm, *world);
        register_me_pc_startup_natives(*rt.vm);
        register_me_gameplay_natives(*rt.vm);
        register_me_player_natives(*rt.vm);
        register_me_parkour_natives(*world, *rt.vm);
    }
};

}  // namespace

TEST(me_kismet_graphs_for_the_pc_bench) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *wish = std::getenv("ME_KISMET_GRAPHS");
    if (!data || !plain || !wish) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_KISMET_GRAPHS");
        return;
    }
    std::vector<std::string> words;
    std::istringstream list(wish);
    for (std::string word; std::getline(list, word, ',');) words.push_back(word);
    CHECK(words.size() >= 3);
    const char* maps = std::getenv("ME_KISMET_MAPS");
    Map map(maps ? maps : "Escape_Off-R1_Spt", data, plain);
    std::FILE* out = std::fopen(words[0].c_str(), "w");
    CHECK(out);
    const auto has = [&](const char* word) { return std::find(words.begin() + 3, words.end(), word) != words.end(); };
    Graphs graphs{out, map.rt, *map.world, uint32_t(std::strtoul(words[1].c_str(), nullptr, 10)), !has("flat"), has("start"), has("once"), has("sound")};
    graphs.cue = map.rt.vm->new_object(map.rt.linker.find_class("Engine.SoundCue"), map.world->world_info()->outer, names().make("KG_Cue"));
    graphs.actors();
    for (int n = std::atoi(words[2].c_str()); n-- > 0;) graphs.one();
    std::fclose(out);
}

// The last scene of the canals: its director fades the camera of the player to black in 3 of its 10 seconds.
TEST(me_scene_fades_the_camera_of_the_player) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Stormdrain_Std_Spt";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& k = *w.kismet();
    auto& lk = map.rt.linker;
    Object *track = nullptr, *scene = nullptr;
    for (auto* o : lk.objects())
        if (o && o->props && o->package && o->package->name() == name && o->is_a(lk.find_class("Engine.InterpTrackFade"))) track = o;
    CHECK(track);
    if (!track) return;
    for (auto* o : lk.objects()) {
        if (!o || !o->props || !o->is_a(lk.find_class("Engine.SeqAct_Interp"))) continue;
        const auto links = apt::property(o, "VariableLinks");
        for (int i = 0; i < links.array().num; ++i) {
            const auto vars = links.element(i).field("LinkedVariables");
            for (int j = 0; j < vars.array().num; ++j)
                if (vars.element(j).object() == track->outer->outer) scene = o;
        }
    }
    auto* pc = map.rt.vm->new_object(lk.find_class("TdGame.TdPlayerController"), w.world_info()->outer, names().make("Fade_PC"));
    auto* camera = map.rt.vm->new_object(lk.find_class("Engine.Camera"), w.world_info()->outer, names().make("Fade_Camera"));
    CHECK(scene && pc && camera);
    if (!scene || !pc || !camera) return;
    w.set_object(pc, "PlayerCamera", camera);
    LocalPlayer player(w, *map.rt.vm);
    std::string why;
    (void)player.create(pc, &why);  // no game: only the link to the controller counts here
    w.set_object(pc, "PlayerCamera", camera);
    w.set_local_player(&player);
    CHECK(k.initialize({name}, &why));
    CHECK(player.controller() == pc);
    CHECK_EQ(me_camera_fade(w).amount, 0.f);
    CHECK(k.activate_input(scene, 0));
    const float rate = w.get_float(scene, "PlayRate");
    const auto run = [&](int ticks) {  // thirtieths of a second of the scene
        for (; ticks > 0; --ticks) k.tick(1.f / 30 / rate);
        return me_camera_fade(w);
    };
    CHECK_NEAR(run(45).amount, .5f, .02f);
    const auto black = run(60);
    CHECK_EQ(black.amount, 1.f);
    for (float c : black.color) CHECK_EQ(c, 0.f);
    CHECK_EQ(run(180).amount, 1.f);  // it stays to the end of the scene
    CHECK_EQ(run(30).amount, 0.f);
    CHECK(!w.get_bool(camera, "bEnableFading"));
}

// Lights, fogs, materials and particles that a scene moves. Each scene of these maps with such a track runs alone, and at three
// moments each actor of the group must hold the value of the curve.
TEST(me_scenes_move_components_materials_and_particles) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const struct { const char* map; int lights, scalars, vectors, particles; } maps[] = {
        {"Subway_Train_Spt", 11, 2, 0, 0}, {"Subway_FanP_Spt", 5, 4, 0, 0}, {"Subway_NxtPlat_Spt", 1, 0, 0, 0}, {"Stormdrain_StdE_Spt", 0, 1, 0, 0},
        {"Factory_Facto_Spt", 0, 0, 2, 0}, {"Scraper_Roof-Mill_Spt", 1, 0, 1, 0}, {"Edge_Pt1_Spt", 0, 0, 0, 12}};
    for (const auto& want : maps) {
        const std::string name = want.map;
        if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
            amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
            return;
        }
        Map map(name, data, plain);
        auto& w = *map.world;
        auto& k = *w.kismet();
        auto& lk = map.rt.linker;
        w.enable_particle_life({});
        MeNativeState state;
        map.rt.vm->me_state = &state;
        std::string why;
        CHECK(k.initialize({name}, &why));
        int lights = 0, scalars = 0, vectors = 0, particles = 0, wrong = 0;
        const auto is = [&](Object* o, const char* cls) { return o && o->is_a(lk.find_class(cls)); };
        const auto parameter = [&](Object* o, const char* list, const char* name_field, const char* value_field, Name wish, size_t size) {
            std::array<float, 4> out{-77.f, 0.f, 0.f, 0.f};
            const auto rows = apt::property(o, list);
            for (int i = 0; i < rows.array().num; ++i)
                if (rows.element(i).field(name_field).as<Name>(PropKind::Name) == wish) std::memcpy(out.data(), rows.element(i).field(value_field).data, size);
            return out;
        };
        std::vector<Object*> scenes;
        for (auto* o : lk.objects())
            if (o && o->props && o->package && o->package->name() == name && is(o, "Engine.SeqAct_Interp")) scenes.push_back(o);
        for (auto* scene : scenes) {
            struct Moved { Object *track, *actor; };
            std::vector<Moved> moved;
            Object* clock = nullptr;
            const auto links = apt::property(scene, "VariableLinks");
            for (int i = 0; i < links.array().num; ++i)
                for (int j = 0; j < links.element(i).field("LinkedVariables").array().num; ++j)
                    if (auto* o = links.element(i).field("LinkedVariables").element(j).object(); is(o, "Engine.InterpData")) clock = o;
            const auto groups = apt::property(clock, "InterpGroups");
            const auto actors = me_group_actors(scene);
            for (int i = 0; clock && i < groups.array().num; ++i) {
                auto* group = groups.element(i).object();
                std::string key = names().str(apt::property(group, "GroupName").as<Name>(PropKind::Name));
                for (char& c : key) c = char(std::tolower(c));
                const auto found = actors.find(key);
                const auto tracks = apt::property(group, "InterpTracks");
                for (int j = 0; found != actors.end() && j < tracks.array().num; ++j) {
                    auto* track = tracks.element(j).object();
                    const bool light = is(track, "Engine.InterpTrackFloatProp") && names().str(w.get_name(track, "PropertyName")).find("Component0.") != std::string::npos;
                    if (light || is(track, "Engine.InterpTrackColorProp") || is(track, "Engine.InterpTrackFloatMaterialParam") ||
                        is(track, "Engine.InterpTrackVectorMaterialParam") || is(track, "Engine.InterpTrackFloatParticleParam"))
                        for (auto* actor : found->second) if (actor->path().rfind(name, 0) == 0) moved.push_back({track, actor});
                }
            }
            if (moved.empty()) continue;
            w.set_bool(scene, "bLooping", false);
            CHECK(k.activate_input(scene, 0));
            const float length = w.get_float(clock, "InterpLength"), rate = w.get_float(scene, "PlayRate");
            for (int part = 0; part < 3; ++part) {
                for (int step = 0; step < 20; ++step) k.tick(length * .33f / 20 / rate);
                const float at = w.get_float(scene, "Position");
                for (const auto& m : moved) {
                    const auto& scene_eval = *k.matinee();
                    if (is(m.track, "Engine.InterpTrackFloatProp") || is(m.track, "Engine.InterpTrackColorProp")) {
                        const std::string property = names().str(w.get_name(m.track, "PropertyName"));
                        const std::string field = property.substr(property.find('.') + 1);
                        auto* component = w.get_object(m.actor, is(m.actor, "Engine.HeightFog") ? "Component" : "LightComponent");
                        CHECK(component);
                        if (!component) continue;
                        if (is(m.track, "Engine.InterpTrackFloatProp")) {
                            wrong += w.get_float(component, field.c_str()) != scene_eval.eval_float_curve(m.track, "FloatTrack", at);
                        } else {
                            const Vec3 v = scene_eval.eval_vector_curve(m.track, "VectorTrack", at);
                            const auto color = apt::property(component, field.c_str());
                            wrong += color.field("R").as<uint8_t>(PropKind::Byte) != me_colour_byte(v.x) || color.field("G").as<uint8_t>(PropKind::Byte) != me_colour_byte(v.y) ||
                                     color.field("B").as<uint8_t>(PropKind::Byte) != me_colour_byte(v.z);
                        }
                        lights += part == 0;
                    } else if (is(m.track, "Engine.InterpTrackFloatParticleParam")) {
                        const auto got = parameter(w.get_object(m.actor, "ParticleSystemComponent"), "InstanceParameters", "Name", "Scalar", w.get_name(m.track, "ParamName"), 4);
                        wrong += got[0] != scene_eval.eval_float_curve(m.track, "FloatTrack", at);
                        particles += part == 0;
                    } else {
                        const bool scalar = is(m.track, "Engine.InterpTrackFloatMaterialParam");
                        const auto got = parameter(w.get_object(m.actor, "MatInst"), scalar ? "ScalarParameterValues" : "VectorParameterValues", "ParameterName", "ParameterValue",
                                                   w.get_name(m.track, "ParamName"), scalar ? 4 : 16);
                        const Vec3 v = scalar ? Vec3{scene_eval.eval_float_curve(m.track, "FloatTrack", at)} : scene_eval.eval_vector_curve(m.track, "VectorTrack", at);
                        wrong += got[0] != v.x || (!scalar && (got[1] != v.y || got[2] != v.z || got[3] != 1.f));
                        (scalar ? scalars : vectors) += part == 0;
                    }
                }
            }
        }
        std::printf("    %s: %d lights, %d scalars, %d vectors, %d particles, %d wrong\n", name.c_str(), lights, scalars, vectors, particles, wrong);
        CHECK_EQ(wrong, 0);
        CHECK(lights >= want.lights && scalars >= want.scalars && vectors >= want.vectors && particles >= want.particles);
    }
}

// 0x00e4f380 gives a place in the scene to each actor of a group, not to the first alone.
TEST(me_scene_moves_every_actor_of_a_group) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    for (const std::string name : {"Subway_Stat-Plat_Spt", "Factory_Facto_Spt", "Scraper_Roof-Mill_Spt", "Subway_FanP_Spt"}) {
        if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
            amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
            return;
        }
        Map map(name, data, plain);
        auto& w = *map.world;
        auto& lk = map.rt.linker;
        std::string why;
        CHECK(w.kismet()->initialize({name}, &why));
        int groups = 0, still = 0;
        std::vector<Object*> scenes;
        for (auto* o : lk.objects())
            if (o && o->props && o->is_a(lk.find_class("Engine.SeqAct_Interp")) && o->path().rfind(name, 0) == 0) scenes.push_back(o);
        for (auto* scene : scenes)
            for (const auto& [key, actors] : me_group_actors(scene)) {
                if (actors.size() < 2) continue;
                bool movers = true;
                for (auto* a : actors) movers &= a->is_a(lk.find_class("Engine.InterpActor"));
                if (!movers) continue;
                std::vector<std::pair<Vec3, Rot3>> before;
                std::vector<bool> moved(actors.size());
                for (auto* a : actors) before.push_back({w.get_vec(a, "Location"), w.get_rot(a, "Rotation")});
                w.kismet()->activate_input(scene, 0);
                for (int i = 0; i < 30; ++i) {
                    w.kismet()->tick(1.f / 30);
                    for (size_t a = 0; a < actors.size(); ++a) {
                        const Vec3 at = w.get_vec(actors[a], "Location");
                        const Rot3 turn = w.get_rot(actors[a], "Rotation");
                        moved[a] = moved[a] || std::memcmp(&at, &before[a].first, sizeof at) || std::memcmp(&turn, &before[a].second, sizeof turn);
                    }
                }
                w.kismet()->activate_input(scene, 2);
                w.kismet()->tick(1.f / 30);
                ++groups;
                for (size_t a = 1; a < actors.size(); ++a) still += moved[a] != moved[0];
            }
        std::printf("    %s: %d groups of several movers, %d actors stay behind\n", name.c_str(), groups, still);
        CHECK(groups > 0);
        CHECK_EQ(still, 0);
    }
}

// WorldInfo.ControllerList and PawnList of the PC take each newcomer in front (0x00b83040, 0x00b85420) and its loops walk
// them from there (0x00eef040, 0x00eef2d0), so the newest guard near enough answers for a voice.
TEST(me_the_newest_controller_comes_first) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    const std::string name = "Stormdrain_Std_Spt";
    if (!data || !plain || !std::filesystem::exists(std::string(plain) + "/" + name + ".upk")) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN with %s", name.c_str());
        return;
    }
    Map map(name, data, plain);
    auto& w = *map.world;
    auto& lk = map.rt.linker;
    std::vector<Object*> minds, bodies;
    std::string why;
    for (int i = 0; i < 3; ++i) {
        bodies.push_back(w.spawn(lk.find_class("TdGame.TdPawn"), nullptr, {}, {100.f * i, 0, 0}, {}, nullptr, &why));
        minds.push_back(w.spawn(lk.find_class("TdGame.TdAIController"), nullptr, {}, {}, {}, nullptr, &why));
        CHECK(bodies.back() && minds.back());
        if (!bodies.back() || !minds.back()) {
            std::printf("    %s\n", why.c_str());
            return;
        }
        w.set_object(minds.back(), "Pawn", bodies.back());
    }
    const std::vector<Object*> newest(minds.rbegin(), minds.rend()), pawns(bodies.rbegin(), bodies.rend());
    CHECK(w.controller_list() == newest);
    CHECK(w.pawn_list() == pawns);
    auto* manager = map.rt.vm->new_object(lk.find_class("TdGame.TdAIVoiceOverManager"), w.world_info()->outer, names().make("Voices"));
    w.set_float(manager, "FriendsNearDistance", 1000.f);
    const auto friend_of = [&] {
        Object* found = nullptr;
        CHECK(w.event_parms(manager, "FindFriendWithVoice", [&](Function* fn, uint8_t* p) {
            std::memcpy(p + fn->find_prop(names().make("Bot"))->offset, &bodies[0], sizeof(Object*));
        }, [&](Function* fn, const uint8_t* p) {
            std::memcpy(&found, p + fn->find_prop(names().make("ReturnValue"))->offset, sizeof found);
        }));
        return found;
    };
    CHECK(friend_of() == bodies[2]);
    w.set_vec(bodies[2], "Location", {5000.f, 0, 0});  // too far: the one before
    CHECK(friend_of() == bodies[1]);
    w.destroy(minds[1]);
    CHECK(w.controller_list() == std::vector<Object*>({minds[2], minds[0]}));
    CHECK(friend_of() == bodies[0]);
}

// The order of the actions of real maps, to compare two builds: each event alone, then all of them in one tick.
// ME_KISMET_ORDER names the folder that receives one file for each map of ME_KISMET_MAPS.
TEST(me_kismet_order_of_real_maps) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *folder = std::getenv("ME_KISMET_ORDER"),
               *maps = std::getenv("ME_KISMET_MAPS");
    if (!data || !plain || !folder || !maps) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN, ME_KISMET_MAPS and ME_KISMET_ORDER");
        return;
    }
    std::istringstream list(maps);
    for (std::string name; std::getline(list, name, ',');) {
        Map map(name, data, plain);
        auto& k = *map.world->kismet();
        std::string why;
        if (!k.initialize({name}, &why)) {
            std::printf("    %s: %s\n", name.c_str(), why.c_str());
            continue;
        }
        std::FILE* out = std::fopen((std::string(folder) + "/" + name + ".txt").c_str(), "w");
        CHECK(out);
        std::vector<Object*> events;
        for (auto* o : map.rt.linker.objects())
            if (o && o->props && o->package && o->package->name() == name && o->is_a(map.rt.linker.find_class("Engine.SequenceEvent"))) events.push_back(o);
        k.set_trace(true);
        auto& lines = const_cast<std::vector<std::pair<int, std::string>>&>(k.trace_lines());
        double spent = 0;
        int steps = 0;
        const auto play = [&](const std::string& what, int ticks) {
            for (int tick = 0; tick < ticks; ++tick) {
                const auto began = std::chrono::steady_clock::now();
                k.tick(1.f / 30.f);
                spent += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - began).count();
                ++steps;
                for (const auto& [frame, text] : lines) {
                    (void)frame;
                    if (const auto at = text.find(" activate "); at != std::string::npos)
                        std::fprintf(out, "%s\t%d\t%s\n", what.c_str(), tick, text.c_str() + at + 10);
                }
                lines.clear();
            }
        };
        for (size_t i = 0; i < events.size(); ++i) {
            core_natives_seed(uint32_t(i) + 1);  // the draws of one event do not move those of the next
            k.activate_event(events[i], nullptr, nullptr);
            play(std::to_string(i) + " " + names().str(events[i]->cls->name), 45);
        }
        core_natives_seed(1);
        for (auto* event : events) k.activate_event(event, nullptr, nullptr);
        play("all", 90);
        std::fclose(out);
        std::printf("    %s %zu events, %.2f us for each tick\n", name.c_str(), events.size(), spent / std::max(steps, 1));
    }
}
