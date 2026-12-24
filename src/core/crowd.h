#pragma once

#include "vm.h"

namespace amr {
class World;
struct Object;

// Trial switch: no spawner makes people. Read at the start: ME_NO_CROWD=1 on the host, no_crowd.flag on the console.
extern bool crowd_off;

// The path that a member of the crowd follows: from the node `start` to the node `end`.
// 0x00fbc500: the nearest point to `at` on it.
Vec3 crowd_point(Vec3 at, Vec3 start, Vec3 end);
// 0x00fbc610: true when he is farther than `distance`, with the way back to it; false on it, with its direction.
bool crowd_off_path(Vec3 at, Vec3 start, Vec3 end, float distance, Vec3& way);

// ACrowdAgent::performPhysics (0x00fc0240): one step of a pedestrian.
void me_tick_crowd_agent(World& w, Object* agent, float dt);
}
