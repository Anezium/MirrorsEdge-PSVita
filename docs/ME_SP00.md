# SP00 physical qualification (in progress)

The recorded runs use the supplied GOG 41238 packages, not the Roof Run demo.
Build and cook with `contracts/2026-12-16-me-sp00.contract.md`. Keep the data,
VPK, images and logs under the external data root `$D`. The runtime reads
`ux0:data/me/sp00/SP00.vsc`, its `.views` and `.vsl` sidecars, and the
referenced VTX1 files. The ALC3 cook is a separate host check, not evidence
of collision queries on Vita.

## First pass, 2026-12-16 13:46 +01:00

* Host: 1130 cases passed. The seven level models yielded 113 BSP triangles.
  ALC3 load, triangle count, corner hash and bounds checks covered 2601
  instances, 73 blocking brushes and 62 separate movement/checkpoint brushes.
* Scene: 27 movable bindings including the initially hidden actor, 480 material
  lists, 608 slots, 552 non-null and 533 active section overrides. The actor
  LOI flag and material parameters identified 98 draws. Square only forces
  the tint for inspection; it is not the gameplay controller.
* Physical MEDG00001, 960x544, 300 frames per view, 60 warmup frames each.
  302 scene files read back byte-identical. Eboot SHA-256
  `fc2682c6f91b87a94ec9be81999edbac496f89ec600ed1f413b167b4896184ab`.
  Package load 29.430 s, VSC read 3.903 s (not total time to first frame).
  299 textures, 39721312 B uploaded, 29673336 B vertices, 5218146 B indices.
  View 0: 100779128 B heap used, 79691776 B user and 18874368 B CDRAM free.

| View | Interval median / p99 ms | Draws | Triangles | Vertex / fragment median ms |
|---|---:|---:|---:|---:|
| 0 | 27.497 / 27.841 | 604 | 214841 | 13.924 / 27.441 |
| 1 | 37.178 / 37.606 | 906 | 278725 | 18.600 / 37.127 |
| 2 | 25.370 / 25.729 | 533 | 168915 | 11.720 / 25.323 |

GPU columns are cumulative CPU-observed notification latencies, not additive
GPU stage durations. Use the view counts from the log: the first overlay
reported the entire scene triangle count. 900 frames in 27.31 s, 32.9 FPS
overall, zero presentation errors and zero new dumps. Title closed and
LiveArea verified. **Not a pass:** view 1 is below 30 FPS, the sky is dark
and large areas clip white. No PC grade in this build.

Evidence under `$D/reports`: `me-j2-device.log`, `me-j2-deploy.log`,
`me-check8-tests.log`, `me-col1.log`, `me-scene-7.log` and
`shots/20261216-1347{30,40,50}-me-j2-view{0,1,2}.png` respectively.
