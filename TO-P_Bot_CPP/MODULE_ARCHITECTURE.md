# Native module architecture

The target is a small, reliable body and brainstem before a more sophisticated planner. The first runtime boundary is four DLLs plus the Host:

- topbot_live.exe — lifecycle composition root; owns the authoritative model, preview feed, planner scheduling and state commits.
- TopBot.Input.dll — hands; exclusive keyboard injection and key timing.
- TopBot.Movement.dll — legs; converts a validated logical route into timed motion pulses.
- TopBot.Reflex.dll — brainstem; validates asynchronous action-event sequences and deadlines.
- TopBot.Lifecycle.dll — heart; owns session states and a watchdog heartbeat.

## Responsibilities

### Input.dll — hands

- Owns the only keyboard injection path.
- Runs a single worker thread and accepts one action batch at a time.
- Sends key-down, waits the requested hold interval, sends key-up, then waits the configured inter-action gap.
- Emits ACCEPTED, STARTED, KEY_DOWN_SENT, KEY_UP_SENT, SEQUENCE_COMPLETED, CANCELLED or FAILED.
- Foreground ownership is checked before each key-down. Key-up is always attempted even when focus is lost.
- Cancellation wakes the worker and releases the currently held key.

An Input completion proves the OS input sequence was submitted and released; it is not a game-side acknowledgement.

### Movement.dll — legs

- Accepts the piece type, HOLD decision and rule-validated route from the planner.
- Compiles route primitives into timed Input pulses.
- Applies longer hold/settle timing to I-piece rotations.
- Appends hard drop and a post-drop settle interval in this basic-placement phase.
- Contains no Win32 API calls and does not own keyboard state.

This keeps movement timing separate from strategic placement selection.

### Reflex.dll — brainstem

- Binds one command_id to one state_version.
- Validates the ACCEPTED -> STARTED -> KEY_DOWN / KEY_UP ... -> SEQUENCE_COMPLETED event order.
- Rejects duplicated, missing or out-of-order pulse events.
- Applies a bounded deadline and reports completed, cancelled, failed or timed out.
- Does not claim to know whether the game processed the injected key.

### Lifecycle.dll — heart

- Owns COLD, READY, RUNNING, PAUSED, RECOVERY_REQUIRED, STOPPING and STOPPED session states.
- Accepts explicit Host lifecycle transitions.
- Runs its own watchdog thread. While RUNNING, it requires regular Host heartbeats. A missed heartbeat latches RECOVERY_REQUIRED.
- Prevents the Host from treating a stale/uncertain run as a normal pause and resuming it with an old model state.

The Host must observe watchdog recovery, cancel Input, and latch its own recovery state. The watchdog does not reach across DLL ownership boundaries to modify another module's state.

## Host ownership and async handoff

The executable is the composition root. It loads all DLLs from its own directory, validates ABI version 1, creates instances, starts the asynchronous Next-preview feed and releases/destroys modules in reverse ownership order.

The Host is the only owner of the authoritative C++ GameState. DLLs receive copied POD requests and return events. No DLL worker writes directly into the Host's board, HOLD or queue.

The live flow is:

1. Bootstrap the first active piece and initial Next queue from a fresh empty game.
2. Select a target placement from the model.
3. Submit exactly one primitive to Movement/Input.
4. After input completion, capture one fresh frame and locate the active piece by color against the known settled board.
5. Recompute the route from the observed x/y/rotation. Repeat until the target placement is reachable without further lateral/rotation actions.
6. Send hard drop as a separate primitive. Wait for the next piece to appear, locate it, remove its cells from the observed board, and adopt the remaining observed settled field.
7. Only then advance the current-piece/queue/HOLD state and plan the next piece.

HOLD is latched once per active-piece cycle. Its switch is visually verified before any movement is sent. The low-frequency Next scanner remains an independent queue source; it does not control movement.

Each accepted verification sample is limited to a 10ms wall-clock budget from the start of capture through board recognition, active-piece matching and decision. An over-budget sample is recorded and rejected; no following movement is issued from that sample. The board snapshot is written on a background logger thread to avoid blocking the control path.

## State and score semantics

The Host records visual lock confirmation only after the next active piece is recognized and the settled board has been extracted from the same frame. If this observed board differs from the predicted transition, the observed board is adopted and the discrepancy is logged. This remains a screen-based observer rather than a game-native state API.

planner_score is an internal placement evaluation. predicted_game_points is the model's estimate of in-game points from the transition rules. The actual TO-P HUD score is not yet read.

## ABI and ownership rules

- All DLL boundaries use ABI version 1 and struct_size-checked C records.
- No STL types, C++ exceptions, C++ class instances or memory owned by one DLL cross the ABI.
- Input has one keyboard owner; Movement has no keyboard calls; Reflex owns no input; Lifecycle owns no game state.
- Each command has a nonzero command ID and a state version. A stale result cannot update a newer model state.
- The Host owns cancellation and shutdown order. All input is released before DLL unload.
