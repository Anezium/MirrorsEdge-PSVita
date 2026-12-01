# APT1 particle cook

`amr_particle_cook PACKAGE_DIR OUTPUT_DIR [--fight CSV] [--tfc DIRECTORY] [PACKAGE ...]`
links the selected retail packages and cooks one `<package>.apt` for each owner
with ParticleSystem templates. Include the always-loaded packages and the
levels needed by the route so imported materials, textures and meshes can
resolve. Use the same `AliceGame.apt` for levels cooked with the same package
set. The optional fight CSV verifies coverage by owner, export number and
object path, and prints one row per template and distinct material. A
package without templates has no sidecar.

With `--tfc`, the tool also writes particle-only
`textures/<package>/<export>.vtex` files using the existing Xbox mip decoder.
It keeps resident retail mips at or below 128 pixels for sources up to 256
pixels and at or below 256 pixels for larger sources. Export numbers are
one-based. The image records the same cap for each texture dependency.
The first texture in a material record is a candidate for the simplified
renderer. The entire list preserves the known dependencies of the stripped
shader, including MIC overrides, SubUV expressions and the counted v690
FMaterialResource texture references.

## Loader

The default path loads the original object graph. Use
`amr_world ... --particle-cook OUTPUT_DIR` on the host or `particle_cook 1`
in run.cfg with the images in `particles/` under the data root. A missing
or invalid image for a package containing templates fails that package's
load. Both startup and streaming validate the image before creating export
shells. The sidecar stays resident until its package unloads. The loader
leaves holes in the VM operand table for the omitted exports, preserving IDs
for surviving exports. The ParticleSystem still reads its tagged properties,
including WarmupTime and LODDistances. Its original emitter array shape is
retained and references to omitted exports resolve to null.

The omission list covers particle emitter, LOD, module and distribution
exports owned by cooked templates. Class defaults and external archetypes
keep their existing loader paths. There is no particle tick or draw in this
step.

## Image version 1

All offsets, indices and float32 bits are little-endian. The header has
`APT1`, version, length, reserved zero, a package key and a content hash
(the two-lane CacheHash used by the other offline caches). The package key
combines name, retail package GUID, source length, export count and format
version. The content hash covers the section directory and all section data.

The directory has one offset and record count per section in the order
below. Each section starts with count-plus-one absolute offsets. Record
IDs are one-based within their section. Zero is an absent reference. A
counted list stores a u32 count and that many u32 IDs.

| Section | Record |
| --- | --- |
| Omitted | Package export number in increasing order |
| Strings | Name or path bytes, with length supplied by the index |
| Assets | Owner string, export number, path string |
| Tables | Count and original float32 lookup bits |
| Parameters | Default block ID followed by a typed field list |
| Operations | Module class string and parameter block ID |
| Materials | Material asset, base material asset, packed flags, resolution string, texture list |
| Textures | Texture asset and maximum mip dimension |
| LODs | Packed LOD number/enable/detail, required op, spawn op, type-data op, material ID, mesh asset, ordered module list |
| Slots | Emitter asset, cooked-out flag, name, class, ordered LOD list |
| Templates | Export number, path string, warm-up, completion code, deadline seconds, parameter block, count and float32 LOD distances, ordered slot list |

The material flag word stores the retail blend and lighting enum bytes,
followed by two-sided, distortion, SubUV and native-resource-read bits
starting at bit 16. The LOD word uses bits 0–15 for the LOD number, bit 16
for enabled and bits 24–31 for the detail enum (255 when absent). Null
and cooked-out slots retain their ordinal.

Parameter field lists store a count, then field-name ID, static array
dimension and typed values for each field. The type byte is the engine
PropKind value. Integers and floats use 32 bits. Names and strings use
string IDs. Object references use an asset ID and a diagnostic path ID.
Structs carry a type-name ID, a raw-distribution flag and nested fields.
Raw distributions store a table ID, retail Type/Op/element-count/chunk-size
bytes, two float32 time fields and the referenced distribution
class and fields, if present. Array values carry a length and typed
elements. The cook pools identical tables by bits and property blocks by
content. Each override block contains only fields that differ from its
fully resolved class default block, after applying source archetypes.

A TIME_BOUND value is the exact end of a proven fixed emitter clock for
an uninterrupted activation under the qualified 30 Hz update contract.
The cook proves that the clock dominates all burst deaths, allowing for
burst scheduling and death detection across frame boundaries. Continuous
spawn, a selectable clock, unknown modules and other unproven schedules
use SCALAR. KillHeight, sibling reads and parameter-driven rates have
specific reason codes. Step 2 must apply the activation, control and
delegate rules before using any stored deadline.
