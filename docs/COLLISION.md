# Collision geometry of the first level

Status: host implementation (`src/core/collision.{h,cpp}`, `amr_collision`). The
movement code owns the wiring; this file and the query interface are the seam.
Data: `Chapter1_L1_P` (persistent level) and `Chapter1_L1_Doctor_Ins` (the
orphanage hallway), package version 690 / engine 6759, big-endian Xenon.

## Inventory

| Export class | `Chapter1_L1_P` | `Chapter1_L1_Doctor_Ins` | Used as collision |
|---|---:|---:|---|
| `Model` | 25 | 44 | level BSP (1 per level) + brush models |
| `Polys` | 25 | 44 | FPoly list of each brush model |
| `BrushComponent` | 24 | 43 | 42 `BlockingVolume` actors; the rest is `LightmassImportanceVolume` |
| `BlockingVolume` | 0 | 42 | yes |
| `LevelStreamingVolume` | 24 | 0 | **no** (streaming volumes, not blockers) |
| `StaticMeshComponent` | 0 | 249 | 248 in collections + 1 on an `InterpActor` |
| `StaticMeshCollectionActor` | 0 | 3 | per-instance 4x4 matrices in the native tail |
| `StaticMesh` | 0 | 82 | kDOP collision + BodySetup primitives |
| `RB_BodySetup` | 0 | 47 | 73 convex hulls, no boxes/spheres/sphyls |
| `ModelComponent` | 0 | 5 | render only; the BSP is parsed from `Model` |
| `Terrain`/`TerrainComponent` | 0 | 0 | no terrain in these packages |
| `PlayerStart` / `PathNode` / `NavigationPoint` | 1 / 5 / 5 | 0 | validation points only |
| `CylinderComponent` | 9 | 1 | actor collision cylinders, not world geometry |

The two packages also contain the usual Kismet, light, decal, particle and
material exports. The `StaticMesh` assets are embedded in the cooked level
package but keep their original outer package names (`AsylumFurniture`,
`IntWallSet`, `PoorPaintings`, …), so they are reachable without loading
`AsylumFurniture.upk`. Other streamed sublevels (`Chapter1_L1_Doctor_Office`,
`Chapter1_L1_Minge_01`, `Chapter1_L1_Roof_01`, …) are separate packages; they
are **not** part of the two-package level and are not built by `amr_collision`
unless named on its command line. No package outside `../amr-data/packages`
is required.

## Serialised layouts (v690, Xenon)

### `UModel` (BSP)

Body: `[state frame][NetIndex][tag list]` then native data.

| Bytes | Field |
|---:|---|
| 28 | `FBoxSphereBounds` (origin, extent, radius) |
| bulk | `Vectors`: element 12 |
| bulk | `Points`: element 12, world/source points |
| bulk | `Nodes`: element 64 = `FPlane` (16), `iVertPool`, `iSurf`, `iVertexIndex`, `ComponentIndex` (u16), `ComponentNodeIndex` (u16), `ComponentElementIndex`, `iChild[3]`, `iCollisionBound`, `iZone[2]`, `NumVertices` (u8), `NodeFlags` (u8), `iLeaf[2]` |
| 4 | one object ref (the model's `Polys`; self for the persistent model) |
| 4 + 60n | `Surfs`: 60 B each (`Material`, `PolyFlags`, `pBase`, `vNormal`, `vTextureU`, `vTextureV`, `iBrushPoly`, `Actor`, `Plane`, `ShadowMapScale`, `LightingChannels`, `iLightmassIndex`) |
| bulk | `Verts`: element 16 = `pVertex` (i32), `iSide` (i32), `ShadowTexCoord` (2 floats). `Points[Verts[i].pVertex]` gives the position |

Triangles come from each node with `NumVertices >= 3`: fan triangulate
`Verts[iVertPool .. iVertPool + NumVertices)`, orient the normal to the node
plane. The persistent level's model is empty (0 nodes); the hallway model
(`Model_17`) has 142 nodes, 68 surfaces, 2,119 vertices and yields 416 node
triangles (393 stored after degenerate filtering).

### `UPolys` / `FPoly` (brushes)

Body: `[NetIndex][tag list]` then `Num` (i32), `Max` (i32), `ElementOwner`
(object ref), then `Num` polygons. One `FPoly` in this build is
`132 + 12 * NumVertices` bytes:

`Base`, `Normal`, `TextureU`, `TextureV` (4 x 12), `Vertices` (count + 12n),
`PolyFlags` (4), `Actor` (4), `ItemName` (8), `Material` (4), `iLink` (4),
`iBrushPoly` (4), `ShadowMapScale` (4), `LightingChannels` (4),
`LightmassSettings` (36), `RulesetVariation` (8).

The polygons are in brush-actor space. `Location`, `Rotation`, `DrawScale` and
`DrawScale3D` of the owning `BlockingVolume` place them in the world. 42
volumes give 756 triangles.

### `UStaticMesh` kDOP and LOD0

After the tagged body:

`FBoxSphereBounds` (28), `BodySetup` (object ref), kDOP nodes bulk,
kDOP triangles bulk (`4 x int16`: i0, i1, i2, material), `InternalVersion`
(18), `LODs`. LOD0 starts with the `FByteBulkData` header (16), the section
array, then `VertexStream` (`VertexSize`, `NumVerts`) followed by a bulk array
of 12-byte positions. The kDOP indices address those positions. 82 meshes,
249 placed components, 108,601 triangles after filtering invalid indices.

### `KAggregateGeom` (simple collision)

`StaticMesh.BodySetup` is an `RB_BodySetup`; its `AggGeom` struct is decoded by
the instance layer. `ConvexElems` (73 hulls in 47 body setups) provide
`VertexData` (12-byte vectors) and `FaceTriData` (int32 triples); they add
4,014 triangles. There are no sphere, box or sphyl primitives in this level.

### `StaticMeshCollectionActor`

After the tagged body (`StaticMeshComponents` array, `CreationTime`, `Tag`) the
native tail is one 64-byte `FMatrix` per component in array order, row-major
with the translation in `M[12..14]`. The component's `Scale3D` is applied to
the mesh before the matrix.

## Runtime structure

`CollisionGeometry` flattens everything into world-space triangles
(`Vec3 a,b,c`, unit normal, AABB, `Object* actor`, `Object* component`,
`CollisionSource`, block flags) and builds a median-split BVH (leaf size 6).
Source tags separate BSP, brush, kDOP, convex and synthetic triangles.
`BlockZeroExtent` and `BlockNonZeroExtent` are kept per triangle: a zero-extent
trace ignores the latter, a box sweep ignores the former. BSP and brush
geometry blocks both.

Units are Unreal units, Z up. Rotators are 65,536 per turn; the actor basis
comes from `UE3 rot_axes` (`src/core/ue_math.h`). No scaling is applied to BSP
coordinates (they are world-space); brush and mesh vertices are transformed by
their actor/collection transform.

## Query semantics

```cpp
CollisionHit line_trace(start, end, extent);      // extent 0 = ray
bool point_check(location, extent, &hit);
```

* `time` is the fraction of `start -> end` at which the swept box **centre**
  reaches the hit. `location` is the centre at that time; the contact point of
  the box is `location - extent * normal`.
* `normal` is the triangle's outward unit normal (wound so it points away from
  the solid; BSP nodes are oriented by their plane, brush polygons by their
  stored normal).
* A zero extent uses Möller–Trumbore per triangle. A non-zero extent clips the
  segment against the exact Minkowski sum of the triangle and the axis-aligned
  box (two triangle-plane half-spaces, three side half-spaces and the six
  box-axis bounds); this is an exact box sweep, not a ray with a radius.
* `point_check` is an AABB/triangle SAT overlap; with a zero extent it is a
  point-in-triangle test.
* `actor` is the level actor / collection actor; `component` is the
  `StaticMeshComponent` or `BrushComponent` when one exists. For the BSP the
  actor is the `ULevel`. Both are `nullptr` for synthetic geometry and can be
  compared directly with runtime objects.

## Validation (`amr_collision ../amr-data/packages Chapter1_L1_P Chapter1_L1_Doctor_Ins`)

```
collision: 113764 triangles (393 bsp, 756 brush, 108601 mesh, 4014 convex);
           2 bsp models, 42 brush models, 249 mesh instances, 73 hulls
build 296 ms; structure 16.77 MB; peak RSS 117 MB
downward ray from PlayerStart_0 (36633, 2159, 116785.54):
  hit at z=116704.00, gap 81.54, normal (0,0,1), source bsp
navigation points: 2/6 find a floor (PathNode_9 gap 49.99; PlayerStart_0 gap 81.54)
```

The 81.54-unit gap is the expected PlayerStart height above the floor (the
pawn's collision height); it is well under the 200-unit criterion. PathNode_1,
PathNode_10 and PathNode_11 are at x = 39.5k–44.1k, outside the hallway BSP
(x = 33.2k–36.8k) and have no floor in any of the streamed sublevels tried;
PathNode_12 is at (-121155, 133344, -109179) and finds a floor only when
`Chapter1_L1_Roof_01` is loaded (97.94). Those four points belong to streamed
areas, not to the two-package level; the share for the loaded level is 2/2
(100%) and for all six persistent-level points 2/6 (33%). Adding
`Chapter1_L1_Roof_01` raises it to 3/6 (50%).

Horizontal rays from PlayerStart_0 (2,000 units): E 529.00, SE 529.01, S
374.07, SW 489.35 (BlockingVolume_21), W 603.22; N, NE, NW miss (open sides).

## Build and use

```
cmake -S . -B build/host-k && cmake --build build/host-k
./build/host-k/amr_collision ../amr-data/packages Chapter1_L1_P Chapter1_L1_Doctor_Ins --obj ../amr-data/collision
./build/host-k/amr_unit_tests
```

`amr_collision --obj DIR` writes `collision.obj` (not in git). The movement
code should call `CollisionGeometry::build(linker, levels, &err)` once after
`instantiate_all`, keep the object for the level lifetime, and call
`line_trace`/`point_check`. `sweep_cylinder` can be approximated by a box
extent `(radius, radius, half_height)` or by a centre trace plus four side
traces; the hit's `actor`/`component` are already runtime `Object*`s.

## Divergences

* Only the two named level packages are built. Streamed sublevels are separate
  packages; the host only adds the ones named on the command line.
* `LevelStreamingVolume` brushes are deliberately excluded; they are streaming
  trigger volumes, not world collision.
* The `LightmassImportanceVolume` brush and the actors' `CylinderComponent`s
  are not world collision either.
* `sweep_cylinder` is not provided as such: an axis-aligned box extent is the
  primitive the query implements.
