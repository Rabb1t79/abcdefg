# TO-P Bot — Native modular runtime

This is a Windows C++17 TO-P bot focused first on reliable basic play: move, rotate, HOLD, hard-drop, keep its internal board continuous, and earn ordinary line-clear game points. Advanced Tetris techniques and deeper search are deliberately not the focus of this runtime milestone.

The live executable loads four independent native DLLs from the same directory:

- **TopBot.Input.dll** — keyboard input ownership. One worker serializes key-down, hold, key-up, cancellation and completion events.
- **TopBot.Movement.dll** — movement skills. It compiles validated movement actions into timed input pulses. The default GUI groups up to four consecutive same-direction horizontal cells into a bounded batch, then verifies the observed endpoint; rotations, HOLD and hard-drop remain individually verified.
- **TopBot.Reflex.dll** — brainstem. It validates command IDs, pulse ordering, key-down/key-up pairing and execution deadlines.
- **TopBot.Lifecycle.dll** — heart. It owns the session lifecycle state and watchdog heartbeat, and latches recovery if the Host stops making progress.

## Windows GUI

Run `topbot_gui.exe` from the extracted package. The panel includes the game-window title keyword, movement speed, search depth, execution mode, start/pause, exit and a separate scrollable runtime-log pane. The default is bounded continuous movement at 150% input timing with depth 2 and beam width 8. Pausing waits for the current piece to lock and the next board state to be visually confirmed.

topbot_gui.exe is the recommended Windows launcher and presents the controls and live console output in one window. topbot_live.exe remains available as the console/debug launcher. Both use the same lifecycle composition root and the same native modules. Cross-DLL communication uses a versioned C ABI with fixed-width POD records; C++ containers, strings and exceptions never cross the boundary.

## Runtime behavior — concurrent lanes

The Host runs separate asynchronous lanes rather than a single action/verify/replan chain:

- **Input lane:** Input.dll owns one worker and serializes physical key pulses. Only one key pulse is sent at a time because the game has one keyboard stream; the other work lanes do not wait behind that key pulse.
- **Vision lane:** a dedicated worker continuously captures the game, reads the board and Next queue, locates the active piece on demand, and calculates the corrective route. The Host consumes its latest result without blocking the capture worker.
- **Planner lane:** two workers calculate the current placement and pre-plan the following piece. The next-piece plan starts while the current piece is still being moved and checked.
- **Logger lane:** writes board snapshots and timing records away from the control path.

The Host starts from a fresh empty single-player field. It localizes the active piece and validates a route, then groups at most four consecutive same-direction horizontal cells into one asynchronous input batch. Each batch is followed by a fresh visual endpoint check and route recomputation from the observed position. Rotations, soft-down, HOLD and hard-drop are sent as isolated operations; the next plan is prepared in parallel. This is deliberately a bounded pipeline rather than a blind full-route batch. HOLD is limited to one attempt per piece cycle, uses a conservative score margin, and is visually verified separately.

### Coordinated correction and time

All planner jobs carry a coordinator **epoch**. Under normal operation, input, vision and planning overlap. If an action has no effect, moves the wrong number of cells, rotates to an unexpected orientation, or visual verification becomes abnormal, the coordinator enters **CORRECTING**:

1. The planner's logical clock is frozen and in-flight results from the old epoch are invalidated.
2. The Vision lane keeps capturing so the controller can obtain a fresh position.
3. The current bounded input chunk is allowed to finish; the Vision lane localizes the actual position and recomputes the remaining route. Stale plans are not reused after an unexpected result.
4. The actual settled board is adopted, old-epoch planner results are discarded, and the next plan is started from the reconciled state.

This prevents a delayed lane from making the other lanes start their timers late or applying results computed before the correction. A 10ms budget is measured for each accepted visual compute sample: capture, board recognition, active-piece localization and route search. Over-budget samples are rejected and retried. Waiting for the game's next displayed frame is separate from that compute budget; Windows desktop presentation is not hard real-time.

The Vision lane also reads Next at a low rate because this project has no verified native queue interface. F8 remains a manual diagnostic.

## Important truth about confirmation and score

Input.dll completion proves only that the OS key events were sent and released. It is not treated as proof that movement succeeded. The Vision lane verifies each bounded horizontal chunk and recalculates from the observed position. At lock, it removes the next piece from the captured frame, normalizes complete rows during line-clear transitions, and adopts the settled board. A remaining stable mismatch is reconciled from the actual board rather than blindly retaining the prediction.

This is a screen-based observer, not a game-native state API. Color sampling, display timing and the 10ms acceptance budget still require real-machine validation; keep the first tests supervised.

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

- topbot_gui.exe
- topbot_live.exe (console/debug launcher)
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
- include/topbot/async_lanes.hpp, src/async_lanes.cpp — continuous Vision lane, two-worker Planner lane and epoch-based LaneCoordinator.
- src/live_runtime.cpp — Host event loop, asynchronous lane orchestration, visual reconciliation and recovery synchronization.
- src/rules.cpp, src/planner.cpp, src/state_manager.cpp — game model, route validation and authoritative state.

See MODULE_ARCHITECTURE.md for module responsibilities and state transitions.
