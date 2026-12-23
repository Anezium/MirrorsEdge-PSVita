#pragma once

#include <unordered_set>

namespace amr {

class ObjectSet;
struct Object;
class World;

// Per live camera. The cooked camera updates its own POV from this target.
class LiveCameraTarget {
public:
    Object* select(const World& world, Object* current, Object* controller_view,
                   Object* pawn, Object* camera, bool handoff);
    void clear_references(const ObjectSet& removed);

private:
    Object* previous_ = nullptr;
    Object* directed_ = nullptr;
};

} // namespace amr
