// Which surviving objects point at something that can leave.
//
// A level drop has to clear every reference to the departing objects. UE3
// never visits what was loaded at boot; here nothing that stays is visited at
// all, except the few objects on the linker's holder list. The list is exact
// because every store of an object reference reports it:
//
// - kMayLeave marks the possible targets: exports of a streamed level, and VM
//   objects that leave with their outer, their template or their pawn.
// - A stored reference to a marked object puts the owner on the list, unless
//   both belong to the same package and so leave together.
// - A store that cannot name its target (a whole array or struct) puts the
//   owner on the list anyway. Each drop takes such owners off again.
//
// Native code that writes a reference into a property buffer must therefore
// call one of these after the write. World::set_object and the script VM
// already do. ME_GC=check runs the full walk behind the list and throws on
// the first reference that nobody reported.
#pragma once

#include <cstring>

#include "objects.h"

namespace amr {

// Puts an object on the holder list of the linker that tracks departures.
void remember_references(Object* owner);

inline bool can_outlive(const Object* owner, const Object* target) {
    return (target->lifetime & kMayLeave) && (owner->package != target->package || !target->package);
}

inline void note_reference(Object* owner, const Object* target) {
    if (target && owner && !(owner->lifetime & kHolder) && can_outlive(owner, target))
        remember_references(owner);
}

// True when a value of this property can hold an object reference.
bool holds_references(const Property* p);

// `value` is the storage of `p` (one element or all) inside `owner`.
void note_store(Object* owner, const Property* p, const uint8_t* value);

inline void store_reference(Object* owner, int32_t offset, Object* value) {
    std::memcpy(owner->props + offset, &value, sizeof value);
    note_reference(owner, value);
}

}  // namespace amr
