# Chapter 1 native UI runtime

The runtime uses the owner's existing movie layouts, localized strings, and
texture and font data. The game thread runs native controllers and calls the
existing UnrealScript receivers. The render owner consumes a value snapshot,
including in the one-frame pipeline. No movie bytecode executes on Vita.

## Game thread

`World::tick` advances the UI before the actor and Kismet ticks. Frame one of
a movie has local tick zero. The fixed 30 Hz clock exposes
`floor(local_tick * 1000 / 30)` milliseconds. Endpoints of the authored
100 ms multiples lie on exact tick offsets. The 500 ms listener and slide gates
are 15 ticks, the 200 ms page delay is 6 ticks, and the 1 s alpha ramp is 30 ticks.
Callbacks due on a tick run before that tick's button edges. In TV-0028 case 1
the listener accepts input starting at tick 15, `onClose("")` fires on tick 17,
and `close(true)` fires on tick 32.

Kismet selects the OpenMovie success or failure pin, resolves the linked
External Interface and Player Owner objects, and dispatches Invoke, CloseMovie,
and SetFocus by the cooked movie object. FSCommand listeners are indexed by
movie instance and filtered by command, then use the normal Kismet event
eligibility checks and link order. The bridge writes the argument only for an
eligible event. Alice's own FSCommand native independently acknowledges calls
without activating sequence events. Movie events enter a cumulative state-hash
stream in tick and dispatch order. It includes a stable registration ID and
movie object path on OpenMovie. Addresses, read-only queries, and GPU state stay outside the hash. HUD updates
record their resolved values. The shared bit dump emits
`ui-bits` rows with the cumulative count and digest alongside the pawn rows.

Button names are read from the owner's `[GFxUI.KeyMap]` in the input coalesced
file. Vita Cross and Circle correspond to `XboxTypeS_A` and `XboxTypeS_B`, which
the retail file maps to Enter (13) and Escape (27). The two actions become
ordinary press/release edges. Weapon announcements and most chalkboards listen
on release. ShrinkSense and AimingSwitch listen on press. The compatibility
fallback when the input file is absent is the retail mapping. Host and Vita
fixed-tick scripts can hold these buttons with the shared input schedule,
for example `ui_accept:20-20,ui_back:60-61` for two short holds.

A closing popup retains its focus/capture entry until teardown. A board opened
by its FSCommand can take focus immediately, independently of the older
popup's exit fade. HUD health, tooth count, and weapon selection are display
state updated from the existing HUD script calls. Journal open and continue
use the game's script boundaries. The weapons-menu exit calls
`finish_weapon_tutorial` after the menu controller reaches the authored exit.
The native prompt accepts Enter and ticks its fade; the weapons selection and
purchase logic and the title remain slice 3.

## Prepare the renderer image

First cook the owner data as described in [AUI1.md](AUI1.md). Run the display
list preparation on the host.

```sh
nice -n 10 python3 -B tools/amr_ui_layout.py /owner/cooked/chapter1.aui \
  /install/amr/ui/chapter1.aui --adapter build/host/amr_ui_source
```

This produces an AUI1 with an optional native directory at the end of the
payload. The `UID1` footer holds the directory's payload offset, page count,
state count, and quad count as little-endian uint32 values. Each page record
describes the swizzled atlas extent already present in AUI1 or an offline atlas
of complex fills and clip masks. State records point into the draw list.
Transforms, RGBA multipliers, UVs, and native layer IDs are resolved offline.
The runtime loader verifies the parent AUI1 checksum, the directory sizes, and
all references before exposing any draw lists.

The game renderer reads `ux0:data/amr/ui/chapter1.aui` on startup, composites the
quads on the existing display target after the scene/upscale, and keeps only
the sampled pages resident in a single 3 MiB CDRAM allocation. The render owner
stages native pages in system RAM at startup. After GPU retirement it uploads
newly sampled pages, keeps shared pages at their existing addresses, and
reclaims pages no longer sampled. GXM offsets are 16-byte aligned. The renderer
logs staging, active residency, and delta upload sizes. Fades, slides, the selected page and
HUD values come from the snapshot. Vector/clip fallback rasterization and
font layout happen offline. Combat filters and secondary UI FBOs are omitted.

The host frame witness uses the same native draw list and swizzled pages, with
Pillow sampling in place of GXM.

```sh
nice -n 10 python3 -B tools/amr_ui_frames.py /install/amr/ui/chapter1.aui \
  /tmp/ui-frames --replay build/host/amr_ui_replay --adapter build/host/amr_ui_source
```

## Fight integration

Replace the host-only modal state, key-up adapter, and close/tick timers in
the locomotion branch with the World-owned runtime and standard Kismet action
and FSCommand dispatch. Keep the existing downstream fight ability and combat
actions. Feed the replay's button holds to `world.ui().set_buttons` and remove
the direct stand-in calls, so either edge can reach the same game-thread path
as Vita input. The popup entry points do not require cooked AUI for headless
tests.
