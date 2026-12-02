# Chapter 1 checkpoints

Host gameplay only uses persistent storage when given `--save-dir DIR`.
`--load-checkpoint` enters the stored map directly. To exercise the title
menu, start `AliceEntry` with that directory and select Continue. The live
Vita game uses `ux0:data/amr/saves/Alice2Checkpoint.sav`. Headless and
autopilot qualification keep storage off. The old `--start checkpoint`
London projection remains independent of persistent storage.

The cooked Save input and its world-time/latent gates remain in charge.
Storage accepts an immutable snapshot at the end of the triggering gameplay
tick. Kismet does not wait for the filesystem before emitting Finished.
There is one I/O worker with at most one waiting snapshot in addition to
the write in progress. A newer waiting snapshot replaces the older one.
The worker writes a sibling temporary file, syncs it, and renames it over the
slot. A failed operation does not remove the previous slot. The host
also attempts a directory sync. The scenario drains the worker at teardown.

## File

AMR uses a little-endian port archive based on the observed logical layout
in TV-0029. It is not a retail Xbox or PC import format. In particular the
owner's PC sample starts directly with snapshot version 3 and companion
0xF223, with persistent data in a separate file.

| Region | Contents |
| --- | --- |
| 0–23 | Retail logical words 0x31 and 0xF20F, AMRC magic, AMR schema version, byte length, IEEE CRC32 |
| 24–0x18fff | Length-framed reflected manager, game-info and controller progression, then 70 chapter-lock words and 0xFF padding |
| 0x19000 onward | Snapshot version 3 and 0xF20F, archived map string, difficulty byte, four UTC timestamp words, checkpoint location, level rows, actor rows, KismetData byte array, and a guarded cue path |

Strings are a 32-bit byte count including NUL, with 0 for an empty string.
Actor data uses the cooked record's reflected declaration order.
References use paths, names use spelling plus instance number, and no
process pointers or host struct padding enter the archive. The CRC covers
the whole file with the checksum word treated as zero. A file larger than
4 MiB, a bad length, bad CRC, or unsupported version is rejected before use.

## Restore

Travel selects the saved persistent map. Saved effective level flags are
applied by name and settled before actor reconciliation. The original
adoption order is kept for collision and cooked import identity, and
ongoing Kismet/volume ownership is restored separately. The game-info
progression is made available before BeginPlay, followed by the local
controller’s persistent data after it has a pawn and can rebuild inventory.
Actors use cooked CreateCheckpointRecord and ApplyCheckpointRecord
dispatch. The checkpoint CDO supplies the class filters. Graph state
restores sequence vars, mutable link state, latent and delayed inputs, and
active interpolation state without re-firing LevelLoaded or older
acquisition outputs.

The AMR continuation extension keeps precise simulation time and selected
local movement fields. It is separate from the cooked controller record,
which stores the safe pose, health, objectives, archetype and story dress.
The W1 replay gate uses `--resume-checkpoint-tape` so scheduled input uses
the restored frame number. This is a test mode, not a requirement for
interactive Continue. The save does not serialize Sphinx brains or
general live NPC state.
