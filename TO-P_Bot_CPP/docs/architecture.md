# Architecture and state invariants

## Why the C++ port starts with the model

The failure seen in the Python v4 run is not evidence that Python cannot perform the task. The observed problem is that visual observations, predicted boards and queue/HOLD state could drift independently. Native migration is being used to create a stricter module boundary and compile-time domain types; the key correction is architectural, not merely a language switch.

## Authoritative state vs observation

\`GameState\` is authoritative. \`Observation\` is external evidence. \`StateManager::observe\` compares an observation against the expected board and reports cell-level \`missing\`/\`added\` sets. It never assigns the observation to the state. A caller may choose \`accept_recovery\` only after at least three distinct stable frames.

## Versioned plans

Every \`Plan\` carries \`based_on_version\`. \`StateManager::commit_lock\` rejects a plan unless its version matches the current state version. Successful commit updates board, B2B, combo, HOLD, current piece and queue as one operation, then increments the version.

## Pipeline state machine

Expected flow:

\`Idle -> PlanReady -> Executing -> AwaitingLock -> AwaitingSpawn -> PlanReady\`

Any version mismatch, spawn mismatch or illegal handoff transitions to \`RecoveryRequired\`. The controller does not wait forever or silently retry an invalid ticket.

## Known model limitations

- Board model uses fixed 10x22 geometry and the same 2 hidden rows as Python v4.
- Piece masks and kick tables are moved from the supplied Python implementation. They are not independently re-derived from TOP's internal data.
- TOP evaluator preserves the ported Lua feature rules. A 1,500-board random differential suite matches the Python v4 reference exactly for the tested strategies and features.
- T-Spin test reflects the current Python model's three-corner/front-corner classification; it is not a claim of complete guideline/TOP mini-kick parity.
- Phase 2 now includes the GDI capture adapter, reference-layout board/Next recognizer, Win32 input adapter and first live handoff loop. The Windows-specific path still needs an MSVC build and real TO-P validation.

## Differential parity snapshot

The current native implementation was checked against the preserved Python v4 reference using deterministic random seeds:

- TOP evaluator: 1,500/1,500 exact matches across six strategies, including all extracted feature fields.
- Placement BFS: 350/350 exact matches, including enumeration order and action routes.
- HOLD/Next beam planner: 60/60 exact matches for branch choice, placement, scores and queue cursor.

These checks establish parity for the tested model inputs. The native suite reports 68 assertions and passed in the local GCC 14.2 build. Prior v0.2 development validation also recorded Clang 17 and AddressSanitizer/UndefinedBehaviorSanitizer success; those configurations were not rerun in this repository-staging pass. They do not validate the Windows GDI path, actual TO-P frame timing, keyboard sampling or long-run live recognition.

## Phase 2 live runtime boundary

The Windows live runtime captures the visible client area using GDI and feeds immutable RGB frames to \`BoardRecognizer\`. \`Win32Input\` sends discrete key events. \`LiveRuntime\` coordinates the plan/execute/lock/spawn phases and only commits the predicted state after the trusted Next[0] spawn is detected and the observed settled field passes the configured comparison gate.

The initial live implementation deliberately supports only routes that can be revalidated as horizontal movement/rotation followed by direct hard drop. If the required route depends on complex soft-drop recovery, or if the observed board differs beyond the threshold, it enters the recovery latch rather than continuing with an uncertain state. This is a safe first live boundary, not full feature parity with the Python bot.