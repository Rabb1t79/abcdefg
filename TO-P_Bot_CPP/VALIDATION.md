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

The feature branch feat/tetris-closed-loop-calibration now contains four DLL targets plus three asynchronous Host lanes:
- TopBot.Input.dll
- TopBot.Movement.dll
- TopBot.Reflex.dll
- TopBot.Lifecycle.dll

The Host dynamically loads all four DLLs and validates ABI v1. The Input DLL worker owns the single physical keyboard stream. A separate Vision lane continuously captures, reads the board/Next queue, localizes the active piece and calculates corrective routes. A two-worker Planner lane computes the current placement and pre-plans the following piece while input and vision continue. An asynchronous logger writes board snapshots and timing records.

The LaneCoordinator tags planner work with an epoch. On an action anomaly or delayed/over-budget verification it freezes planner logical time, invalidates old-epoch results, keeps the Vision lane live and allows corrective input. Once the actual position is observed and synchronized, it resumes all planner work under a new epoch. Only keyboard pulses are serialized; the other work lanes overlap.

Every accepted Vision compute sample is measured against 10ms for capture, board recognition, active-piece matching and route search. Over-budget samples are logged and discarded. This budget is not a Windows hard-real-time guarantee for display presentation. The runtime and timing still require measurement on the target Windows 10 machine.

## CI status

The asynchronous lane implementation is pending its Windows MSVC x64 build/package and Linux core check. The latest artifact must match the exact commit that passes both jobs. A successful CI build is a compile/package check, not an in-game validation.

## Known limitations

- Input.dll completion proves the Windows input sequence was submitted and released; it cannot prove the game processed every key.
- predicted_game_points is computed by the rules model. The actual game HUD score is not read yet.
- Screen-based active-piece color recognition depends on TO-P rendering and cell sampling thresholds. Real-game validation is required to confirm all piece colors and spawn/rotation states are localized reliably.
- The 10ms budget is not a hard-real-time promise for Windows or frame presentation. It is a measured acceptance budget; capture overruns are recorded and retried without issuing the next action.
- The current GDI capture is CPU-based. The RTX 3070 is not used by this path; no CUDA dependency has been added because the 10x22 board matching is small and CPU-resident.
- The Vision lane's Next read remains screen-based because no verified native queue interface is available. It does not own the active-piece or lock decision.
- The current basic phase uses direct horizontal/rotation routes followed by hard drop. Advanced natural-lock/T-Spin timing and complex soft-drop routes are not part of this first modular implementation.
- Real Windows 10 TO-P testing is still required for input acceptance, I-piece rotations, HOLD behavior, gravity timing, score agreement and short-run stability.

Use a fresh single-player game with an empty field and empty HOLD for the first supervised test. Keep the Python v4 baseline as fallback.
