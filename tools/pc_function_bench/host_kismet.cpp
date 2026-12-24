// The actions of the sequences. The class is opened to reach the step that stands for the native part of an action.
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#define private public
#include "core/kismet.h"
#undef private
#include "core/me_parkour.h"
#include "host.h"

namespace pcbench {
using namespace amr;
namespace {
// What a variable of an action can point at. 0 is "no variable", 1 is a variable that holds nothing.
const char* const LABELS[] = {"pawn", "pc", "bot", "ctrl", "other", "heli", "pilot"};

struct Action {
    Bench& b;
    Object* op;
    Kismet kismet;
    std::vector<Object*> made;

    explicit Action(Bench& bench) : b(bench), op(bench.object("self")), kismet(bench.world.linker(), bench.vm, bench.world) {
        b.answer = [this](Object* object, const char* name, const Bench::Write& write, const Bench::Read& read) {
            auto* fn = b.vm.find_function(object, names().make(name));
            if (!fn) throw std::runtime_error(std::string("no script function ") + name);
            std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
            if (write) write(fn, parms.data());
            for (const Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                uint8_t* at = parms.data() + p->offset;
                const std::string key = std::string(name) + "." + names().str(p->name);
                if (p->prop_flags & CPF_ReturnParm) {
                    if (p->pk == PropKind::Bool) bool_set(p, at, b.loose("answer." + std::string(name)));
                } else if (p->pk == PropKind::Bool) b.loose("event." + key) = bool_get(p, at);
                else if (p->pk == PropKind::Float || p->pk == PropKind::Int) std::memcpy(&b.loose("event." + key), at, 4);
            }
            if (read) read(fn, parms.data());
        };
    }
    ScriptArray& array(Object* o, const char* name, int* stride, Struct** type) {
        auto* p = b.world.prop_of(o, name);
        *stride = prop_element_stride(prop_inner(p));
        *type = prop_struct_type(prop_inner(p));
        return *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    }
    // Puts the variables of the row on the links of the action.
    void link() {
        int stride;
        Struct* type;
        auto& links = array(op, "VariableLinks", &stride, &type);
        size_t used = 0;
        for (int i = 0; i < links.num; ++i) {
            auto* at = static_cast<uint8_t*>(links.data) + i * stride;
            std::string desc = str_get(*reinterpret_cast<ScriptArray*>(at + type->find_prop(names().make("LinkDesc"))->offset));
            auto& vars = *reinterpret_cast<ScriptArray*>(at + type->find_prop(names().make("LinkedVariables"))->offset);
            std::vector<Object*> list;
            for (int n = 0; n < 3; ++n) {
                const uint32_t v = b.loose("link." + desc + "." + std::to_string(n));
                if (!v) continue;
                if (used == made.size()) made.push_back(b.world.new_subobject(b.world.linker().find_class("Engine.SeqVar_Object"), nullptr));
                b.world.set_object(made[used], "ObjValue", v == 1 ? nullptr : b.object(LABELS[v - 2]));
                list.push_back(made[used++]);
            }
            array_resize(vars, int(list.size()), sizeof(Object*));
            if (!list.empty()) std::memcpy(vars.data, list.data(), list.size() * sizeof(Object*));
        }
        kismet.populate_variables(op);
    }
    // The same for an action whose Targets the case fills.
    void link_targets() {
        int stride;
        Struct* type;
        std::vector<Object*> list;
        const auto& targets = array(op, "Targets", &stride, &type);
        for (int i = 0; i < targets.num; ++i) {
            if (size_t(i) == made.size()) made.push_back(b.world.new_subobject(b.world.linker().find_class("Engine.SeqVar_Object"), nullptr));
            b.world.set_object(made[size_t(i)], "ObjValue", static_cast<Object**>(targets.data)[i]);
            list.push_back(made[size_t(i)]);
        }
        auto& links = array(op, "VariableLinks", &stride, &type);
        auto& vars = *reinterpret_cast<ScriptArray*>(static_cast<uint8_t*>(links.data) + type->find_prop(names().make("LinkedVariables"))->offset);
        array_resize(vars, int(list.size()), sizeof(Object*));
        if (!list.empty()) std::memcpy(vars.data, list.data(), list.size() * sizeof(Object*));
    }
    int input() {
        int stride;
        Struct* type;
        auto& links = array(op, "InputLinks", &stride, &type);
        auto* flag = type->find_prop(names().make("bHasImpulse"));
        for (int i = 0; i < links.num; ++i)
            if (bool_get(flag, static_cast<uint8_t*>(links.data) + i * stride + flag->offset)) return i;
        return links.num;
    }
};

// Activated, and DeActivated where the class has its own.
const Register x1("action", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link();
        a->kismet.run_native_activated(a->op, a->input());
    };
});
// UpdateOp of an action that lasts.
const Register x2("action_update", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link();
        bool finished = false, output = false;
        a->kismet.run_native_update(a->op, a->input(), 1.f / 30, &finished, &output, false);
        a->b.loose("ret") = finished;
    };
});
// The same for actions that read their Targets, which the case fills.
const Register x3("action_targets", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        a->link_targets();
        a->kismet.run_native_activated(a->op, a->input());
    };
});
const Register x4("update_targets", [](Bench& b) {
    auto a = std::make_shared<Action>(b);
    return [a] {
        bool finished = false, output = false;
        a->kismet.run_native_update(a->op, a->input(), 1.f / 30, &finished, &output, false);
        a->b.loose("ret") = finished;
    };
});
}  // namespace
}  // namespace pcbench
