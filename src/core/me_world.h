#pragma once

#include <memory>
#include <string>
#include <vector>

#include "game.h"
#include "level_collision.h"
#include "player.h"
#include "world.h"

namespace amr {
struct MeRuntime;

inline void me_volume_key(std::vector<uint8_t>& key) {
    key.insert(key.end(), {'M','E','V','O','L','0','0','1'});
}

// Construct after the runtime and destroy before it. The active collision
// provider must outlive all script callbacks, including player teardown.
class MeWorld {
public:
    explicit MeWorld(MeRuntime& runtime);
    ~MeWorld();
    bool prepare(const std::string& directory, std::string& error);
    GameStartup start();

    LevelCollisionWorld collision, volumes;
    World world;
    const std::vector<std::string>& levels() const { return levels_; }

private:
    MeRuntime& runtime_;
    std::vector<std::string> levels_;
    std::unique_ptr<LocalPlayer> player_;
};
}  // namespace amr
