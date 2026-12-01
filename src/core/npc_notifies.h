// Alice Kynapse pawn visibility and attachment helpers and the three native
// AnimNotify bodies the cooked script lacks (SPEC-W1-grunt-spawn-notifies).
#pragma once

#include <cstdint>

namespace amr {
struct Object;
class World;

// AActor::SetHidden: a changed value writes bHidden, sets bNetDirty and marks
// the components dirty. Returns whether the value changed.
bool npc_set_actor_hidden(World& world, Object* actor, bool hidden);

// The shared pawn visibility helper (retail 0x82ADCAB0), reached from
// AliceAnimNotify_HidePawn and Sphinx action 42. Sets the pawn, then gives each
// live dependent NPCAttachedActors entry `pawnHidden || bHiddenBackup`.
// Entries with bHideIndependent are skipped.
void npc_set_pawn_hidden(World& world, Object* pawn, bool hidden);

// The attached-actor visibility setter (retail 0x82ADC9D8), reached from
// AliceAnimNotify_SetHideNPCAttachActor and Sphinx action 40. Resolves the live
// NPCAttachedActors[index] actor only; stores the request in bHiddenBackup even
// when the effective state does not change. Returns false when unresolved.
bool npc_set_attached_hidden(World& world, Object* pawn, int32_t index, bool hide);

// AliceGameKynapsePawn.UnattachCustomComponent (retail 0x82ADCCF0): hands the
// live mesh of NPCAttachmentComponentsArray[index] to a spawned
// AliceGameDropActor. Returns false for an index outside the table or an empty
// mesh slot. `drop` overrides the spawned actor (tests inject it).
bool npc_unattach_component(World& world, Object* pawn, int32_t index, Object* drop = nullptr);

// Runs the native Notify of AliceAnimNotify_HidePawn, _SetHideNPCAttachActor
// and _UnattachNPCComponent for the notify's mesh owner. Returns false for any
// other notify class.
bool npc_native_notify(World& world, Object* owner, Object* notify);

}  // namespace amr
