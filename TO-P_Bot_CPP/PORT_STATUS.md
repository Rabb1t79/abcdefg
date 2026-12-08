# Migration status — 2026-12-09

## Phase 1: portable native core

- [x] C++17/CMake multi-module project.
- [x] Fixed-size typed board and game state.
- [x] Seven piece masks and SRS/I kick data copied from Python v4.
- [x] Reachable-placement BFS and direct-harddrop route search.
- [x] Lock, line-clear, B2B/Combo and current T-Spin model.
- [x] TOP Lua evaluator port and six strategy profiles.
- [x] Beam search with current/Next/HOLD queue semantics.
- [x] Version-guarded atomic state commit and explicit recovery gate.
- [x] Differential parity: evaluator 1,500/1,500; placements 350/350; HOLD/Next planner 60/60.
- [x] Local native test suite: 68 assertions passed.

## Phase 2: first Windows live runtime

- [x] Visible game window discovery and GDI client-area capture.
- [x] Python v4 reference-layout board and Next recognition.
- [x] Trusted Next[0] single-cell spawn detection and spawn-row inference.
- [x] Win32 F8/F9/F10 controls and SendInput actions (left/right/rotate/soft drop/HOLD/hard drop).
- [x] Detached next-plan worker and two-phase lock handoff.
- [x] Fixed preplan consumption: ready worker results are now eligible for the spawn handoff; target routes are revalidated from the observed spawn position.
- [x] Direct-harddrop route revalidation, foreground checks and key-up cleanup.
- [x] Recovery latch and JSONL diagnostics.
- [x] Linux compile-check and synthetic vision tests.

## Still pending

- [x] Hosted Windows MSVC x64 build and packaging succeeded (Actions run 48121352656); Windows 10 in-game validation remains pending.
- [ ] Mid-game attach and initial board/HOLD reconstruction.
- [ ] HOLD-box visual recognition.
- [x] Current expected piece's projected Ghost landing cells are filtered from a temporary handoff comparison copy.
- [ ] Full-field Ghost/animation filtering beyond the current expected piece's projected landing shadow.
- [ ] Live T-Spin natural-lock and complex soft-drop route verification.
- [ ] 100/300/1,000-piece soak runs and replay-based mismatch diagnosis.

## Delivery classification

This folder contains the C++ native core plus the first Windows live-runtime implementation. It is not yet a validated drop-in replacement for Python. Keep the Python source locally as the behavior baseline and fallback until MSVC and live TO-P testing pass.

Testing sources, fixtures and smoke probes are kept in the ignored `.local/` directory per the repository's `AGENTS.md` rules; they are not committed.
