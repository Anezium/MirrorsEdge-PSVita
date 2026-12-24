#pragma once

#include "vm.h"

namespace amr {
class World;
struct Object;

// Without it no spawner makes people: they are not drawn yet, and people nobody sees would stop shots and cost time.
// Read at the start: ME_CROWD=1 on the host, crowd.flag on the console. The unit tests set it.
extern bool crowd_on;

// The path that a member of the crowd follows: from the node `start` to the node `end`.
// 0x00fbc500: the nearest point to `at` on it.
Vec3 crowd_point(Vec3 at, Vec3 start, Vec3 end);
// 0x00fbc610: true when he is farther than `distance`, with the way back to it; false on it, with its direction.
bool crowd_off_path(Vec3 at, Vec3 start, Vec3 end, float distance, Vec3& way);

// ACrowdAgent::performPhysics (0x00fc0240): one step of a pedestrian.
void me_tick_crowd_agent(World& w, Object* agent, float dt);
}
