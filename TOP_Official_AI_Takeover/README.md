# TOP Official AI Takeover and Offline Client Inspector

This project targets the user's authorized TO-P_CHS_05 test client and reuses TOP's own AI rather than implementing a separate Tetris algorithm.

## Mode recognition

The controller recognizes four RTTI-backed state classes:

- `CGameStatePremium`: recognized, read-only while its official AI path remains unverified.
- `CGameStateMarathon`: the official `CTetrisLuaAI` construction, binding, and scheduler gate are verified; enablement is available only in an authorized local/private Marathon session.
- `CGameStateVSMode`: recognized. The local report contains `InitAIEntry` / `InitAILevelMgr` clues, but its local/network semantics and official AI call path are not yet confirmed. Read-only.
- `CGameStateMulti`: multiplayer state; takeover is explicitly blocked.

The scanner matches the primary vtable and secondary subobject vtables at object offsets +0x04, +0x34, +0x38, and +0x3C. Recognizing a state skeleton does not prove it is the active top-of-stack state; multiple state objects may be allocated. AI enablement remains restricted to a candidate that passes the full Marathon object, context, AI-vtable, 10x20 board, and gate checks.

## Offline inspector

`TOP_Client_Inspector.exe` reads only the user-selected `tetris.exe` file. It does not open the game process, read a memory table, use the network, or upload the file. Its report includes PE identity, RTTI, vtables, and AI/mode strings.

The new `FOCUSED MODE / AI CODE WINDOWS` section includes raw machine-code bytes around immediate references for state and AI initialization classes. This is disassembly context, not proof of constructor or runtime call semantics.

## Verified Marathon layout

- Primary vtable: `0x533338`
- Initialization subobject vtable: `0x533314`
- Update subobject vtable: `0x533308`
- AI pointer: object + `0x70`
- Context: object + `0x54`
- Scheduler gate: object + `0x80`
- Per-frame update: `0x431AA0`
- `CTetrisLuaAI` vtable: `0x535C7C`

Use only authorized local/private training. Multi is never enabled. Premium and VSMode remain read-only pending independent proof of their official AI bindings and scheduler paths. A successful CI build is not a live gameplay validation.

The existing `TO-P_Bot_CPP` project is untouched.
