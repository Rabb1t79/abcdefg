# Validation report — Native modular runtime

Date: 2026-12-09

## Existing core baseline

The native game model and planner had previously passed:
- TOP evaluator differential cases: 1,500 / 1,500 exact matches.
- Placement/SRS/BFS differential cases: 350 / 350 exact matches.
- HOLD/Next planner differential cases: 60 / 60 exact matches.
- Native assertion suite: 68 assertions passed.

These checks validate the historical core algorithms; they do not validate the new asynchronous DLL runtime or real game behavior.

## Modular runtime implementation

The feature branch feat/tetris-native-modules-phase1 now contains four DLL targets:
- TopBot.Input.dll
- TopBot.Movement.dll
- TopBot.Reflex.dll
- TopBot.Lifecycle.dll

The Host dynamically loads all four and validates ABI v1. The controller now submits one primitive at a time, drains the input event, captures the board, localizes the active piece, and computes the corrective route from the observed position before it can send the next primitive. The route calculation is included in the measured verification budget. HOLD is latched once per piece. After hard drop, the next active piece is identified and the observed settled board is adopted before advancing the model.

A 10ms wall-clock verification budget is enforced for accepted samples. Over-budget samples are logged and rejected; no next movement is issued from them. The capture and recognition timings still require measurement on the target Windows 10 machine.

## CI status

An earlier three-module snapshot passed hosted MSVC x64 build/package and Linux compile check in Actions run 48130770689. That run predates the Lifecycle DLL and is not evidence that the latest four-module branch builds.

The latest four-module commits trigger the repository workflow TO-P Bot C++ Windows build. Check the branch Actions run for the exact commit before treating the latest artifact as built. A successful CI build is a compile/package check, not an in-game validation.

## Known limitations

- Input.dll completion proves the Windows input sequence was submitted and released; it cannot prove the game processed every key.
- predicted_game_points is computed by the rules model. The actual game HUD score is not read yet.
- Screen-based active-piece color recognition depends on TO-P rendering and cell sampling thresholds. Real-game validation is required to confirm all piece colors and spawn/rotation states are localized reliably.
- The 10ms budget is not a hard-real-time promise for Windows or frame presentation. It is a measured acceptance budget; capture overruns are recorded and retried without issuing the next action.
- The current GDI capture is CPU-based. The RTX 3070 is not used by this path; no CUDA dependency has been added because the 10x22 board matching is small and CPU-resident.
- The low-frequency Next scanner remains screen-based because no verified native queue interface is available. It does not gate individual movements or locks.
- The current basic phase uses direct horizontal/rotation routes followed by hard drop. Advanced natural-lock/T-Spin timing and complex soft-drop routes are not part of this first modular implementation.
- Real Windows 10 TO-P testing is still required for input acceptance, I-piece rotations, HOLD behavior, gravity timing, score agreement and short-run stability.

Use a fresh single-player game with an empty field and empty HOLD for the first supervised test. Keep the Python v4 baseline as fallback.
