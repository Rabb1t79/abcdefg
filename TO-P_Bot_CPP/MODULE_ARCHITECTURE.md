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

1. Bootstrap the initial piece and initial Next queue from a fresh empty game.
2. Build a candidate placement and validate its route against the current model.
3. Start the next-piece preplan on a worker while the current movement batch is executing.
4. Submit the placement to Movement; Movement compiles it; Input serializes the pulses.
5. Reflex checks input events asynchronously. The Host continues polling lifecycle/input events and refreshing Next preview independently.
6. After hard-drop input completion and the post-drop settle interval, the Host commits the predicted model transition and advances the state version.

The screenshot pipeline is not called after every move or lock and does not gate placement commit. The Next panel is still read by a background scanner at a low rate because the piece sequence is not otherwise exposed to the current process. F8 is a manual visual diagnostic.

## State and score semantics

The Host records predicted_lock_committed. It does not call it externally verified because SendInput cannot prove that the game accepted the event or locked the piece. Continuous native game-state access / an independent board auditor is a future Sensor integration, not part of these four control DLLs.

planner_score is an internal placement evaluation. predicted_game_points is the model's estimate of in-game points from the transition rules. The actual TO-P HUD score is not yet read.

## ABI and ownership rules

- All DLL boundaries use ABI version 1 and struct_size-checked C records.
- No STL types, C++ exceptions, C++ class instances or memory owned by one DLL cross the ABI.
- Input has one keyboard owner; Movement has no keyboard calls; Reflex owns no input; Lifecycle owns no game state.
- Each command has a nonzero command ID and a state version. A stale result cannot update a newer model state.
- The Host owns cancellation and shutdown order. All input is released before DLL unload.
