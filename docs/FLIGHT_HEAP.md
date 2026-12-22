# Flight heap growth, 22 December 2026

Deleted police pawns retain their animation trees. From E4 to E6, VM object
storage grows by 10,246,052 bytes even as linker storage shrinks by 5,532,240.
Encoded audio plus pending reservations grows separately by 7,735,000.
The clearest sign of unnecessary retention is the ownership of the animation
nodes by destroyed pawns. A smaller export count does not measure those nodes.

## Evidence

Two Mac arm64 host runs on the 42a62324 game code with the route at 9a29b9c2,
counters at 42059950 and the enclosing actor split at fa8fc3a7. Both ran
Start through Avenue without a death, one 30 Hz session per run, with the
60 Hz fall step. At frame 15324 both timed out on a preliminary balcony
target. The counts at matching swaps agree. E1 is an alternate start.
Counters sample immediately after the swap commits, before the next pad tick.

| Zone | Frame | Linker objects | Linker bytes | VM objects | VM bytes | VM bytes under deleted actors | Mixer bytes |
|---|---:|---:|---:|---:|---:|---:|---:|
| E0 | 0 | 134228 | 99664713 | 582 | 642595 | 0 | 16776760 |
| E2 | 2296 | 156430 | 113410769 | 857 | 847131 | 25536 | 21685820 |
| E3 | 6464 | 162167 | 114152154 | 1086 | 1583975 | 25536 | 29949140 |
| E4 | 8178 | 162950 | 115612923 | 3245 | 8864727 | 1452894 | 32230640 |
| E5 | 9653 | 157414 | 111495720 | 5368 | 14380403 | 12886814 | 35651720 |
| E6 | 11059 | 154056 | 110080683 | 7118 | 19110779 | 17361360 | 39965640 |
| E7 | 13592 | 171315 | 121988644 | 8386 | 23969971 | 22139497 | 44589740 |

?Under deleted actors? counts descendants with a bDeleteMe actor in their
outer chain, excluding the dead actor itself. The linker total includes its
tables and packages. VM storage covers object headers, property buffers and
owned arrays and strings. These are component estimates, with no allocator
overhead or graphics buffers. Some caches overlap other measurements.

| Class or cache, bytes | E4 | E5 | E6 |
|---|---:|---:|---:|
| TdAnimNodeDirBone | 5626016 | 9139008 | 12150144 |
| TdAnimNodeAimOffset | 668984 | 1081844 | 1435724 |
| TdAnimNodeWeaponPoseOffset | 406352 | 602688 | 770976 |
| TdAnimNodeSequence | 290816 | 425984 | 570368 |
| TdMove_Disabled | 175200 | 318720 | 413760 |
| Decoded clips | 3251772 | 4727764 | 4919764 |
| Packed clips | 14340222 | 13453668 | 13371499 |
| Mesh cache | 5803111 | 5546646 | 5707899 |
| Name pool | 3758288 | 3769368 | 3784312 |

## Ownership and lifetime

- The persistent Escape_p level owns 11, 18 and 24 TdBotPawn_Assault
  instances at E4, E5 and E6. Of these 2, 18 and 24 have bDeleteMe set.
  The pawn owns a TdSkeletalMeshComponent which instances an AnimTree and its
  children (src/core/animtree.cpp, lines 1492?1496). At E6 the 24 deleted
  officers own 72 DirBone nodes totaling 12,044,544 bytes, 120 AimOffset nodes
  taking 1,415,520 and 24 WeaponPoseOffset nodes taking 673,152. The player's
  eight DirBone nodes stay at 105,600 bytes. The move objects belong to the
  bot directly. At E7 the 29 deleted assault officers and two deleted patrol
  officers together retain 15,557,536 bytes in DirBone alone.
- TdEmitter also grows, from 66 to 152 to 213, including 23, 119 and 175
  deleted. The persistent level owns them. Their particle, sprite and arrow
  components grow too, at a much smaller cost.
- World::destroy removes the actor from play and marks it deleted
  (src/core/world.cpp, lines 1189?1199). Vm::unload_candidates follows the
  outer chain or an unloaded actor archetype (src/core/vm.cpp, lines
  2641?2653). A deleted actor with a persistent owner and a surviving
  archetype can remain in created_ together with its entire instance tree.
- On PC a destroyed actor and private components with no remaining live
  references would normally be eligible for garbage collection. A persistent
  level as Outer alone cannot establish that the parent still references the
  child. The retail recorder did not walk GC roots. The exact collection
  time, other strong references, pools and bytes freed on PC are unverified.
- AudioMixer::encoded_bytes includes reservations in warm plans. The asset
  catalog stays at 7881 entries. The mixer keeps already loaded assets and
  budgets new warm reads (src/core/audio_runtime.cpp, lines 1070?1074 and
  3040?3075). The console's 16.8 to 19.2 MB and the host totals above have
  different budgets. The clip cache belongs to the animation runtime. The
  interned name count rises from 39903 to 40424, only 26024 extra bytes.
  Neither asset residency nor interned names prove a leak. Their PC lifetimes
  depend on streaming, playback and cache policy.

The console observation of 175.9, 186.7 and 194.9 MB on E4?E6 comes from
finding 6 of engine-review-opus-2026-12-22.md. Host pointer widths, cook
options, audio and graphics allocations preclude equating the totals. No
runtime lifetime or eviction policy was changed.

## Reproduction

Use the host setup in docs/FLIGHT_PLAYER.md, with a matching Flight cook.
Set ME_ROUTE_HEAP=1 when invoking me_auto_player. The sibling .heap.tsv
contains every class grouped by package or enclosing actor, with counts,
bytes, live actors and deleted actors. Compare the vm rows by zone and
owner. The total linker row already covers the linker class rows.
