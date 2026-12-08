# TO-P Bot — Native modular runtime

This is a Windows C++17 TO-P bot focused first on reliable basic play: move, rotate, HOLD, hard-drop, keep its internal board continuous, and earn ordinary line-clear game points. Advanced Tetris techniques and deeper search are deliberately not the focus of this runtime milestone.

The live executable loads four independent native DLLs from the same directory:

- **TopBot.Input.dll** — keyboard input ownership. One worker serializes key-down, hold, key-up, cancellation and completion events.
- **TopBot.Movement.dll** — movement skills. It turns a validated placement route into timed input pulses, with longer timing for I-piece rotations and a post-drop settle interval.
- **TopBot.Reflex.dll** — brainstem. It validates command IDs, pulse ordering, key-down/key-up pairing and execution deadlines.
- **TopBot.Lifecycle.dll** — heart. It owns the session lifecycle state and watchdog heartbeat, and latches recovery if the Host stops making progress.

topbot_live.exe is the lifecycle composition root. It owns the authoritative game model, the current planner, the module instances and the handoff between pieces. Cross-DLL communication uses a versioned C ABI with fixed-width POD records; C++ containers, strings and exceptions never cross the boundary.

## Runtime behavior

1. The initial game bootstrap reads the first active-piece color and the Next preview from the visible game window. Start from a fresh single-player game with an empty field and empty HOLD.
2. The Next preview is refreshed by a low-frequency background scanner. It only extends a trusted queue prefix; it never changes the active piece, the board or the result of a placement.
3. The planner calculates and rule-validates a target route. Movement compiles it into key pulses.
4. Input runs the complete pulse sequence on its worker thread. The Host stays responsive and computes the next plan concurrently.
5. Reflex checks the ordered input events and the deadline. When the hard-drop pulse, key release and post-drop settle interval have completed, the Host commits the predicted model transition and advances the state version.
6. Lifecycle monitors the Host heartbeat. A timeout or uncertain input result cancels further execution and latches recovery.

The normal action loop is **not gated by a screenshot after every movement or lock**. F8 remains an explicit manual vision dump. The background Next scanner still uses GDI capture to read the queue because the game does not expose a verified native queue interface in this project.

## Important truth about confirmation and score

Input.dll completion proves that Windows accepted the requested key-down/key-up events and that the module completed its timing sequence. It does **not** prove that the game processed every key or that a piece visibly locked.

For that reason the Host records **predicted_lock_committed**, not **lock_confirmed**. It advances the authoritative internal model from the validated game rules and clearly labels the result as a prediction. There is not yet a verified in-game state API or a trustworthy continuous board auditor. A missed game input can therefore cause model/game divergence; this version is suitable for short, supervised tests, not unattended long games.

The score shown in runtime logs is **predicted_game_points**, calculated by the current transition model from line clears, combo and B2B state. It is **not** a read of the game's HUD score. **planner_score** is a separate internal placement evaluation and is never presented as the game score.

## Current capabilities and limits

- Typed 10x22 bitboard, seven tetromino shapes, SRS/I kick tables, reachability search and direct-hard-drop route verification.
- Existing planner and HOLD/Next semantics remain in the C++ core. The advanced planner is not yet a separate DLL.
- The first active piece is visually bootstrapped; later pieces come from the trusted Next queue.
- HOLD state defaults to empty. Use --hold I only when the game begins with I already in HOLD.
- Mid-game attach, automated HOLD-box reading, full-field Ghost filtering, continuous board auditing and exact game-HUD score reading are not implemented.
- The route controller uses modelled spawn coordinates after the initial piece. Gravity-level calibration and long-run timing still need in-game validation.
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
- src/live_runtime.cpp — Host event loop, bootstrap, queue feed, plan scheduling and predicted-state handoff.
- src/rules.cpp, src/planner.cpp, src/state_manager.cpp — game model, route validation and authoritative state.

See MODULE_ARCHITECTURE.md for module responsibilities and state transitions.
