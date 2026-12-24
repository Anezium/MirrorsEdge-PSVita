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
    const uint32_t* given(const std::string& key) const;
    void event(const std::string& name);
    // What stands for the script of an event, with its parameters.
    std::map<std::string, std::function<void(amr::Object*, amr::Function*, const uint8_t*)>> scripts;
    float& number(const std::string& key) { return reinterpret_cast<float&>(loose(key)); }

private:
    std::map<std::string, uint32_t> loose_;
};
extern Bench* current;
// Called once for a case, gives the function to call for each row.
using Maker = std::function<std::function<void()>(Bench&)>;
struct Register { Register(const char* name, Maker make); };
}  // namespace pcbench
