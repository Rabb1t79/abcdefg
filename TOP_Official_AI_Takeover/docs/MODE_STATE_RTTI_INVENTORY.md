# TO-P CHS 05 — static game-state inventory from the local RTTI report

## Binary identity

The supplied offline inspector report identifies the same PE previously analyzed:

- SHA-256: `9951c928f15f71839ce97ccdfa29cf040eb6699c8ca54f82c7b31b0561784c42`
- PE32 / i386
- ImageBase: `0x00400000`
- SizeOfImage: `0x0019D000`
- TypeDescriptors found: 394
- CompleteObjectLocator / vtable pairs found: 380

This is static file evidence only. An RTTI class and its vtables do not prove that an object is instantiated in the current session.

## Independent game-state classes

The report contains four distinct gameplay state classes with a shared five-subobject layout: primary at object +0x00, a second subobject at +0x04, update subobject at +0x34, and additional subobjects at +0x38 and +0x3C. Their virtual tables are distinct and must not be conflated.

| RTTI class | Primary vtable | Init subobject vtable | Update subobject vtable | Init entry (RVA) | Update entry (RVA) | Current capability |
|---|---:|---:|---:|---:|---:|---|
| `CGameStatePremium` | `0x532D68` | `0x532D44` | `0x532D38` | `0x2E5C0` | `0x2D090` | Detect only |
| `CGameStateMarathon` | `0x533338` | `0x533314` | `0x533308` | `0x343B0` | `0x31AA0` | Official Lua AI binding and gate verified |
| `CGameStateVSMode` | `0x53378C` | `0x533768` | `0x53375C` | `0x38260` | `0x36B60` | Detect only; local/network semantics and AI route not verified |
| `CGameStateMulti` | `0x53562C` | `0x535608` | `0x5355FC` | `0x54F10` | `0x55710` | Multiplayer; takeover explicitly blocked |

The above entries are the first virtual function slot at init-subobject vtable +0x0C and update-subobject vtable +0x04. The runtime detector rechecks these static vtable entries before scanning live objects.

The subobject vtable addresses at object offsets +0x38 and +0x3C are:

| RTTI class | object +0x38 | object +0x3C |
|---|---:|---:|
| Premium | `0x532D2C` | `0x532D1C` |
| Marathon | `0x5332FC` | `0x5332EC` |
| VSMode | `0x533750` | `0x533740` |
| Multi | `0x5355F0` | `0x5355E0` |

## AI-related RTTI and static references

The report recognizes:

- `CTetrisBaseAI`
- `CTetrisLuaAI`
- `TetrisSingleReplayAI`
- `InitAILevelMgr`
- `InitAIEntry`-related string-memory and container types
- `CThisEventReceiverPractice`

The VSMode region is adjacent to `InitAIEntry`, `CVectorMapStorage<...InitAIEntry...>`, `CTextDB<InitAIEntry>`, and `InitAILevelMgr` RTTI metadata. This is a strong lead for a mode-specific AI-selection/initialization path, but it does not prove that the active VSMode state constructs or schedules `CTetrisLuaAI`.

The string scan also finds one `Practice` occurrence, but the report does not contain a `CGameStatePractice` RTTI class. Do not equate the event receiver class with a gameplay state.

`TetrisSingleReplayAI` is a different RTTI class from `CTetrisLuaAI`. It is not treated as interchangeable with the Lua AI.

## Runtime detector behavior

The controller now recognizes the four state skeletons by matching all five subobject vtables. It reports each detected state and its capability:

- Marathon: only candidate that can pass the existing full CTetrisLuaAI/context/dimensions/gate validation.
- Premium: recognized, read-only until its AI creation, binding, and scheduler path are independently verified.
- VSMode: recognized, read-only; local versus network semantics and its InitAILevelMgr path still require disassembly.
- Multi: recognized as multiplayer and never offered for takeover.

A state skeleton match is not a proof that it is the currently active state. Multiple allocated state objects may appear; a later step must identify the state-stack machine's active top entry before claiming fully automatic active-mode selection.

## Remaining work before multi-mode enablement

For Premium and VSMode, inspect the code windows around the vtable immediate references, find the actual constructors, determine the mode-specific object fields for context/AI/gate, then prove the update function's call path into the official AI scheduler. Verify behavior only in the authorized local/private test session. Until each chain is proven, those modes stay read-only.

Do not enable or modify Multi. The user has explicitly stated that the test server rejects multiplayer entry and the project scope excludes multiplayer takeover.
