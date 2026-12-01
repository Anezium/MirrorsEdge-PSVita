# Host navigation

AMR walks the owner's baked graph and AiMesh. The streamer compiles each package
into immutable navigation arrays from the package loader's tagged export
prefixes. Synchronous loads publish the arrays before adopting actors. Deferred
loads compile while package bodies are readable and publish at adoption. A
level unload drops the owning reference, and scenario teardown releases the
stream owner. Movement agents hold weak references and release the level lock
before returning to the caller.

## Runtime data

The big-endian UE3 `Data` count wraps a little-endian payload. The FPD graph
decoder checks version, counts, vertex/edge ranges and endpoints, then stores
positions and directed adjacency in compressed sparse row order. Map builders
associate the linked graph and linked runtime mesh by export ID. The AiMesh v2
decoder checks cell and floor ranges, records floor altitude bands, and
relocates portal offsets to floor indices. Obstacle edges and portals use
their baked coordinates. Empty user-defined graphs and FPD database names are
decoded from their UE3 exports. The runtime keeps per-package export identities
and the builders' signed DataTag references.

This track keeps walking data, FPD graph topology for flying layers, and
database metadata. The compact arrays contain the linked pathdata exports and
the fields listed above. The regular UE property store retains its serialized
`Data` copies. A moving pawn currently selects a
walking layer explicitly. Flying modifiers, special links, cross-level
stitching and retail database selection remain open.

## Queries and movement

Public positions are in Unreal units. Baked arrays are in middleware axes
`(UE Y, UE Z, -UE X)`. The nearest-node query ranks by 3D distance and requires
a valid connector in the direction of travel. Node ordinal breaks equal
distances. A* uses integer Euclidean costs at 1/64 uu and a heap ordered by
total estimated cost and node ordinal. `advance` spends at most the specified
number of live node expansions. Budget zero leaves a pending query untouched.
For multiple agents, the caller can divide a tick's total expansion allowance
among them.

CanGo tests a walking point-segment against the contours of the current
floor. It walks through intersected portals in segment order, checks the
interpolated altitude against the two floors' bands, and rejects obstacle
contacts. Endpoints must belong to a floor on that strip. Route shortening
takes the farthest verifiably visible waypoint. The obstacle-only census
uses the earlier midpoint-altitude audit with a 250-uu band margin. It
finds 5,655/5,657 clear graph edges. The floor-aware query accepts all
5,657 on their linked meshes.

Sphinx can issue or replace a `MovementPort` request for a destination or
for a distance from a target in authored meters. Pass the live
`World_OneMeter` to distance requests and speed in uu/s. The port reports
planning, moving, arrival, timeout, collision stop and route failure.
Its timeout is in simulation ticks and includes planning. The caller owns
refresh timing, facing and collision feedback. The provisional
`apply_pawn_velocity` helper writes horizontal velocity and clears horizontal
acceleration, so the existing pawn physics moves and sweeps the pawn.
The world-tick hookup belongs to the Sphinx integration.

The distance request uses a planar radial candidate. Retail candidate offsets,
camera direction, collision-stop policy and pawn actuation remain under
REQ-0014. Exact CanGo altitude, portal seam and agent-clearance rules,
special link flags, and FPD database selection need lab confirmation.
The integer search and ordered geometry arithmetic are designed for
platform parity. This track has host evidence only.

## Host verification

```sh
cmake -S . -B build/host -DCMAKE_BUILD_TYPE=Release
cmake --build build/host --target amr_nav amr_unit_tests
AMR_NAV_PACKAGE_DIR=/path/to/packages-all build/host/amr_unit_tests navigation
build/host/amr_nav /path/to/packages-all w1
build/host/amr_nav /path/to/packages-all routes
```

The W1 census prints resident array capacity by package, excluding UE
properties, allocator overhead, the level lookup index and query scratch.
For the 14-package W1 start snapshot, the persistent package contributes
440 bytes and `VoT_06_NPC` contributes 44,512 bytes. The other 12 contribute
zero, for 44,952 bytes. The first-fight package contributes 4,632 bytes.
All W1 packages together contribute 184,532 bytes on the Mac.

The route tool reads the three spawn PathNodes from `VoT_05_NPC` and the
checkpoint's Teleport Target, `PathNode_13` #373 in `Chapter1_W1_P`. It
reports the graph route and the final world-space waypoints in UE units.
