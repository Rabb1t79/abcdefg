# TO-P Bot — Native C++ migration (Phase 2)

This is a standalone C++17 project inside the `Rabb1t79/abcdefg` repository. It migrates the user's Python TO-P bot into a typed, multi-module native Windows application. Phase 2 adds the first Windows live runtime: GDI window capture, board/Next recognition, SendInput actions, HOLD and Next-driven lock handoff. It is an initial live integration, not yet a validated replacement for the Python baseline.

## Included capabilities

- Fixed-size 10x22 bitboard and typed current/Next/HOLD state.
- Seven tetromino masks, the current bot's SRS/I kick tables, reachable-placement BFS and direct-harddrop route search.
- Lock, line-clear, current bot's T-Spin corner test, B2B/Combo bookkeeping.
- Port of the recovered TOP Lua feature extraction and scoring functions.
- Beam planner with v4 HOLD semantics: empty HOLD stores current and consumes Next[0]; occupied HOLD swaps without advancing Next.
- Versioned authoritative state manager. Vision is evidence and never overwrites the board automatically.
- Version-checked plans, guarded handoff state machine and explicit recovery acceptance.
- Structured JSON-lines diagnostics with board version and board hash.
- Win32 SendInput adapter, including C for HOLD and Space for hard drop.
- GDI BitBlt capture of the visible game client area.
- Python v4 reference-layout board sampling and Next row-run/color recognition.
- Trusted Next[0] single-cell spawn detection; the first mino's sampled color must agree with Next[0], but never overrides the preview type.
- The handoff comparison filters only the model-predicted landing-shadow cells for this expected piece, and only from a temporary screenshot copy.
- Inferred spawn-row offset is carried into route planning; routes are revalidated from the observed start state.
- Win32 F8/F9/F10 hotkeys, foreground checks and best-effort key-up cleanup.
- Detached next-piece preplanning is now marked valid and consumed when ready. If the piece has naturally fallen, the original target is kept when a direct-harddrop route can be revalidated from the observed position.
- Two-phase lock handoff: the predicted state commits only after the trusted next spawn is observed.
- Bounded capture/spawn deadlines and latched recovery pause; uncertain state cannot be resumed with stale data.

## Important limitations

- Start from a fresh single-player game with an empty board. Mid-game attach is not implemented.
- HOLD is assumed empty unless supplied with `--hold I` (or another piece); HOLD-box visual recognition is not yet implemented.
- Ghost filtering is limited to the expected piece's projected landing shadow at handoff. Full-field Ghost suppression and animation-aware pixel classification remain incomplete. Visual data cannot overwrite the authoritative model; uncertain observations still cause a safe pause.
- Complex soft-drop recovery routes are not executed in this phase; they are rejected before input. T-Spin natural-lock timing still needs live verification.
- A visible-board mismatch above the configured threshold pauses before state commit. This is a safety gate, not automatic recovery.
- The Windows GDI/SendInput path passed hosted MSVC x64 build and artifact packaging (Actions run 48121352656). It has not yet been tested inside TO-P on Windows 10.
- No claim is made that all of TOP's private native orientation tables or T-Spin mini/kick nuances have been recovered.
- This is not yet a drop-in replacement for `bot.py`.

## Build

Requires CMake 3.20+ and a C++17 compiler. On Windows, use the repository's **TO-P Bot C++ Windows build** workflow to build with hosted MSVC and download the `TO-P_Bot_CPP_Windows_x64` artifact.

Local production build:

```powershell
cmake -S TO-P_Bot_CPP -B build -A x64 -DTOPBOT_BUILD_TESTS=OFF
cmake --build build --config Release --parallel
.\build\Release\topbot_cli.exe --demo
```

On Linux/macOS, CMake builds the portable core and a live executable stub for compile checking. Actual window capture and input require Windows.

## Local-only validation

The repository's `AGENTS.md` requires tests, fixtures, smoke programs and differential probes to remain in the ignored `.local/` area. They are included in the development ZIP but intentionally not committed to the repository. With the development ZIP extracted, run:

```powershell
cmake -S . -B build -A x64 -DTOPBOT_BUILD_TESTS=ON -DTOPBOT_BUILD_VALIDATION_TOOLS=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
py .local/tools/differential_eval.py --probe build/Release/topbot_eval_probe.exe --cases-per-strategy 250
py .local/tools/differential_placements.py --probe build/Release/topbot_placement_probe.exe --cases 350
py .local/tools/differential_planner.py --probe build/Release/topbot_planner_probe.exe --cases 60
```

The local validation run recorded exact matches for 1,500 evaluator cases, 350 placement cases and 60 HOLD/Next planner cases, with 68 native assertions passing. These are algorithm and synthetic tests, not proof of long-run live-game stability.

## Architecture

- `include/topbot/types.hpp`: closed enums and fixed-size domain types.
- `src/board.cpp`: bitboard operations and line clearing.
- `src/rules.cpp`: piece geometry, SRS, reachability, lock and transition rules.
- `src/evaluator.cpp`: TOP Lua-derived evaluator and legacy heuristic.
- `src/planner.cpp`: beam search and HOLD/queue semantics.
- `src/state_manager.cpp`: sole owner of authoritative game state; observations are evidence only.
- `src/pipeline.cpp`: validated handoff state machine with version checks.
- `src/diagnostics.cpp`: structured diagnostic events.
- `platform/win32/win32_input.cpp`: Win32 keyboard injection.
- `platform/win32/win32_capture.cpp`: window discovery, foreground control and GDI client-area capture.
- `src/vision.cpp`: board and Next recognition using Python v4 reference geometry and thresholds.
- `src/live_runtime.cpp`: bounded live loop, spawn handoff, preplanning and two-phase lock commit.

## References and migration status

The development ZIP keeps Python baselines and recovered Lua reference material under the ignored `.local/reference/` directory. They are not runtime dependencies and are intentionally not published in this repository folder.

- Phase 1: native rules, evaluator, planner, state and pipeline core — implemented and locally cross-checked.
- Phase 2: GDI capture, board/Next recognition, Win32 input and first live handoff — implemented; Windows build and TO-P live validation pending.
- Next: test first-piece bootstrap, preplan consumption, Ghost-aware handoff, input timing, HOLD, recovery latch and false-positive handling on Windows 10.

Keep the Python version as a fallback until the C++ live version has passed real gameplay and soak testing.
