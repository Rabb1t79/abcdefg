# Migration status — 2026-12-09

## Core model and planner

- [x] C++17 typed 10x22 bitboard and state model.
- [x] Seven tetromino shapes, SRS/I kick tables and reachable-placement BFS.
- [x] Direct-hard-drop route verification.
- [x] Lock, line-clear, B2B/Combo and current T-Spin model.
- [x] TOP evaluator and existing HOLD/Next planner retained in the core.
- [x] Version-guarded authoritative state commits.
- [x] Historical core differential parity: evaluator 1,500/1,500; placements 350/350; HOLD/Next planner 60/60; 68 native assertions passed.

## Modular body / brainstem runtime

- [x] TopBot.Input.dll: single-owner asynchronous keyboard input, timed key-down/key-up pulses, ordered events, cancellation and key release.
- [x] TopBot.Movement.dll: movement route compiler, HOLD, normal movement, I-piece rotation timing and hard-drop/settle sequence.
- [x] TopBot.Reflex.dll: command/state version binding, event-order validation, key-down/key-up pairing and deadline.
- [x] TopBot.Lifecycle.dll: session states and independent watchdog heartbeat.
- [x] Versioned C ABI with struct_size checks; no C++ STL ownership crosses DLL boundaries.
- [x] Host-side DLL loader and C ABI adapter.
- [x] Host runs movement asynchronously and preplans the next placement while input runs.
- [x] Main action loop no longer waits for a screenshot after each movement or lock.
- [x] Next preview is read by a low-frequency background scanner and only extends a trusted queue prefix.
- [x] Internal game model advances after the asynchronous input sequence and post-drop settle complete; commits are labelled as predicted, not game-confirmed.
- [x] Planner evaluation and predicted game points are logged separately.

## Not yet validated / deliberately deferred

- [ ] Latest four-DLL branch build must pass both hosted MSVC x64 and Linux compile checks.
- [ ] Windows 10 TO-P short supervised gameplay validation.
- [ ] Verify real key timing, I-piece rotation, HOLD and hard-drop reception in the actual game.
- [ ] Independent game-side/board auditor to detect missed input without gating every action on screenshots.
- [ ] Actual TO-P HUD score reading; current predicted_game_points is model-derived, not a HUD read.
- [ ] Mid-game attach, HOLD-box visual reading, full-field Ghost filtering, natural-lock/T-Spin choreography and long-run soak tests.

## Safety semantics

Input module completion means that the OS input sequence was injected and released. It does not prove the game processed the input or locked the piece. The Host therefore records predicted_lock_committed; divergence detection by an independent native game-state interface or a low-frequency auditor remains future work. Do not treat this first modular build as safe for unattended long games.

Python v4 remains a local behavioral reference and fallback. Its existing recognition implementation is not a runtime dependency of the C++ DLLs.
