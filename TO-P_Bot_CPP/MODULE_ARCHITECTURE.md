# Native module architecture

The target is a small, reliable body and brainstem before a more sophisticated planner. The first runtime boundary is four DLLs plus the Host:

- topbot_live.exe — lifecycle composition root; owns the authoritative model and the epoch-based lane coordinator.
- Vision lane — continuous capture, board/active-piece recognition and corrective route calculation.
- Planner lane — two worker threads for current placement and next-piece preplanning.
- Logger lane — asynchronous board snapshots and timing records.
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

The Host also owns three independent work lanes:

- **Input lane:** Input.dll worker executes one physical key pulse at a time. Keyboard actions stay serialized because there is only one game input stream.
- **Vision lane:** continuously captures frames, recognizes the settled board and Next queue, locates the expected active piece on a requested fresh frame, and computes the route from the observed coordinates.
- **Planner lane:** two worker threads calculate the current placement and a predicted next-piece placement concurrently with the active piece's input/vision cycle.
- **Logger lane:** writes snapshots and timing records asynchronously.

### Epoch coordinator

Every planner job is tagged with the current epoch. Under normal operation the lanes overlap. On a missed/extra movement, unexpected rotation, delayed localization or over-budget sample, the coordinator enters CORRECTING:

1. The planner logical clock is paused; pending and in-flight results from the old epoch are invalidated.
2. The Vision lane remains live and continues sampling. It is the sensor required to find the actual state.
3. The Input lane sends only a corrective primitive based on the latest observed state; no stale multi-key batch is resumed.
4. Once the observed position and corrective route agree, the coordinator increments the epoch and resumes planning from the synchronized state.

A timer that ran during correction cannot make another lane start late or publish an old result into the new state. This is an epoch barrier, not a thread-wide sleep: the Vision lane deliberately remains active while planner clocks are paused.

### Runtime flow

1. Bootstrap the first active piece and initial Next queue from a fresh empty game.
2. Submit the current placement to the Planner lane.
3. As soon as a placement is selected, submit a preplan for the following piece while the Input and Vision lanes handle the current piece.
4. Input executes one primitive. Vision independently captures the game, identifies the actual active piece and computes the next route.
5. The Host consumes that observation and sends the next primitive. A missed or overlong movement is corrected from the observed coordinates.
6. Hard drop is a separate primitive. Vision detects the next piece and removes its cells from the same observed board; the Host adopts the remaining actual settled field.
7. A matching next-piece preplan can be used only if the observed board and queue still match its source state. Otherwise it is discarded and recomputed.

HOLD is latched once per active-piece cycle. Its switch is visually verified before movement continues.

Each accepted Vision sample has a 10ms compute budget covering capture, board recognition, active-piece matching and corrective route search. Over-budget samples are discarded and resampled. Waiting for the display to present a new frame is separate from this compute budget; Windows is not a hard-real-time environment.

## State and score semantics

The Host records visual lock confirmation only after the next active piece is recognized and the settled board has been extracted from the same frame. If this observed board differs from the predicted transition, the observed board is adopted and the discrepancy is logged. This remains a screen-based observer rather than a game-native state API.

planner_score is an internal placement evaluation. predicted_game_points is the model's estimate of in-game points from the transition rules. The actual TO-P HUD score is not yet read.

## ABI and ownership rules

- All DLL boundaries use ABI version 1 and struct_size-checked C records.
- No STL types, C++ exceptions, C++ class instances or memory owned by one DLL cross the ABI.
- Input has one keyboard owner; Movement has no keyboard calls; Reflex owns no input; Lifecycle owns no game state.
- Each command has a nonzero command ID and a state version. A stale result cannot update a newer model state.
- The Host owns cancellation and shutdown order. All input is released before DLL unload.
