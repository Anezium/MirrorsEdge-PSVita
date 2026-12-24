// The birth of a policeman: his moves.
// The file of the script actions is included, to reach what it keeps to itself. The scripts called with an object are
// noted by their name, as the other ones are.
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/world.h"
#include "host.h"
#define private public
#include "core/kismet.h"
#undef private
#define call_with_object(o, n, arg, what) event(o, what)
#include "core/kismet.cpp"
#undef call_with_object

using namespace amr;
using pcbench::Bench;

namespace {
// Entry i of MoveClasses is a class of its own on both sides, or none (`class.I` of the case).
const pcbench::Register moves("init_moves", [](Bench& b) {
    auto* pawn = b.object("pawn");
    auto* base = b.world.linker().find_class("TdGame.TdMove");
    std::vector<Class*> kinds;
    for (auto* o : b.world.linker().objects())
        if (o && o->kind == ObjKind::Class && class_is_a(static_cast<Class*>(o), base)) kinds.push_back(static_cast<Class*>(o));
    Function* fn = b.world.linker().find_function(pawn->cls, names().make("InitMoveObjects"));
    return [&b, pawn, fn, kinds] {
        const auto array = [&](const char* key) -> ScriptArray& {
            return *reinterpret_cast<ScriptArray*>(pawn->props + b.world.prop_of(pawn, key)->offset);
        };
        auto& classes = array("MoveClasses");
        constexpr int count = 49;
        if (int(kinds.size()) < count) throw std::runtime_error("too few classes of moves");
        array_resize(classes, count, sizeof(Object*));
        const auto key = [](const char* name, int i) { return name + std::to_string(i); };
        for (int i = 0; i < count; ++i) static_cast<Object**>(classes.data)[i] = b.loose(key("class.", i)) ? kinds[size_t(i)] : nullptr;
        b.vm.call(pawn, fn, nullptr, true);
        const auto& made = array("Moves");
        b.loose("count") = uint32_t(made.num);
        auto** move = static_cast<Object**>(made.data);
        for (int i = 0; i < count; ++i) {
            uint32_t first = 0, kind = 0, owners = 0;
            if (move[i]) {
                while (move[first] != move[i]) ++first;
                ++first;
                for (int k = 0; k < count; ++k) if (kinds[size_t(k)] == move[i]->cls) kind = uint32_t(k + 1);
                owners = (b.world.get_object(move[i], "PawnOwner") == pawn) + 2 * (b.world.get_object(move[i], "BotOwner") == pawn);
            }
            b.loose(key("move.", i)) = first | kind << 8 | owners << 16;
        }
    };
});

// One update of the action that makes policemen, after the input `pin` (none: 0).
const pcbench::Register factory("factory_update", [](Bench& b) {
    auto& w = b.world;
    auto* op = b.object("op");
    ai_arrival = AiArrival::Together;
    auto k = std::make_shared<Kismet>(w.linker(), b.vm, w);
    const auto list = [&](const char* name, int count) -> std::pair<uint8_t*, int> {
        auto* p = w.prop_of(op, name);
        const int stride = prop_element_stride(prop_inner(p));
        auto& a = *reinterpret_cast<ScriptArray*>(op->props + p->offset);
        array_resize(a, 0, stride);
        array_resize(a, count, stride);
        return {static_cast<uint8_t*>(a.data), stride};
    };
    const char* const pins[] = {"Finished", "Aborted", "All Dead", "Spawned 1", "Spawned 2"};
    const auto [out, step] = list("OutputLinks", 5);
    for (int i = 0; i < 5; ++i) str_set(*reinterpret_cast<ScriptArray*>(out + i * step + k->n_.ol_desc->offset), pins[i]);
    const auto [vars, wide] = list("VariableLinks", 2);
    for (int i = 0; i < 2; ++i) {
        str_set(*reinterpret_cast<ScriptArray*>(vars + i * wide + k->n_.vl_desc->offset), pins[3 + i]);
        auto& held = *reinterpret_cast<ScriptArray*>(vars + i * wide + k->n_.vl_vars->offset);
        array_resize(held, 1, sizeof(Object*));
        static_cast<Object**>(held.data)[0] = b.object("var" + std::to_string(i + 1));
    }
    return [&b, k, op, out = out, step = step] {
        const auto flag = [&](int i) -> uint32_t& { return b.loose("outs+" + std::to_string(44 * i + 24)); };
        for (int i = 0; i < 5; ++i) {
            bool_set(k->n_.ol_impulse, out + i * step + k->n_.ol_impulse->offset, false);
            bool_set(k->n_.ol_disabled, out + i * step + k->n_.ol_disabled->offset, flag(i) & 2);
        }
        if (const int pin = int(b.loose("pin"))) k->actor_factory_activated(op, pin);
        bool produced = false;
        b.loose("ret") = k->actor_factory_update(op, b.number("dt"), &produced);
        for (int i = 0; i < 5; ++i) b.loose("fired." + std::to_string(i)) = bool_get(k->n_.ol_impulse, out + i * step + k->n_.ol_impulse->offset);
    };
});
}  // namespace
