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

The Host dynamically loads all four, validates ABI v1, submits movement batches asynchronously, drains ordered input events, and advances the internal predicted game state after sequence completion plus the post-drop settle interval. The Next preview is refreshed by a low-frequency background scanner. Ordinary movement and lock progression do not wait for screenshots.

## CI status

An earlier three-module snapshot passed hosted MSVC x64 build/package and Linux compile check in Actions run 48130770689. That run predates the Lifecycle DLL and is not evidence that the latest four-module branch builds.

The latest four-module commits trigger the repository workflow TO-P Bot C++ Windows build. Check the branch Actions run for the exact commit before treating the latest artifact as built. A successful CI build is a compile/package check, not an in-game validation.

## Known limitations

- Input.dll completion proves the Windows input sequence was submitted and released; it cannot prove the game processed every key.
- predicted_game_points is computed by the rules model. The actual game HUD score is not read yet.
- The Host model advances on the validated input sequence plus configured settle timing. Without an independent game-side state API or board auditor, a missed input may cause model/game divergence.
- The low-frequency Next scanner remains screen-based because no verified native queue interface is available. It does not gate individual movements or locks.
- The current basic phase uses direct horizontal/rotation routes followed by hard drop. Advanced natural-lock/T-Spin timing and complex soft-drop routes are not part of this first modular implementation.
- Real Windows 10 TO-P testing is still required for input acceptance, I-piece rotations, HOLD behavior, gravity timing, score agreement and short-run stability.

Use a fresh single-player game with an empty field and empty HOLD for the first supervised test. Keep the Python v4 baseline as fallback.
