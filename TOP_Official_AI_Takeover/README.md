# TOP Official AI Takeover and Offline Client Inspector

This project targets the user's authorized Tetris Online Poland CHS 05 test client. The only currently verified takeover path is the official `CTetrisLuaAI` inside a single-player `CGameStateMarathon`. Other modes require their own verified object, binding, and scheduler paths; Marathon offsets must not be reused blindly.

## Offline client inspector

`TOP_Client_Inspector.exe` performs local, read-only PE32/x86 RTTI and vtable inventory on a user-selected `tetris.exe`. It does not open the game process, inspect live memory, require a memory table, access the network, or upload the executable. It writes a text report next to the selected file. The report contains static executable metadata and should only be shared if the user's applicable rules permit it.

RTTI/vtable candidates are not proof that a mode is active or that its official AI is instantiated and bound.

## Verified Marathon path

- Primary vtable: `0x533338`
- Initialization subobject vtable: `0x533314`
- Update subobject vtable: `0x533308`
- AI pointer: object + `0x70`
- Context: object + `0x54`
- Scheduler gate: object + `0x80`
- Per-frame update: `0x431AA0`
- `CTetrisLuaAI` vtable: `0x535C7C`

The controller performs strict build and object checks before a single aligned DWORD write at the verified Marathon scheduler gate (`object + 0x80`). It does not inject code, patch instructions, create remote threads, simulate input, or modify game files.

**Experimental status:** the code has been statically analyzed and CI-built, but not validated in a live TOP session on the user's Windows machine. Use only in authorized local/private training, never public online play. Other modes remain disabled until their independent paths are proven.

See [Chinese quick start](README_先看这里.md) and [reverse-engineering notes](docs/REVERSE_ENGINEERING.md).
