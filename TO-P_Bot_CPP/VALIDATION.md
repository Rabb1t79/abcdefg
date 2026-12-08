# Validation report — Native C++ live runtime 0.2

Date: 2026-12-09

## Local build and native checks

- GCC 14.2 / CMake 3.31: production and local validation targets built successfully; CTest 1/1 passed; executable reported 68/68 native assertions passed.
- GCC emitted one `-Wfree-nonheap-object` diagnostic in optimized `Planner::plan` around vector reserve/append; the build completed and tests passed. This warning should be reviewed on the MSVC build and not treated as a proven defect or dismissed without investigation.
- Clang 17 and AddressSanitizer/UndefinedBehaviorSanitizer results were part of the prior v0.2 validation record; the current container rerun specifically confirmed the GCC build and CTest above.

## Differential checks against the supplied Python v4 reference

| Area | Cases | Exact matches | Details |
|---|---:|---:|---|
| TOP evaluator | 1,500 | 1,500 | 250 random boards for each of six strategies; score and exported feature fields |
| SRS/BFS placement enumeration | 350 | 350 | candidate count/order, rotation, x/y, last-rotation flag and action path |
| HOLD/Next planner | 60 | 60 | root branch, HOLD decision, selected piece/placement, normal/HOLD scores and queue advancement |

## Fixed planner examples

- Empty HOLD: current T, Next `I O L Z ...`; normal score `-418`, HOLD score `-330`; choose HOLD, play I, store T, next queue begins with O.
- Occupied HOLD: current J, HOLD I, Next `O I L Z ...`; normal score `-360`, HOLD score `-330`; choose exchange, play I, store J, queue still begins with O.

## Phase 2 vision/runtime checks

- Synthetic board sampling and Next segmentation: passed.
- Trusted Next[0] spawn trigger from one chromatic mino: passed.
- Spawn offset inference and route revalidation: passed for the tested unique cases.
- Low-chroma Ghost-like spawn pixel rejection: passed.
- Queue prefix handling, foreground-loss abort, key-up cleanup and recovery latch: covered by local native tests / compile checks.
- The Linux build compiles the full live control flow through non-Windows platform stubs; this does not validate GDI or SendInput on Windows.

## Scope limits

The Windows-specific GDI/SendInput path passed hosted MSVC x64 build and artifact packaging in Actions run 48121352656. It has not yet been tested inside TO-P on Windows 10. The latest spawn-handoff/preplan/Ghost-shadow changes are compile-checked by that run, but still need live verification. Live gameplay can still expose capture-coordinate, title matching, color threshold, Ghost/HOLD preview, natural T-Spin lock or frame timing differences. Start from a fresh single-player game with an empty field. Passing synthetic tests does not prove live-game reliability or long-run stability.

Repository policy keeps test sources, probes and differential fixtures under the ignored `.local/` directory; they are supplied only in the development ZIP and are intentionally absent from the tracked GitHub tree. This report records the local results from that development bundle.
