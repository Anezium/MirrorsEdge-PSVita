# Separate LOD selection from draw grouping

The existing VSL1 files, vertex bytes, six-plane cluster culling, projected-error
selection and bias/hysteresis stay unchanged. The opt-in `lod 1` path accepts:

| Key | Default | Meaning |
| --- | --- | --- |
| `lod_merge 0|1` | 1 | 0 emits each visible static cluster separately; 1 uses the baked material/atlas group. |
| `lod_index16 0|1` | 0 | 1 splits selected triangle spans until max global vertex minus min is at most 65535, subtracts min and rebases the GXM vertex stream. |
| `lod_merge_extent 0..1000000` | 0 | Maximum union-AABB extent on each world axis, in UE units, for combining static clusters; 0 is unlimited. |

Parsing is strict, finite and leaves the previous value on invalid input. Keys
are scene/game settings loaded before upload. A caller changing grouping options
on a live planner must request a forced rebuild. `lod 0` ignores these settings;
`lod 1` with defaults reproduces DM. Startup logs identify all three settings,
and the console evaluator rejects a missing or mismatched grouping identity.

Groups and clusters retain their original stable traversal order. A merge flushes
before a cluster would exceed the cap. An individual cluster may itself exceed
the requested extent: the cap prevents a larger union, without clipping or
subdividing its geometry. Bound and blended source groups remain whole (except
necessary U16 range splits), retaining source centroids and the original depth,
class and transparent ordering. Existing source-local U16 ownership means each
triangle always fits a U16 range; no vertices are duplicated or truncated.

U16 uploads use two-byte indices at four-byte-aligned draw offsets in the existing
worst-case U32 allocation. This deliberately keeps GPU memory placement/capacity
constant across the experiment. Padding is not submitted. Index fetch traffic can
halve; the allocation ledger does not halve. Planner storage remains uint32_t.
All rewrites follow `wait_previous_frame`, before the next GPU submission.

SGX hypotheses (device measurements required):
- Disabling far merges keeps a draw's coverage local to a cluster. This can reduce
  broad tile lists and avoid cross-cluster ISP/HSR interactions, at the cost of more
  state submissions and parameter records. It cannot remove fragment coverage.
- Relative U16 indices reduce index-fetch bytes and change the index decoder/vertex
  base. This may improve bandwidth/cache pressure, but does not itself change tile
  coverage, material classes, depth state or the opaque shader's HSR eligibility.
- Capping merged world bounds trades some batching savings for smaller spatial
  unions/tile lists. World size is only a locality proxy, not a screen-tile bound:
  nearby or elongated clusters may still cover much of the screen.
- Equal selected triangles and states constrain coverage differences; they do not
  prove equal SGX scheduling, partial renders, internal HSR order or completion time.

`dq-lod2-scene.json` is one eight-arm host-stageable kit: five W1 variants over
v0/v1/v4, plus L1 baseline/DM/unmerged-U16 controls. Each view holds 360 frames,
discards 60, uses scale .85/post, HSR1, GPU present sync and deferred logs. L1
split/cap host proofs are also produced; those two variants have no device arm
in order to respect the eight-arm ceiling. The coordinator owns any device run.

Host proof extends the actual production GXM sink for U16 contents and rebased
streams, tests range splitting/capping and canonical reconstructed triangles,
and renders all four regroupings at all four poses. The proof tool optionally
accepts merge/index16/extent after its legacy arguments and emits a canonical
sorted global-triangle + texture/flags/irradiance/binding ledger for exact comparison.
Software PNG identity is not GXM image or performance acceptance.
