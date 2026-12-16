#pragma once

#include <functional>
#include <memory>
#include <string>

#include "config.h"
#include "instance.h"
#include "vm.h"

namespace amr {

// Lifetime order matters: the VM references reflected objects owned by the linker.
struct MeRuntime {
    Linker linker;
    ConfigDb config;
    ConfigStats applied;
    InstanceStats instances;
    std::unique_ptr<Vm> vm;

    using Log = std::function<void(const std::string&)>;
    enum class Use { Runtime, OfflineCook };
    bool boot(const std::string& root, const std::string& language, const Log& log,
              Use use = Use::Runtime);
};

}  // namespace amr
