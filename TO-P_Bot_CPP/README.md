# TO-P Bot — Native modular runtime

This is a Windows C++17 TO-P bot focused first on reliable basic play: move, rotate, HOLD, hard-drop, keep its internal board continuous, and earn ordinary line-clear game points. Advanced Tetris techniques and deeper search are deliberately not the focus of this runtime milestone.

The live executable loads four independent native DLLs from the same directory:

- **TopBot.Input.dll** — keyboard input ownership. One worker serializes key-down, hold, key-up, cancellation and completion events.
- **TopBot.Movement.dll** — movement skills. It turns one validated movement primitive at a time into a timed input pulse; the Host decides the next primitive only after visual feedback.
- **TopBot.Reflex.dll** — brainstem. It validates command IDs, pulse ordering, key-down/key-up pairing and execution deadlines.
- **TopBot.Lifecycle.dll** — heart. It owns the session lifecycle state and watchdog heartbeat, and latches recovery if the Host stops making progress.

topbot_live.exe is the lifecycle composition root. It owns the authoritative game model, the current planner, the module instances and the handoff between pieces. Cross-DLL communication uses a versioned C ABI with fixed-width POD records; C++ containers, strings and exceptions never cross the boundary.

## Runtime behavior

1. The initial game bootstrap reads the first active-piece color and the Next preview from the visible game window. Start from a fresh single-player game with an empty field and empty HOLD.
2. The Next preview is refreshed by a low-frequency background scanner. It only extends a trusted queue prefix; it never changes the active piece, the board or the result of a placement.
3. The planner calculates and rule-validates a target route. Movement compiles it into key pulses.
4. Input executes exactly one primitive (one left/right/rotation/HOLD/hard-drop pulse). The Host then captures and recognizes the active piece against the known settled board.
5. The Host replans from the observed x/y/rotation after every primitive. A missed or repeated horizontal move is corrected from the new observed location instead of continuing the stale route.
6. HOLD is latched at most once for the current piece. The Host does not send another HOLD while waiting for the switched piece to be visually recognized.
7. After hard drop, the Host waits until the next active piece is recognized. It removes those active cells from the observed board and adopts the remaining observed settled field, so a small board mismatch is reconciled rather than propagated.
8. Lifecycle monitors the Host heartbeat. An input failure, lost foreground, or an unlocalizable active piece prevents another movement from being sent.

Every accepted verification sample has a 10ms wall-clock budget covering GDI capture, board recognition, active-piece matching and the control decision. Over-budget samples are logged and discarded; the controller takes another sample without issuing the next action. The board snapshot is written by a background logger so console and disk output do not block the controller. F8 remains a manual diagnostic.

The Next scanner still uses GDI capture because the game does not expose a verified native queue interface in this project.

## Important truth about confirmation and score

Input.dll completion proves that Windows accepted the requested key-down/key-up events and that the module completed its timing sequence. It does **not** prove that the game processed every key or that a piece visibly locked.

For that reason the Host records **predicted_lock_committed**, not **lock_confirmed**. It advances the authoritative internal model from the validated game rules and clearly labels the result as a prediction. There is not yet a verified in-game state API or a trustworthy continuous board auditor. A missed game input can therefore cause model/game divergence; this version is suitable for short, supervised tests, not unattended long games.

The score shown in runtime logs is **predicted_game_points**, calculated by the current transition model from line clears, combo and B2B state. It is **not** a read of the game's HUD score. **planner_score** is a separate internal placement evaluation and is never presented as the game score.

## Current capabilities and limits

- Typed 10x22 bitboard, seven tetromino shapes, SRS/I kick tables, reachability search and direct-hard-drop route verification.
- Existing planner and HOLD/Next semantics remain in the C++ core. The advanced planner is not yet a separate DLL.
- The first active piece is visually bootstrapped; later pieces come from the trusted Next queue.
- HOLD state defaults to empty. Use --hold I only when the game begins with I already in HOLD.
- Mid-game attach, automated HOLD-box reading, full-field Ghost filtering and exact game-HUD score reading are not implemented.
- The controller localizes active-piece color cells against the settled model. This assumes the current piece color can be distinguished from the existing settled board and must be checked against actual TO-P frames.
- The 10ms limit is an acceptance budget, not a Windows hard-real-time guarantee. Windows scheduling and game frame presentation can delay fresh pixels; over-budget samples are rejected and retried.
- The current GDI capture path is CPU-based and does not use the RTX 3070. The small 10x22 board matcher stays on the i7-9700 CPU; a GPU capture path would only be worthwhile if measurement shows GDI capture is the bottleneck.
- Python v4 remains a reference and fallback. Its board/Next recognition is not a runtime dependency.

## Build

Requires CMake 3.20+ and a C++17 compiler. The repository's **TO-P Bot C++ Windows build** workflow builds and packages the host and four DLLs into **TO-P_Bot_CPP_Windows_x64**.

Keep these files together when running:

- topbot_live.exe
- TopBot.Input.dll
- TopBot.Movement.dll
- TopBot.Reflex.dll
- TopBot.Lifecycle.dll

topbot_cli.exe is the offline demo. On Linux/macOS, CMake builds the portable core and shared-module compile stubs; actual GDI capture and keyboard input require Windows.

## Source layout

- include/topbot/module_api.h — versioned C ABI contract shared by the DLLs and Host.
- modules/input/input.cpp — asynchronous keyboard input owner.
- modules/movement/movement.cpp — placement route to timed movement pulses.
- modules/reflex/reflex.cpp — command/event sequencing and deadline state machine.
- modules/lifecycle/lifecycle.cpp — session lifecycle and watchdog heartbeat.
- src/module_runtime.cpp — Host-side DLL loader and C ABI adapter.
- src/live_runtime.cpp — Host event loop, one-action calibration cycle, visual reconciliation and queue feed.
- src/rules.cpp, src/planner.cpp, src/state_manager.cpp — game model, route validation and authoritative state.

See MODULE_ARCHITECTURE.md for module responsibilities and state transitions.
