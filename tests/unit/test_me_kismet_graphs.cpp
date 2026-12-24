// Random level sequences for tools/kismet_bench/graphs.py: what our scheduler and our actions do with each of them, so
// that the PC program can run the same ones. ME_KISMET_GRAPHS=OUT,SEED,COUNT[,WORD...] asks for the file. `flat` leaves
// out the sequences inside a sequence, `start` the Stop and Pause of a Delay, `once` the links back to an earlier action.
// `chance` adds the RandomSwitch, the random float of a DelaySwitch and the events at a distance: both sides draw from the
// same start for each sequence. `more` adds the DelaySwitch, the CompareFloat and the ForceMaterialMipsResident.
// `scene` adds the Matinee, without tracks: its inputs, its clock and its outputs. ME_KISMET_MAPS names the map whose actors are the targets.
#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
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
#include "core/me_campaign.h"
#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_training.h"
#include "core/me_world.h"
#include "core/natives_engine.h"
#include "core/package.h"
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
    bool nested, only_start, once, more, chance, scene;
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
        if (op.type == "SeqVar_Int") return s = "\tIntValue=" + value(op.o, "IntValue");
        if (op.type == "SeqVar_RandomFloat") return s = (all ? "\tMin=" + value(op.o, "Min") + "\tMax=" + value(op.o, "Max") : "") + "\tFloatValue=" + value(op.o, "FloatValue");
        if (op.type == "InterpData") return s = "\tInterpLength=" + value(op.o, "InterpLength");
        if (op.type == "SeqVar_Float") return s = "\tFloatValue=" + value(op.o, "FloatValue");
        if (all) {
            say("bLatentExecution");
            say("bAutoActivateOutputLinks");
            if (action) say("bCallHandler");
            if (op.type == "SeqAct_Delay") say("Duration");
            if (op.type == "SeqAct_Gate") say("AutoCloseCount");
            if (op.type == "SeqCond_Increment") say("IncrementAmount"), say("ValueB");
            if (op.type == "SeqAct_ActivateRemoteEvent" || op.type == "SeqEvent_RemoteEvent") s += "\tEventName=" + names().str(at(op.o, "EventName").as<Name>(PropKind::Name));
            if (op.type == "SeqAct_RandomSwitch") say("bLooping"), say("bAutoDisableLinks");
            if (op.type == "SeqAct_Switch") say("IncrementAmount"), say("bLooping"), say("bAutoDisableLinks"), say("LinkCount");
            if (op.type == "SeqAct_ForceMaterialMipsResident") say("ForceDuration");
            if (op.type == "SeqCond_CompareFloat") say("ValueA"), say("ValueB");
            if (op.type == "SeqAct_Interp")
                for (const char* name : {"PlayRate", "ForceStartPosition", "bLooping", "bRewindOnPlay", "bNoResetOnRewind", "bRewindIfAlreadyPlaying", "bForceStartPos"}) say(name);
            if (event) say("MaxTriggerCount"), say("ReTriggerDelay"), say("bPlayerOnly"), say("bClientSideOnly");
        }
        if (event) say("bEnabled"), say("TriggerCount");
        else say("bActive"), say("ActivateCount");
        if (op.type == "SeqAct_Delay" || op.type == "SeqAct_ForceMaterialMipsResident") say("RemainingTime");
        if (op.type == "SeqAct_DelaySwitch") say("CurrentIdx"), say("SwitchDelay"), say("NextLinkTime");
        if (op.type == "SeqAct_Interp") say("Position"), say("bIsPlaying"), say("bPaused"), say("bReversePlayback");
        if (op.type == "SeqAct_Gate") say("bOpen");
        if (op.type == "SeqAct_Switch") say("Indices");
        if (op.type == "SeqAct_RandomSwitch") say("AutoDisabledIndices");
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
        for (int i = 2 + int(dice(6)); i-- > 0;) add(types[dice(8)], seq);
        if (chance) {
            for (int i = 1 + int(dice(2)); i-- > 0;) add("Engine.SeqAct_RandomSwitch", seq);
            for (int i = int(dice(3)); i-- > 0;) add("Engine.SeqAct_ActivateRemoteEvent", seq);
        }
        if (more) {
            for (int i = 1 + int(dice(3)); i-- > 0;) {
                const uint32_t which = dice(6);
                add(which > 1 ? "Engine.SeqAct_DelaySwitch" : which ? "Engine.SeqCond_CompareFloat" : "Engine.SeqAct_ForceMaterialMipsResident", seq);
            }
            for (int i = 0; i < 4; ++i) add(i % 2 ? "Engine.SeqVar_Int" : chance && i ? "Engine.SeqVar_RandomFloat" : "Engine.SeqVar_Float", seq);
        }
        if (scene)
            for (int i = 1 + int(dice(2)); i-- > 0;) {
                const int data = add("Engine.InterpData", seq), op = add("Engine.SeqAct_Interp", seq);
                world.set_object(ops[size_t(op)].o, "InterpData", ops[size_t(data)].o);
            }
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
        if (op.type == "SeqVar_Int") return put(at(o, "IntValue"), int32_t(dice(9)));
        if (op.type == "SeqVar_Float") return put(at(o, "FloatValue"), float(dice(5)) / 32.f);
        if (op.type == "SeqVar_RandomFloat") return put(at(o, "Min"), float(dice(3)) / 32.f), put(at(o, "Max"), float(3 + dice(4)) / 32.f);
        if (op.type == "InterpData") return put(at(o, "InterpLength"), float(1 + dice(12)) / 32.f);
        int inputs = 1, outputs = 1 + int(dice(2));
        if (chance && (op.type == "SeqAct_ActivateRemoteEvent" || op.type == "SeqEvent_RemoteEvent")) {
            static const char* const tags[] = {"KGOne", "KGTwo", "KGThree"};
            put(at(o, "EventName"), names().make(tags[dice(3)]));
        }
        if (op.type == "Sequence") {
            inputs = i ? 1 + int(dice(2)) : 0;
            outputs = i ? 1 + int(dice(2)) : 0;
            flag(at(o, "bEnabled"), true);
        } else if (op.type.rfind("SeqEvent", 0) == 0) {
            inputs = 0;
            flag(at(o, "bEnabled"), true);
            put(at(o, "MaxTriggerCount"), int32_t(op.type == "SeqEvent_SequenceActivated" ? dice(4) : chance ? 1 + dice(5) : 0));
            put(at(o, "ReTriggerDelay"), 0.f);
        } else if (op.type == "SeqAct_Toggle" || op.type == "SeqAct_Delay") {
            inputs = 3;
        } else if (op.type == "SeqAct_Gate") {
            inputs = 4;
        } else if (op.type == "SeqCond_Increment") {
            outputs = 5;
        } else if (op.type == "SeqCond_CompareBool") {
            outputs = 2;
        } else if (op.type == "SeqAct_Switch") {
            outputs = 2 + int(dice(3));
        } else if (op.type == "SeqAct_DelaySwitch") {
            outputs = 1 + int(dice(4));
        } else if (op.type == "SeqAct_RandomSwitch") {
            outputs = 1 + int(dice(4));
            flag(at(o, "bLooping"), dice(2));
            flag(at(o, "bAutoDisableLinks"), dice(3) != 0);
            put(at(o, "LinkCount"), int32_t(outputs));
        } else if (op.type == "SeqCond_CompareFloat") {
            outputs = 5;
            put(at(o, "ValueA"), float(dice(4)) / 8.f);
            put(at(o, "ValueB"), float(dice(4)) / 8.f);
        }
        if (op.type == "SeqAct_Interp") {
            inputs = 5, outputs = 2;
            put(at(o, "PlayRate"), dice(3) ? 1.f : .5f);
            put(at(o, "ForceStartPosition"), float(dice(6)) / 32.f);
            flag(at(o, "bLooping"), dice(5) == 0);
            for (const char* name : {"bRewindOnPlay", "bNoResetOnRewind", "bRewindIfAlreadyPlaying"}) flag(at(o, name), dice(2));
            flag(at(o, "bForceStartPos"), dice(4) == 0);
            flag(at(o, "bClientSideOnly"), false);
            flag(at(o, "bSkipUpdateIfNotVisible"), false);
        }
        if (op.type == "SeqAct_ForceMaterialMipsResident") put(at(o, "ForceDuration"), float(dice(8)) / 16.f);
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
        if (op.type == "SeqAct_DelaySwitch") {
            const auto links = resize(at(o, "VariableLinks"), 2);
            for (int n = 0; n < 2; ++n) {
                text(links.element(n).field("LinkDesc"), n ? "Active Link" : "Delay");
                const auto vars = n ? of(op.parent, {"SeqVar_Int"}) : of(op.parent, {"SeqVar_Float", "SeqVar_RandomFloat"});
                const auto list = resize(links.element(n).field("LinkedVariables"), int32_t(dice(uint32_t(vars.size()) + 1)));
                for (int32_t k = 0; k < list.array().num; ++k) put(list.element(k), ops[size_t(vars[size_t(k)])].o);
            }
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
        if (op.type.rfind("SeqVar", 0) == 0 || op.type == "InterpData") return;
        if (op.type == "SeqAct_Interp") std::fprintf(out, "data\t%d\t%d\n", i, id(at(op.o, "InterpData").object()));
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
        for (int32_t k = 0; k < at(op.o, "VariableLinks").array().num; ++k)
            row(op.type != "SeqAct_DelaySwitch" ? "vars" : k ? "index" : "delay", at(op.o, "VariableLinks").element(k).field("LinkedVariables"), id);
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

    void say_order(const Kismet& k, float dt) {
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
    }
    std::string state(size_t i) {
        std::string s = "is\t" + std::to_string(i) + fields(ops[i], false);
        if (ops[i].type.rfind("SeqVar", 0) != 0 && ops[i].type != "InterpData") s += "\tlinks=" + impulses(ops[i].o);
        return s + "\n";
    }

    // A real sequence, `root`: the same actions, links, delays and numbers. An action that the bench does not have becomes a
    // Toggle without targets, or a Delay of half a second when it is latent; both sides get the same one.
    void real(Object* root) {
        static const std::set<std::string> known{"Sequence", "SeqAct_Toggle", "SeqAct_Delay", "SeqAct_Switch", "SeqAct_Gate", "SeqCond_Increment", "SeqCond_CompareBool",
            "SeqAct_FinishSequence", "SeqEvent_RemoteEvent", "SeqEvent_SequenceActivated", "SeqAct_DelaySwitch", "SeqCond_CompareFloat",
            "SeqAct_RandomSwitch", "SeqAct_ActivateRemoteEvent", "SeqAct_Interp", "SeqVar_Bool", "SeqVar_Int", "SeqVar_Float", "SeqVar_RandomFloat"};
        ++graph;
        ops.clear();
        std::fprintf(out, "graph\t%d\n", graph);
        std::vector<Object*> from;
        std::map<Object*, int> number;
        std::map<std::string, int> instead;
        const auto is = [&](Object* o, const char* type) { return o->is_a(rt.linker.find_class(type)); };
        const std::function<void(Object*, int)> walk = [&](Object* seq, int parent) {
            const int me = add("Engine.Sequence", parent);
            from.push_back(seq), number[seq] = me;
            const auto list = at(seq, "SequenceObjects");
            for (int32_t i = 0; i < list.array().num; ++i) {
                auto* o = list.element(i).object();
                if (!o || !o->props || number.count(o)) continue;
                if (is(o, "Engine.Sequence")) { walk(o, me); continue; }
                std::string type = short_name(o->cls);
                if (is(o, "Engine.InterpData")) type = "InterpData";
                else if (!known.count(type)) {
                    if (!is(o, "Engine.SequenceOp")) continue;
                    ++instead[type];
                    type = is(o, "Engine.SequenceEvent") ? "SeqEvent_RemoteEvent" : at(o, "bLatentExecution").flag() ? "SeqAct_Delay" : "SeqAct_Toggle";
                }
                number[o] = add(("Engine." + type).c_str(), me);
                from.push_back(o);
            }
        };
        walk(root, -1);
        for (size_t i = 0; i < ops.size(); ++i) {
            auto *o = ops[i].o, *old = from[i];
            const std::string& type = ops[i].type;
            const bool same = short_name(old->cls) == type, event = type.rfind("SeqEvent", 0) == 0;
            const auto copy = [&](std::initializer_list<const char*> names) {
                for (const char* name : names) {
                    const auto a = at(old, name), b = at(o, name);
                    if (!a.data || !b.data) continue;
                    if (b.property->pk == PropKind::Bool) flag(b, a.flag());
                    else if (b.property->pk == PropKind::Array) {
                        resize(b, a.array().num);
                        for (int32_t k = 0; k < a.array().num; ++k) put(b.element(k), a.element(k).as<int32_t>(PropKind::Int));
                    } else std::memcpy(const_cast<uint8_t*>(b.data), a.data, size_t(b.property->elem_size));
                }
            };
            if (type == "InterpData") { copy({"InterpLength"}); continue; }
            if (type.rfind("SeqVar", 0) == 0) { copy({"bValue", "IntValue", "FloatValue", "Min", "Max"}); continue; }
            if (event) {
                copy({"bEnabled", "MaxTriggerCount"});
                put(at(o, "ReTriggerDelay"), 0.f);
                flag(at(o, "bPlayerOnly"), false), flag(at(o, "bClientSideOnly"), false);
                if (type == "SeqEvent_RemoteEvent") put(at(o, "EventName"), same ? at(old, "EventName").as<Name>(PropKind::Name) : names().make("KGOther"));
            } else if (type == "Sequence") {
                flag(at(o, "bEnabled"), true);
            } else if (same) {
                copy({"Duration", "AutoCloseCount", "bOpen", "IncrementAmount", "ValueA", "ValueB", "EventName", "bLooping", "bAutoDisableLinks", "LinkCount", "Indices",
                      "PlayRate", "ForceStartPosition", "bRewindOnPlay", "bNoResetOnRewind", "bRewindIfAlreadyPlaying", "bForceStartPos", "Position", "bReversePlayback"});
            } else if (type == "SeqAct_Delay") put(at(o, "Duration"), .5f);
            for (const char* list : {"InputLinks", "OutputLinks"}) {
                const auto a = at(old, list), b = at(o, list);
                const bool in = list[0] == 'I';
                const int32_t least = event || type == "Sequence" ? 0 : in ? type == "SeqAct_Interp" ? 5 : 3 : type == "SeqAct_Interp" ? 2 : 0;
                resize(b, in && event ? 0 : std::max(least, a.data ? a.array().num : 0));
                for (int32_t k = 0; a.data && k < std::min(a.array().num, b.array().num); ++k) {
                    const auto x = a.element(k), y = b.element(k);
                    flag(y.field("bDisabled"), x.field("bDisabled").flag());
                    put(y.field("ActivateDelay"), x.field("ActivateDelay").as<float>(PropKind::Float));
                    if (const auto hook = number.find(x.field("LinkedOp").object()); type == "Sequence" && hook != number.end()) put(y.field("LinkedOp"), ops[size_t(hook->second)].o);
                    const auto to = x.field("Links");
                    if (in || !to.data) continue;
                    std::vector<std::pair<Object*, int32_t>> keep;
                    for (int32_t n = 0; n < to.array().num; ++n)
                        if (const auto t = number.find(to.element(n).field("LinkedOp").object()); t != number.end())
                            keep.push_back({t->first, to.element(n).field("InputLinkIdx").as<int32_t>(PropKind::Int)});
                    resize(y.field("Links"), int32_t(keep.size()));
                    for (size_t n = 0; n < keep.size(); ++n) {
                        put(y.field("Links").element(int32_t(n)).field("LinkedOp"), ops[size_t(number[keep[n].first])].o);
                        put(y.field("Links").element(int32_t(n)).field("InputLinkIdx"), keep[n].second);
                    }
                }
            }
            const auto wires = at(old, "VariableLinks");
            const auto linked = [&](const char* word, std::initializer_list<const char*> types) {
                std::vector<Object*> found;
                for (int32_t k = 0; wires.data && k < wires.array().num; ++k) {
                    if (word && str_get(*reinterpret_cast<const ScriptArray*>(wires.element(k).field("LinkDesc").data)) != word) continue;
                    const auto list = wires.element(k).field("LinkedVariables");
                    for (int32_t n = 0; n < list.array().num; ++n)
                        if (const auto t = number.find(list.element(n).object()); t != number.end())
                            for (const char* wanted : types)
                                if (ops[size_t(t->second)].type == wanted) found.push_back(ops[size_t(t->second)].o);
                }
                return found;
            };
            const auto wire = [&](const apt::Value& link, const char* word, const std::vector<Object*>& to) {
                text(link.field("LinkDesc"), word);
                const auto list = resize(link.field("LinkedVariables"), int32_t(to.size()));
                for (size_t k = 0; k < to.size(); ++k) put(list.element(int32_t(k)), to[k]);
            };
            resize(at(o, "VariableLinks"), 0);
            resize(at(o, "EventLinks"), 0);
            if (type == "SeqAct_Interp") {
                flag(at(o, "bClientSideOnly"), false), flag(at(o, "bSkipUpdateIfNotVisible"), false);
                const auto data = linked(nullptr, {"InterpData"});
                if (data.empty()) throw std::runtime_error("a Matinee without InterpData: " + old->path());
                world.set_object(o, "InterpData", data[0]);
            } else if (type == "SeqAct_Toggle" || type == "SeqCond_CompareBool") {
                wire(resize(at(o, "VariableLinks"), 1).element(0), "Bool", same ? linked("Bool", {"SeqVar_Bool"}) : std::vector<Object*>());
            } else if (type == "SeqAct_DelaySwitch") {
                const auto links = resize(at(o, "VariableLinks"), 2);
                wire(links.element(0), "Delay", linked("Delay", {"SeqVar_Float", "SeqVar_RandomFloat"}));
                wire(links.element(1), "Active Link", linked("Active Link", {"SeqVar_Int"}));
            }
            if (type == "SeqAct_Toggle") {
                std::vector<Object*> events;
                const auto rows = at(old, "EventLinks");
                for (int32_t k = 0; same && rows.data && k < rows.array().num; ++k)
                    for (int32_t n = 0; n < rows.element(k).field("LinkedEvents").array().num; ++n)
                        if (const auto t = number.find(rows.element(k).field("LinkedEvents").element(n).object()); t != number.end()) events.push_back(ops[size_t(t->second)].o);
                const auto list = resize(resize(at(o, "EventLinks"), 1).element(0).field("LinkedEvents"), int32_t(events.size()));
                for (size_t k = 0; k < events.size(); ++k) put(list.element(int32_t(k)), events[k]);
                resize(at(o, "Targets"), 0);
            }
        }
        for (size_t i = 0; i < ops.size(); ++i) tell(int(i));
        Kismet k(rt.linker, *rt.vm, world);
        k.register_natives();
        k.set_trace(true);
        std::string why;
        if (!k.adopt_sequence(ops[0].o, &why)) throw std::runtime_error(why);
        core_natives_seed(uint32_t(graph));
        std::vector<int> events;
        for (size_t i = 0; i < ops.size(); ++i)
            if (ops[i].type == "SeqEvent_RemoteEvent") events.push_back(int(i));
        std::vector<std::string> said(ops.size());
        const auto fire = [&](int e) { std::fprintf(out, "fire\t%d\t-1", e); std::fprintf(out, "\t%d\n", int(k.activate_event(ops[size_t(e)].o, nullptr, nullptr))); };
        const auto run = [&](int ticks) {
            for (int tick = 0; tick < ticks; ++tick) {
                const_cast<std::vector<std::pair<int, std::string>>&>(k.trace_lines()).clear();
                k.tick(1.f / 30.f);
                say_order(k, 1.f / 30.f);
                for (size_t i = 0; i < ops.size(); ++i)  // what changed; everything at the end of an event
                    if (const auto now = state(i); now != said[i] || tick + 1 == ticks) std::fprintf(out, "%s", (said[i] = now).c_str());
            }
        };
        for (int e : events) const_cast<std::vector<std::pair<int, std::string>>&>(k.trace_lines()).clear(), fire(e), run(45);
        for (int e : events) fire(e);
        run(90);
        int other = 0;
        for (const auto& [type, n] : instead) other += n;
        std::printf("    %s: %zu actions, %zu events, %d of another kind:", root->path().c_str(), ops.size(), events.size(), other);
        for (const auto& [type, n] : instead) std::printf(" %s %d", type.c_str(), n);
        std::printf("\n");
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
            if (op.type.rfind("SeqVar", 0) == 0 || op.type == "InterpData") continue;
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
        core_natives_seed(uint32_t(graph));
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
            say_order(k, dt);
            for (size_t i = 0; i < ops.size(); ++i) std::fprintf(out, "%s", state(i).c_str());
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
    Graphs graphs{out, map.rt, *map.world, uint32_t(std::strtoul(words[1].c_str(), nullptr, 10)), !has("flat"), has("start"), has("once"), has("more"), has("chance"), has("scene")};
    graphs.actors();
    for (int n = std::atoi(words[2].c_str()); n-- > 0;) graphs.one();
    std::fclose(out);
}

// The real sequences of a map for the same program. ME_KISMET_REAL=OUT, ME_KISMET_MAPS=the map.
TEST(me_kismet_real_maps_for_the_pc_bench) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *file = std::getenv("ME_KISMET_REAL"), *name = std::getenv("ME_KISMET_MAPS");
    if (!data || !plain || !file || !name) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN, ME_KISMET_MAPS and ME_KISMET_REAL");
        return;
    }
    Map map(name, data, plain);
    std::vector<Object*> roots;
    auto* sequence = map.rt.linker.find_class("Engine.Sequence");
    for (auto* o : map.rt.linker.objects())
        if (o && o->props && o->package && o->package->name() == name && o->is_a(sequence) && !map.world->get_object(o, "ParentSequence")) roots.push_back(o);
    std::FILE* out = std::fopen(file, "w");
    CHECK(out && !roots.empty());
    Graphs graphs{out, map.rt, *map.world, 1, true, false, false, false, false, false};
    for (auto* root : roots) graphs.real(root);
    std::fclose(out);
}

// Radial damage around random places of a map, for tools/kismet_bench/radial.py. ME_RADIAL=OUT,SEED,COUNT.
// The file has every live actor with a shape that is not world geometry: its place, its box, whether it collides.
TEST(me_radial_damage_for_the_pc_bench) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *wish = std::getenv("ME_RADIAL");
    if (!data || !plain || !wish) {
        amrtest::skip("requires ME_SP01_DATA, ME_CAMPAIGN_PLAIN and ME_RADIAL");
        return;
    }
    char path[512];
    unsigned seed = 0;
    int count = 0;
    CHECK(std::sscanf(wish, "%511[^,],%u,%d", path, &seed, &count) == 3);
    const char* maps = std::getenv("ME_KISMET_MAPS");
    Map map(maps ? maps : "Escape_Off-R1_Spt", data, plain);
    World& w = *map.world;
    std::FILE* out = std::fopen(path, "w");
    CHECK(out);
    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto row = [&](const Vec3& v) { std::fprintf(out, "\t%u\t%u\t%u", bits(v.x), bits(v.y), bits(v.z)); };
    std::map<const Object*, int> number;
    std::vector<Object*> pool;
    for (auto* o : overlapping_actors(w, w.world_info(), nullptr, 1.e9f, nullptr, false)) {
        const auto shape = actor_shape(w, o);
        number[o] = int(pool.size());
        pool.push_back(o);
        std::fprintf(out, "actor\t%zu", pool.size() - 1);
        row(w.get_vec(o, "Location"));
        row(shape.location);
        row(shape.half_extent);
        std::fprintf(out, "\n");
    }
    CHECK(pool.size() >= 10);
    auto* centre = map.rt.vm->new_object(map.rt.linker.find_class("Engine.Trigger"), w.world_info()->outer, names().make("RadialCentre"));
    const auto place = apt::property(centre, "Location");
    size_t hurt = 0;
    for (int n = 0; n < count; ++n) {
        // Every fifth centre is an actor of the map itself, which must not be hurt.
        Object* self = dice(5) ? centre : pool[dice(uint32_t(pool.size()))];
        Vec3 at = w.get_vec(self == centre ? pool[dice(uint32_t(pool.size()))] : self, "Location");
        if (self == centre && dice(6)) at = {at.x + float(dice(1200)) - 600.f, at.y + float(dice(1200)) - 600.f, at.z + float(dice(600)) - 300.f};
        if (self == centre) std::memcpy(const_cast<uint8_t*>(place.data), &at, sizeof at);
        const float radius = float(32 << dice(7)) + float(dice(100)) / 8.f, amount = float(dice(800)) / 4.f, push = float(dice(4)) * 333.25f;
        const bool falloff = dice(3) == 0;
        std::fprintf(out, "case\t%d", self == centre ? -1 : number[self]);
        row(at);
        std::fprintf(out, "\t%u\t%u\t%u\t%d\n", bits(radius), bits(amount), bits(push), int(falloff));
        for (const auto& hit : radial_hits(w, self, radius, amount, push, falloff)) {
            std::fprintf(out, "hit\t%d\t%d", number.at(hit.actor), hit.damage);
            row(hit.momentum);
            std::fprintf(out, "\n");
            ++hurt;
        }
    }
    std::fclose(out);
    CHECK(hurt > 0);
}

// The action itself: an event of a level hurts the actors around the linked target, and their scripts get the call.
TEST(me_radial_damage_reaches_the_actors) {
    const char *data = std::getenv("ME_SP01_DATA"), *plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        amrtest::skip("requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN");
        return;
    }
    Map map("Escape_Off-R1_Spt", data, plain);
    World& w = *map.world;
    std::FILE* none = std::tmpfile();
    Graphs graph{none, map.rt, w, 1, false, false, false, false, false};
    const int seq = graph.add("Engine.Sequence", -1), event = graph.add("Engine.SeqEvent_RemoteEvent", seq),
              action = graph.add("Engine.SeqAct_CauseDamageRadial", seq), target = graph.add("Engine.SeqVar_Object", seq);
    const auto o = [&](int i) { return graph.ops[size_t(i)].o; };
    auto* centre = map.rt.vm->new_object(map.rt.linker.find_class("Engine.Trigger"), w.world_info()->outer, names().make("RadialCentre"));
    const auto near = overlapping_actors(w, w.world_info(), nullptr, 1.e9f, nullptr, false);
    CHECK(!near.empty());
    const Vec3 at = w.get_vec(near.front(), "Location");
    std::memcpy(const_cast<uint8_t*>(apt::property(centre, "Location").data), &at, sizeof at);
    w.set_object(o(target), "ObjValue", centre);
    w.set_bool(o(event), "bEnabled", true);
    w.set_bool(o(seq), "bEnabled", true);
    w.set_float(o(action), "DamageRadius", 256.f);
    w.set_float(o(action), "DamageAmount", 50.f);
    graph.resize(apt::property(o(event), "OutputLinks"), 1);
    const auto to = graph.resize(apt::property(o(event), "OutputLinks").element(0).field("Links"), 1).element(0);
    graph.put(to.field("LinkedOp"), o(action));
    const auto links = graph.resize(apt::property(o(action), "VariableLinks"), 1);
    graph.text(links.element(0).field("LinkDesc"), "Target");
    graph.put(graph.resize(links.element(0).field("LinkedVariables"), 1).element(0), o(target));
    Kismet k(map.rt.linker, *map.rt.vm, w);
    k.register_natives();
    k.set_trace(true);
    std::string why;
    CHECK(k.adopt_sequence(o(seq), &why));
    const size_t expected = radial_hits(w, centre, 256.f, 50.f, 0.f, false).size();
    CHECK(expected > 0);
    k.activate_event(o(event), nullptr, nullptr);
    k.tick(1.f / 30.f);
    size_t hurt = 0;
    for (const auto& [frame, text] : k.trace_lines()) {
        (void)frame;
        hurt += text.find(" radial damage 50 ") != std::string::npos;
    }
    CHECK(hurt == expected);
    std::fclose(none);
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
