# DA — opt-in game/render overlap (host only)
Branch `da-pipeline-20261115T2313`, base `d6886a67fdcf12965bace6990dce5c97dbe6a868`.
Private worktree `/tmp/amr-da-20261115T2313`; no main checkout edits or shared-data writes.
Proof root `/Users/anezium/vita-j0/madness-spike/amr-data/da-proof-20261115T2313/`.
No console, FTP, port1338, lock, PC game, Terminal windows, delegates or recursive deletes.
Report lives in this worktree and proof root to respect the requested write isolation.

## Implementation and ownership
Strict `run.cfg pipeline 0|1`, default0. Mode0 retains the original end-hook path,
normal cadence and context command ordering; disabled dispatch has no queue/thread allocations.
Mode1 publishes two owned snapshots; render N skins/submits while the game ticks N+1.
End N+1 joins before preparing the next snapshot: lead is bounded to one frame.
Camera/hidden flags, Alice tree/fallback poses/transforms, NPC world/clip time/visible
sets, scene binding matrices/flags, overlay pose/speed/tick are captured on the game thread.
Render reads no World/VM/Streaming/AnimTree; immutable bones/vertices outlive scenario teardown.
Initialization/uploads/draw/Finish/shutdown use one render context owner; workers skin only.
Existing notification observer waits have no context commands; CS display callback remains.
Two mapped skin slots have submission/completion serials; busy reuse waits for Finish.
Skin N may overlap GPU N-1; Finish before submit N retires N-1 and protects single UI/
scene/depth streams. N+2 reuses N only after that retirement; display buffers are independent.
CS presentation rotation/callback/BeginScene policy is unchanged. All exits drain owned work.
Overlay `PIPE1 LAG1 SLOT... F...`: game can lead image by one tick (~33.3ms paced),
plus existing display queue latency; no measured glass-to-glass latency claim.
Pipeline1 refreshes normals every frame (old parity would starve one slot); mode0 unchanged.
Platform log lines have a kernel mutex; non-atomic allocation profiling counts game-owner
allocations only with pipeline1. Full inventory/design: `docs/FRAME_PIPELINE.md`.

## Determinism, races and checks
900/900 paced gameplay rows match captured current-main amr_world in BOTH modes;
fast/control/stress/TSan rows match too (`comparison.json`, `comparison.log`).
SHA256 of gameplay rows: `2db0e9a3cb96f33fa7de7589d2c84a2101f32eaaa898a03338fdc0ba1b309fa3`.
A captured main game_app compiled with the same host sink matches mode0's 900 complete
render rows byte-for-byte; mode1 matches geometry/UV/camera/binding rows (normal cadence differs).
12 seeded pipeline900 runs + serial900 control: identical gameplay/geometry; full vertex
hashes also match across pipeline seeds (`stress-final.log`, `stress-summary.json`).
Random host lane delays0..1499us; submitted streams are hashed until Finish to reject overwrites.
TSan on the full host game_app/core/skin loop, pipeline1, seed491,900 ticks: exit0,
zero reported races (`tsan-release.log`); aliasing/reuse/profile hazards prevented by design,
not claimed as observed TSan failures. Vita logger/allocation hooks are link/inspection only.
391 units /0 failures; CTest7/7 with AU absolute data paths + AMR_ALICE_DIR=vita-skel.
`units-precommit.log`, `ctest-final.log`; %z guard passes. amr_run two runs identical,
9465 golden rows/181791 steps (`run.log`). Production render trace passes dedicated-owner
context calls, snapshot sink checks, slot0/1 reuse/retirement, CS direct/scaled display contracts.

## Timing, memory and Release
Host fast median ms mode0: tick .12 /skin .05 /submit .62 /wait .29 /serial-frame1.09;
mode1: tick .14 /skin .07 /submit .69 /wait .33 /CPU-work-max1.10; steady game-cycle
medians1.122/1.071ms, snapshot .007ms. Command-sink hashing/scheduling dominate;
these are host models, not GPU timing or a controlled Vita speedup (`comparison.json`).
Brief12.3+5.4+1.1+1.7=20.5ms, not17.8; ideal overlap bound12.3ms plus preparation/
contention/normal costs, assuming GPU below that bound; 60Hz presentation also limits delivery.
Extra skin payload590976B, allocated593920B user RAM, CDRAM0; snapshots8440B and
immutable skin mesh239564B capacity estimates on host, plus256KiB render stack/kernel overhead.
Vita Release link/VELF/SELF/VPK pass (`vita-final.log`); no deployment.
[eboot.bin](/tmp/amr-da-20261115T2313/build/vita-da/eboot.bin) 1652499B,
[VPK](/tmp/amr-da-20261115T2313/build/vita-da/amr_vita.vpk) 1652715B.
SHA256 eboot `0b70d4580cc9ce32d1c435530b5e3203c437f0caecbb36fc5a2c6a06c2ee883d`;
VPK `d45bb8d91bd681e3314680320e1dc77d2f4a83f7890968d431d2a0ba43b40371`.

## att18 / DC and proposed console acceptance
Coordinator reports bc0c8cc17.9→25.8ms regression with unchanged tick/skin/notifications.
DA does not fix it. Vertex ownership relies on Finish serials, independently of CS's
BeginScene display-sync choice; scanout safety is assumed from the CS/DC presentation layer.
Finish can still inherit presentation stalls. Merge DC independently, retaining DA serial
bookkeeping/Finish-before-UI-reuse; the12.3ms estimate does not predict att18 performance.
Propose paced checkpoint/chapter1_progress900 dt1/30 arms pipeline0/1, repeated in reverse,
with identical DC key/scanout-safe mode, scale/grade/assets, audit/profile/PMU off. Require
900 matching rows, no present errors/drops; compare overlay and301..900 tick/skin/submit/wait,
snapshot/join/cycle and present percentiles. Unpaced repeats assess throughput; default stays0.
