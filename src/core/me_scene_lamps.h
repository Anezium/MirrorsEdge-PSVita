#pragma once
// The lamps that a scene switches, moves or fades. The PC never bakes one of them (PointLightMovable, SpotLightMovable), so
// each surface in reach asks them while the game runs.
#include <cstdint>
#include <vector>

#include "me_light.h"
#include "vm.h"

namespace amr {
class World;

class MeSceneLamps {
public:
    void level_added() { dirty_ = true; }
    void remove(const ObjectSet& removed);
    // Once for each picture, after the last tick: the lamps that give light now, with their place, colour and reach.
    void update(World& w);

    // Values, never VM pointers. In the order of the actors, so a lamp keeps its rank while the same ones are on.
    const std::vector<me::PlacedLight>& live() const { return live_; }
    size_t placed() const { return lamps_.size(); }

private:
    struct Lamp { Object* actor; uint32_t channels, composite; };
    std::vector<Lamp> lamps_;
    std::vector<me::PlacedLight> live_;
    bool dirty_ = true;
};

}  // namespace amr
