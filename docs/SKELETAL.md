# Alice's skeleton, mesh and animation

Status: host implementation (`src/core/skelmesh.{h,cpp}`, `src/core/anim.{h,cpp}`,
`src/host/amr_skel.cpp`, tests in `tests/unit/test_anim.cpp`). Data: the Xbox 360
cook of *Alice: Madness Returns* (package version 690, engine 6759, licensee 0).
The Vita renderer consumes the `VSK1`/`VAN1` files described below; it does not
link the UE3 readers.

## Inventory

The first level's `AliceGameInfo` spawns `AliceGame.AlicePawn` at `PlayerStart_0`
(`amr_world` reports one `AlicePawn`). The mesh is the CDO's
`AlicePawnSkeletalMeshComponent`; no placed actor or archetype overrides it.

| Object | Value |
|---|---|
| Mesh | `CH_Alice_Graphic.AliceW.SK_AliceW` (169,625 B export) |
| AnimTree | `CH_Alice.Alice_AnimTree` |
| AnimSets (component order) | `CH_Alice.AS_AliceL_Movement_MB`, `CH_Alice.AS_AliceW_Movement_MB`, `CH_Alice.AS_AliceW_Combat_MB` |
| Materials | `AliceW_Skin_ATX_Mat_INST_TV`, `AliceW_Eye_XXX_Mat_INST_TV`, `AliceW_Cloth_ALX_Mat_INST_TV`, `AliceW_FakeEyeShadow` |
| Diffuse textures | `AliceW_Skin_DM`, `AliceW_Eye_DM`, `AliceW_Cloth_DM` (parameters named `DiffuseMap`) |
| Physics asset | `CH_Alice_Graphic.PhysicsAsset.Alice_Physics` (not decoded) |

The `MaterialInstanceTimeVarying` class is not one of the engine's material
classes, but each of the three instances names a `MaterialInstanceConstant`
parent and the existing `resolve_material()` follows it. Skin, eyes and cloth
are masked; `AliceW_FakeEyeShadow` is translucent and has no texture expression
(it draws untextured). `BlendMode` is 1 on the first three and 2 on the shadow.

The mesh has 104 bones, 4,757 vertices, 23,727 indices (7,909 triangles), four
sections and four materials. Bounds origin `(0, 1.80, 117.96)`, sphere radius
147.61, box extent `(24.17, 126.32, 195.78)`; skeletal depth 13. Every vertex
has at most four influences (1, 2 or 4 in this mesh); positions are the Xbox 360
packed format and UVs are half floats. The four sections are
`(material, first index, triangles)`: `(1, 0, 334)`, `(0, 1002, 4311)`,
`(2, 13935, 3238)`, `(3, 23649, 26)`.

The skeleton, mesh vertex streams and animation keys are all in the game's own
units and axes (X forward, Y right, Z up, left-handed); the preview files keep
UE units and note the axis order. Alice's bind pose faces +Y, so the preview's
"front" camera looks from +Y.

### AnimSet inventory

All three sets carry the same 104 bone names as the mesh. The small-Alice set
orders them exactly like the mesh (104/104 positional); the adult movement and
combat sets order the 34 face bones differently (70/104 positional, 104/104 by
name), so the converter and the Vita writer map tracks by name. Sequence counts
and sizes:

| AnimSet | Sequences | Additive | Compressed stream | Decoded keys |
|---|---:|---:|---:|---:|
| `AS_AliceL_Movement_MB` | 20 | 0 | 1,557,228 B | 1,527,588 B |
| `AS_AliceW_Movement_MB` | 55 | 0 | 3,129,036 B | 3,054,708 B |
| `AS_AliceW_Combat_MB` | 210 | 24 | 3,985,944 B | 3,785,928 B |
| total | 285 | 24 | 8,672,208 B | 8,368,224 B |

The movement set supplies the ground states: `AliceW_Idle` (151 frames,
5.033 s, 142,632 B), `AliceW_Walk` (33 frames, 1.100 s, 31,032 B) and
`AliceW_Run` (23 frames, 0.767 s, 25,680 B), plus six `AliceW_Idle_Random_*`
sequences (141–338 frames). The small-Alice set has `AliceL_Idle`,
`AliceL_Walk`, `AliceL_Run` and the jump/slide/turn variants. The combat set has
weapon and attack sequences (24 are additive). All 285 decode with 0 failures.

## Formats

### Skeletal mesh

After the tagged property list (`Sockets`, `LODInfo`, `FaceFXAsset`,
`ClothTearFactor`, `bUseRefBoxBone`; 517 B in `SK_AliceW`):

| Field | Bytes |
|---|---:|
| `FBoxSphereBounds` (origin, radius, extent) | 28 |
| `Materials` count + object refs | 4 + 4n |
| `MeshOrigin` (3 float), `RotOrigin` (3 rotator ints) | 24 |
| `RefSkeleton` count + `FMeshBone[count]` | 4 + 52n |
| `SkeletalDepth` | 4 |
| LOD count | 4 |
| Sections: count + `FSkelMeshSection[count]` | 4 + 11n |
| Index buffer: element size 2, count, uint16 data | 8 + 2n |
| Used bones: count + int16 | 4 + 2n |
| Chunks: count + `FSkelMeshChunk[count]` | 4 + variable |
| `f80`, `NumVertices` | 8 |
| Required bones (`f24`): count + bytes | 4 + n |
| `FWordBulkData` header (empty here) | 16 |
| GPU skin header + vertex bulk | 32 + 8 + stride·n |
| `ExtraVertexInfluences` count (0) | 4 |

`FMeshBone` is `FName` (8), flags (4), ref rotation `FQuat` (16), ref position
(12), child count (4), parent index (4), and one unread int (4). A chunk is
`FirstVertex`, rigid vertices, soft vertices, a bone list, `NumRigidVerts`,
`NumSoftVerts` and `MaxInfluences`. In `SK_AliceW` the rigid/soft CPU arrays are
empty (the console cook kept only the GPU skin): the chunk counts are
200+0, 693+1,790, 975+1,069, 2+28 = 4,757. `FSkelMeshSection` is
`MaterialIndex` (int16), `ChunkIndex` (int16), `FirstIndex` (int32),
`NumTriangles` (uint16), one byte.

The GPU skin header is `bUseFullPrecisionUVs` (0), `bUsePackedPosition` (1),
`MeshExtension` `(74, 13, 82)`, `MeshOrigin` `(-3.8e-6, 1.80, 81.29)`, then the
bulk's element size 24 and vertex count. A vertex is:

| Offset | Field |
|---:|---|
| 0 | `FPackedNormal` tangent (console bytes: x b3, y b2, z b1, `b/127.5-1`) |
| 4 | `FPackedNormal` normal (same encoding; the binormal is not stored) |
| 8 | four byte bone indices, local to the chunk's bone list |
| 12 | four byte weights (0..255) |
| 16 | position, `FVectorIntervalFixed32GPU` (signed X:11, Y:11, Z:10) |
| 20 | half2 UV |

The packed position is `X/1023*extent.x + origin.x`, `Y/1023*extent.y + origin.y`,
`Z/511*extent.z + origin.z`, with the fields **sign extended** (X and Y are
−1024..1023, Z −512..511). The full-precision and non-packed variants
(32/36/28/24-byte strides) are decoded by the same reader; this mesh uses the
24-byte packed/half variant. Influences index the chunk's `Bones` array, which
maps to the 104-bone skeleton; the decoder drops zero weights and keeps up to
four.

The export is 169,625 B; the native tail is 169,108 B. The decoded streams the
converter keeps are 19,028 B of positions (4 B/vertex), 19,028 B of UVs,
38,056 B of bone indices/weights, 5,408 B of 52-byte bone records, 47,454 B of
indices and 44 B of sections; the on-disk GPU vertex buffer is
4,757 × 24 = 114,168 B plus its 8-byte bulk header.

`SK_AliceW` decodes 4,757/4,757 vertices and 23,727/23,727 indices; the
positions are bit-for-bit within 4.2e-5 units of UE Viewer's glTF export
(4,757 nearest-neighbour matches), and the bind pose skins with identity
matrices.

### AnimSequence

The tagged properties carry `SequenceName`, `NumFrames`, `SequenceLength`,
`RateScale`, `bIsAdditive`, the three format bytes and
`CompressedTrackOffsets` (4 ints per track: translation offset, translation key
count, rotation offset, rotation key count). The native tail is the deprecated
`RawAnimData` array count (0 in all 285) followed by `CompressedByteStream`:
`int32 count` and that many bytes. Track offsets are absolute in that stream.

Formats found, all 285 sequences:

| Field | Value | Encoding |
|---|---|---|
| `TranslationCompressionFormat` | 0 `ACF_None` | `FVector` (3 × float32) |
| `RotationCompressionFormat` | 1 `ACF_Float96NoW` | 3 × float32, W = +sqrt(1−x²−y²−z²) |
| `KeyEncodingFormat` | 0 `AKF_None` | keys evenly spaced over `SequenceLength` |

The decoder also implements `ACF_Fixed48NoW`, `ACF_IntervalFixed32NoW`,
`ACF_Fixed32NoW`, `ACF_Float32NoW` and `ACF_Identity`, plus the 48-bit vector
form. Package version 690 is below 761, so every rotation track with more than
one key starts with a 24-byte min/range pair even when the format is
`Float96NoW`; missing that pair shifts a track by two keys. Translation tracks
place keys at `i/NumKeys` of the sequence; the last interval wraps to the first
key only when looping (the same convention as UE Viewer).

The cooked animation rotations are the inverse of the local bone rotations used
by `RefSkeleton`. The decoder stores the stream quats; `sample_track()` conjugates
them into local rotations (the root track is identity either way). Using the
stored sign directly folds the body through the pelvis; the conjugated pose
puts the head at z≈143 in bind-pose units (bind 143.5).

Animation keys and positions match UE Viewer's md5 export: for `AliceW_Run`
frame 0 all 104 bones match (positions exactly, quaternion xyz within 5e-7).

## Vita files

`amr_skel` writes `../amr-data/vita-skel/` (game data, not in git). All values
are little-endian.

### `alice.vsk` (191,404 B)

Header 112 B: `"VSK1"`, u16 version 1, u16 header size 112, u32 flags (1 =
16-bit indices), then u32 bone/vertex/index/section/material/texture counts,
f32 bounds min[3] and max[3], eight u32 offsets (bones, vertices, indices,
sections, materials, textures, strings, string bytes), padded to 112.

- Bone, 84 B: name string offset u32, parent i16 (0xFFFF root), flags u16,
  local ref position 3 × f32, local ref rotation 4 × f32, inverse bind as three
  rows of four f32 (`r00 r01 r02 tx / r10 r11 r12 ty / r20 r21 r22 tz`).
- Vertex, 28 B: position 3 × f32, packed normal 4 B (same `b/127.5-1`), UV
  half2, four bone indices u8 (skeleton indices), four weights u8 (sum 255 or
  all zero).
- Index, u16. Section, 16 B: material i32, first index u32, index count u32,
  flags u32. Material, 12 B: texture index i32, flags u32 (1 two-sided,
  2 masked, 4 translucent), name string offset u32. Texture table: one u32
  string offset per entry. Strings hold bone names, material names and texture
  base names (`AliceW_Skin_DM`, ...).

Sizes: 8,736 B bones, 133,196 B vertices, 47,454 B indices, 64 B sections,
48 B materials, 16 B texture names, 1,778 B strings. A checker re-reads the file:
104 bones, 4,757 vertices, 23,727 indices with max 4,756, every parent before
its child, every bone index < 104, every weight sum 255, zero bad ranges.

### `alice_idle.van`, `alice_walk.van`, `alice_run.van`

Header 48 B: `"VAN1"`, u16 version 1, u16 header size 48, u32 track count, u32
frame count, f32 duration, f32 rate, u32 flags (1 = int16 keys), u32 name
offset, u32 name bytes, reserved to 48. The name follows the tracks.

Each track, 40 B: bone index u16, flags u16 (1 = has positions, 2 = has
rotations), frame count u32, position key count u32, rotation key count u32,
position min 3 × f32, position range 3 × f32; then positions `pos_keys × 3 ×
int16` and rotations `rot_keys × 4 × int16`. The rotations are local bone
rotations (the conjugate of the stored `.upk` keys, as `sample_track()`
produces). Decode positions as
`min + (v + 32768)/65535 * range`; decode rotations as `int16/32767` and
normalise. Keys are evenly spaced over the duration (last interval wraps when
the player loops). No per-key time array is stored because the source uses
`AKF_None`.

Sizes: idle 94,176 B (151 frames, 11,758 keys), walk 22,700 B (33 frames,
2,480 keys), run 19,315 B (23 frames, 2,012 keys). The same checker walks every
track record to the name string exactly. Cloth/skirt/hair meshes are not part
of `alice.vsk` (see Limits).

## Visual check

`amr_skel` skins the mesh on the CPU and renders with its own z-buffer
rasteriser (the same projection/shading approach as `amr_meshes`): front from
+Y, side from +X, 620 × 820. Images are game data under
`../amr-data/skel-preview/`:

- `bind_front.png`: Alice in her T-pose facing the camera: pale face with green
  eyes and red lips, black bob hair, blue puffed sleeves, a white apron over a
  grey-blue bodice with three small blood marks, black-and-white horizontally
  striped stockings and black buckled boots. Both arms and legs are present.
- `bind_side.png`: the profile: the near arm points at the camera, the far arm
  and leg coincide with the near ones; the silhouette is coherent but the
  gap between waist and thighs is where the separate skirt mesh belongs.
- `idle_f27_front.png` and `idle_f90_front.png`: arms down at the sides, hands
  slightly open, weight settled on both legs, head level. The two frames differ
  by a small sway of the shoulders and hands; this is the decoded `AliceW_Idle`
  at 18% and 60% of its 5.033 s. No skinning artefacts (no stretched triangles
  at the shoulders, hips or knees).
- `idle_f27_side.png`, `idle_f90_side.png`: the same pose in profile; the body
  is upright, the chest and head are in front of the spine, the feet are flat.
- `run_f5_front.png` and `run_f14_front.png`: mid-stride frames of
  `AliceW_Run` at 22% and 61%. The arms are bent and swing in opposition, one
  knee is lifted with the foot behind, the other leg carries the body; frame 14
  is airborne. The Bip01 root translation carries the character forward
  (0 → 261 units over 23 frames, ≈340 units/s), which is the animation's baked
  root motion; the camera reframes each pose.
- `run_f5_side.png` and `run_f14_side.png`: the same frames in profile, showing
  the forward lean and the stride arc.

The OBJ/MTL files (`alice_bind.obj`, `alice_idle_f27.obj`, `alice_idle_f90.obj`,
`alice_run_f5.obj`, `alice_run_f14.obj`) carry every pose with normals, UVs
(V flipped for OBJ), per-section materials and the three PNG textures under
`../amr-data/skel-preview/textures/`. UE units are kept; viewers should treat
the files as Z-up.

## AnimTree: what the renderer needs next

`CH_Alice.Alice_AnimTree` holds 111 nodes in our property-graph walk:

| Class | Count |
|---|---:|
| `AliceGameAnimNode_Sequence` | 42 |
| `AliceGameAnimNode_Sequence_Slot_Alice` | 16 |
| `AliceGameAnimNode_BlendByAliceWeaponType` | 7 |
| `AliceGameAnimNode_BlendByMovement` | 6 |
| `AliceGameAnimNode_BlendAnimsByDir` | 5 |
| `AliceGameAnimNode_BlendBySlot_Alice` | 5 |
| `AliceGameAnimNode_IsShrunk` | 4 |
| `AnimNodeScaleRateBySpeed` | 4 |
| `AliceGameAnimNode_IsInLondon` | 3 |
| `AnimNodeAdditiveBlending` | 3 |
| `AliceGameAnimNode_IsClockBombCountingDown` | 2 |
| `AliceGameAnimNode_IsTeapotCharging` | 2 |
| `SkelControlFootPlacement` | 2 |
| `SkelControlSingleBone` | 2 |
| `SkelCtrl_AliceHand_Placement` | 2 |
| `AliceGameAnimNode_BlendByFloat` | 1 |
| `AliceGameAnimNode_BlendBySlide` | 1 |
| `AliceGameAnimNode_BlendByStance` | 1 |
| `AliceGameAnimNode_BlendPerBone` | 1 |
| `AliceGameAnimNode_IsShieldBlocking` | 1 |
| `SkelControlLookAt` | 1 |

The 42 `Sequence` nodes are editor-configured to specific sequences
(`AliceW_Float_Idle`, `AliceW_Float_Forward/BackWard/Left/Right`,
`AliceL_Slide*`, `AliceW_WP1_Idle_Mele`, `AliceW_beFreezen`,
`ADD_AliceW_Watch_Hand`, the attached idle/walk, ...). The 16 `Sequence_Slot_Alice`
nodes have `SeqName = None`: their sequence is chosen at runtime by script
through `SkeletalMeshComponent.PlayAnim`/`AnimNodeSequence.SetAnim` (the native
inventory lists 33 `PlayAnim` and 21 `SetAnim` virtual-name calls, from 25 and
20 distinct callers). The five
`BlendBySlot_Alice`, `BlendByMovement`, `BlendByAliceWeaponType`,
`BlendAnimsByDir`, `BlendByStance`, `BlendByFloat` and `BlendBySlide` nodes are
the layers that select those slots, and the seven skeleton controls are the
procedural pass (foot placement, look-at, spine/neck single-bone, hand
placement).

`AliceW_Idle`, `AliceW_Walk` and `AliceW_Run` are not baked into the tree: they
are exactly the names script selects for the movement slots. To play them on
the Vita, either implement the slot/`PlayAnim` name lookup and the blend nodes
(a general AnimTree evaluator), or start with the shortcut the converter takes:
sample the named `AnimSequence` directly and use the mesh's ref pose for bones
without tracks. The remaining tree work is, in order: (1) `AnimNodeSequence`
state (SeqName, position, rate, looping, root motion), (2) the slot and
`BlendByMovement` layers, (3) additive blending for the 24 combat sequences,
(4) the `AnimNodeScaleRateBySpeed` and `Is*` switches, (5) the seven
`SkelControl` nodes.

## Limits

- The skirt, bow, ribbon, ear and hair are separate meshes on the pawn's
  `AliceSkirt`/`AliceBow`/`AliceRibbon`/`AliceEar` cloth components and
  `HairComponent`; they have their own cloth skeletons and AnimTrees. Only the
  `Mesh` component's `SK_AliceW` is converted. The waist/thigh gap in the
  preview is where the skirt belongs.
- Only LOD0 is read; the export has one LOD.
- `RawAnimData` sequences and `AKF_UseExplicitTime` keys are not implemented;
  neither occurs in the three sets (all 285 use `AKF_None` and an empty raw
  array).
- Additive sequences are decoded and marked, but the converter does not add
  them onto a base pose; the 24 additive combat sequences need the additive
  node when the tree is evaluated.
- The baked Bip01 root translation is kept in the poses and in the `.van`
  files; the pawn's fake-root-motion settings are not applied. A renderer that
  drives movement must consume or discard the root track explicitly.
- `AliceW_FakeEyeShadow` has no diffuse texture and is drawn untextured
  (translucent) in the preview.
- The preview decodes the three character textures at 512/256; the `.vsk` only
  names them. Converting them to `.vtex` and staging them with the character is
  the next asset step.
- Animation sampling places keys at `i/N` of the duration (UE Viewer's
  convention) and wraps the last interval for looping playback; UE3's
  `AnimNodeSequence` also applies game-side rate scaling, not yet modelled.

## Reproduction

```
cmake -S . -B build/host-s && cmake --build build/host-s
./build/host-s/amr_skel                    # inventory, previews, Vita files
./build/host-s/amr_skel --no-export        # inventory only
./build/host-s/amr_unit_tests anim         # the 13 animation/mesh cases
```

`amr_skel` links and instantiates the seven base packages (AliceGame is read
whole so the cooked native tails are resident), decodes the mesh and all 285
sequences in about 0.1 s after the 0.85 s link, then writes the preview and Vita
files. Nothing here is used by `amr_world`/`amr_run`; the runtime path is
unchanged.
