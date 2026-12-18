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
    std::string data_root;

    using Log = std::function<void(const std::string&)>;
    // PrepareWorld keeps streams until MeWorld::prepare has staged level
    // actors and animation bodies; the renderer never needs open packages.
    enum class Use { Runtime, OfflineCook, PrepareWorld };
    bool boot(const std::string& root, const std::string& language, const Log& log,
              Use use = Use::Runtime);
};

}  // namespace amr
