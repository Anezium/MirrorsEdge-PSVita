#pragma once
#include <functional>
#include <map>
#include <string>

#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/props.h"
#include "core/world.h"

namespace pcbench {
struct Bench {
    amr::World& world;
    amr::Vm& vm;
    Bench(amr::World& w, amr::Vm& v) : world(w), vm(v) {}
    std::map<std::string, amr::Object*> objects;
    amr::Object* object(const std::string& label) const;
    // An argument, a return value or the record of a call. The reference stays valid.
    uint32_t& loose(const std::string& key);
    bool has(const std::string& key) const { return loose_.count(key) != 0; }
    void event(const std::string& name);
    // For a script function that a case must answer: it gets what ours writes into the arguments and reads from them.
    using Write = std::function<void(amr::Function*, uint8_t*)>;
    using Read = std::function<void(amr::Function*, const uint8_t*)>;
    std::function<void(amr::Object*, const char* name, const Write&, const Read&)> answer;
    std::function<void(const std::string&)> on_event;  // what a script does when it hears it
    float& number(const std::string& key) { return reinterpret_cast<float&>(loose(key)); }

private:
    std::map<std::string, uint32_t> loose_;
};
// Called once for a case, gives the function to call for each row.
using Maker = std::function<std::function<void()>(Bench&)>;
struct Register { Register(const char* name, Maker make); };
}  // namespace pcbench
