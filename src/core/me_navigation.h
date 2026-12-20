#pragma once

#include <unordered_set>
#include <vector>

namespace amr {
class World;
struct Object;

// ULevel navigation lists share the nextNavigationPoint field with the
// active world. Only splice at load boundaries, while the level is live.
void me_link_navigation(World& w, Object* level, const std::vector<Object*>& actors);
void me_unlink_navigation(World& w, const std::unordered_set<Object*>& removed);
}  // namespace amr
