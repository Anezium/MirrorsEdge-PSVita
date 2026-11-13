# Known divergences

Two kinds of entries. **Version**: the game's engine (package 690, engine 6759) differs from the
2013 reference (build 10897), checked on the game's data. **Runtime**: our runtime knowingly does
something different from the original, with the reason and how it could be checked.

## Version divergences (verified on the game's data)

| Topic | Build 10897 | Game (690/6759) | Evidence |
|---|---|---|---|
| SuperField location | `UStruct::SuperStruct` (v756+) | stored in `UField`, before `Next` | every field export parses to its exact SerialSize (56,018 / 56,018) |
| State masks | `ProbeMask` DWORD, no IgnoreMask (v691+) | `ProbeMask` QWORD + `IgnoreMask` QWORD | same |
| StateFrame in object headers | QWORD reduced mask from v691 | QWORD ProbeMask, WORD LatentAction (v566+) | same; 86 `LevelStreamingVolume` objects carry a stack |
| Class header | `bForceScriptOrder` (v749), class groups (v789) | absent (console cooked, and older) | classes parse exactly |
| Script token set | adds `EX_DynArraySort` 0x59, `EX_JumpIfFilterEditorOnly` 0x5A | neither token appears in 10,866 bodies | `amr_inspect --tokens` |
| Optional parameter defaults, cast tokens | same encoding | same | all bodies transcode to their stored memory size |
| Native lookup | `GNatives` + per-class tables | same: 200 indexed natives, per-class name tables (REPORT-E, REVIEW-E) | linker finds the same 200 indices |

## Format facts that the reference does not show directly

- **Script pointer size.** Object references in bytecode are 4-byte package indices on disk and
  8 bytes in memory on Xenon too (`ScriptPointerType` is a QWORD). Jump targets are memory
  offsets. Verified: memory size equals the stored `ScriptBytecodeSize` for all 10,866 bodies.
- **Object flags.** `RF_ClassDefaultObject` (0x200) and `RF_ArchetypeObject` (0x400) are in the
  low half of the 64-bit flags, `RF_HasStack` and `RF_Native` in the high half. The 2,429 exports
  with 0x200 are exactly the objects that `Class::cdo` points at.
- **Immutable structs.** Binary struct values (StructFlags 0x20 or 0x80) carry every property,
  including Transient and Native ones. `Engine.CoverLink.CoverSlot` is exactly 126 bytes that way.
- **Enum bytes** are written as names everywhere, inside arrays too (tag Size 8 per element).
- **Class, Component and Interface properties** are tagged `ObjectProperty` (26,912 tags).
- **Subobject template records** precede the tagged list of 1,376 component and level subobjects
  (4, 12 or 16 bytes).

## Runtime divergences

| Area | What we do | Original | How to check |
|---|---|---|---|
| Property layout | Our own offsets, 32-bit pointers on the Vita, 64-bit on the host | Engine C++ layout | Script never sees offsets; natives are ours |
| Strings | 8-bit; UTF-16 characters above 0xFF become `?` | UTF-16 `FString` | Localized text (Japanese packs) will need wide strings |
| `Rand`, `FRand`, `VRand`, `RotRand` | Deterministic LCG, seedable | CRT `rand()` | Values differ by design; distributions are uniform |
| `appRound` | `floor(x + 0.5)` | SSE `cvtss2si(2x + 0.5) >> 1` on PC; Xenon form not read yet | Compare in the recompiled `Round` native |
| Float/vector to string | `%.4f` and `%.2f,%.2f,%.2f` (build 10897 formats) | Not yet confirmed for 6759 | Trace `CST_FloatToString` on the Mac build |
| None context skip | Skips the exact sub-expression by parsing it | Jumps by the compiler's stored skip | The stored skip differs from the sub-expression size in 421 of 22,174 contexts (1.9%) (`amr_inspect --tokens`), sometimes by hundreds of bytes; following it desynchronises the stream |
| Array element on a None context | Writes nothing, as UE3 | Same | `vm_none_context_skips_exact_expression` |
| Script stack | 1 MiB arena, recursion limit 250 | Native stack | Raise if real script needs more |
| `Enable` / `Disable` | Logged, probe masks not applied yet | Filters events per state | Needed once engine events are dispatched |
| `IsInState(bTestStateStack)` | Ignores the pushed-state stack | Walks `StateStack` | `PushState` is not implemented yet |
| Native-only engine classes (`StaticMesh`, `Level`, `Model`, ...) | Placeholder objects, no storage; script access raises | Native C++ classes | 41 imports and 326 instances affected |
