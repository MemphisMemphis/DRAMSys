# WD3 Branch Notes

This page summarizes the code that differs from `origin/master` on the current `WD3` branch. The branch is an experimental DDR3/3D timing and controller-scheduling line; use these notes to distinguish branch-specific behavior from the baseline DRAMSys 5.0 implementation.

## Summary of Changes

| Area | Branch change | Primary files |
| --- | --- | --- |
| DDR3 timing | New `Checker3D` implementation selected for DDR3, with 5-cycle `tRDWR`, payload-derived `data_cycles`, an inter-bank RD bubble, and extended auto-precharge release timing | [`Checker3D.h`](../../src/libdramsys/DRAMSys/controller/checker/Checker3D.h), [`Checker3D.cpp`](../../src/libdramsys/DRAMSys/controller/checker/Checker3D.cpp), [`Controller.cpp`](../../src/libdramsys/DRAMSys/controller/Controller.cpp) |
| DDR3 data duration | Data transfer time is derived from payload length instead of the fixed default burst duration | [`MemSpecDDR3.cpp`](../../src/libdramsys/DRAMSys/configuration/memspec/MemSpecDDR3.cpp) |
| Aging scheduler | New `AgeGrpFrFcfs` scheduler with per-bank age counters and `MaxAgeWaited` config | [`AgePayload.h`](../../src/libdramsys/DRAMSys/controller/scheduler/AgePayload.h), [`SchedulerGrpFrFcfs.h`](../../src/libdramsys/DRAMSys/controller/scheduler/SchedulerGrpFrFcfs.h), [`SchedulerGrpFrFcfs.cpp`](../../src/libdramsys/DRAMSys/controller/scheduler/SchedulerGrpFrFcfs.cpp) |
| Controller concurrency | One `SC_METHOD` split into four `SC_THREAD`s | [`Controller.h`](../../src/libdramsys/DRAMSys/controller/Controller.h), [`Controller.cpp`](../../src/libdramsys/DRAMSys/controller/Controller.cpp) |
| Response trigger | `RespQueueFifo::getTriggerTime()` uses `>=` instead of `>` | [`RespQueueFifo.cpp`](../../src/libdramsys/DRAMSys/controller/respqueue/RespQueueFifo.cpp) |
| Debugging | Address suffixes and request/clock logging helpers | [`DebugManager.h`](../../src/libdramsys/DRAMSys/common/DebugManager.h), [`log.h`](../../src/libdramsys/DRAMSys/common/log.h), [`Request.h`](../../src/simulator/simulator/request/Request.h), [`RequestIssuer.cpp`](../../src/simulator/simulator/request/RequestIssuer.cpp) |
| Experiments | New 3D/CRE memory specs, address mappings, controller configs, simulation configs, and traces | [`configs`](../../configs) |

## `Checker3D` and DDR3 Timing

`Checker3D` is based on `CheckerDDR3` but changes several timing constraints:

1. **Read-to-write turnaround.** The constructor computes `tRDWR` with `5 * tCK` instead of `2 * tCK`:

   ```text
   tRDWR = (tRL + tBURST + 5 * tCK) - tWL
   ```

   The source comment cites CX4 `tRTWp = 5` and CX4 specification Figure 43. Because `tRDWR` is reused throughout `insert()`, this delays same-component `RD`/`RDA` to `WR`/`MWR`/`WRA`/`MWRA` transitions. The cross-rank `tRDWR_R` calculation is unchanged.
2. **Payload-length-derived data cycles.** `Checker3D::insert()` computes `data_cycles` from `payload.get_data_length()` and the device width/data rate. Rank-level `RD -> RD` and `RD -> RDA` constraints use `tCCD + data_cycles` instead of `tCCD` alone. Other timings, including `tBURST`, still use the default burst length.
3. **Per-bank RD scheduling and inter-bank bubble.** For an `RD` command, the checker updates `nextCommandByBank[RD]` for every bank in the same rank. The same-bank constraint is `tCCD + data_cycles`; a different bank in the same rank adds `2 * tCK`, giving `tCCD + data_cycles + 2 * tCK`. This models the interleaving data-bus bubble explored in the branch history. The extra per-bank loop is added only for `RD`, not `RDA`.
4. **Auto-precharge release latency.** For `RDA`, `WRA`, and `MWRA`, `data_cycles` is added to the precharge/refresh release terms:
   - `RDA -> ACT` and `RDA -> REFAB`: `(tAL + tRTP) + tRP + data_cycles`.
   - `WRA -> ACT` and `WRA -> REFAB`: `tWRPRE + tRP + data_cycles`.
   - `MWRA -> ACT` and `MWRA -> REFAB`: `tWRPRE + tRP + data_cycles`.
   - `RDA -> SREFEN`: the second argument of `std::max(tRDPDEN, (tAL + tRTP) + tRP + data_cycles)`.
   - `WRA -> SREFEN` and `MWRA -> SREFEN`: the second argument of `std::max(tWRAPDEN, tWRPRE + tRP + data_cycles)`.
5. **Debug output.** The `Checker3D::insert()` debug message appends `AD(payload)` so the transaction address is visible in non-`NDEBUG` builds.

The controller selects `Checker3D` for DDR3 in [`Controller.cpp`](../../src/libdramsys/DRAMSys/controller/Controller.cpp). `CheckerDDR3` remains compiled in `libdramsys`, but its constructor line in the controller is commented out. The latest branch commit restores `CheckerDDR3.cpp` to the master version while keeping `Checker3D` active, so the two checkers are intentionally separate.

### `MemSpecDDR3` payload-length timing

[`MemSpecDDR3.cpp`](../../src/libdramsys/DRAMSys/configuration/memspec/MemSpecDDR3.cpp) computes:

```text
data_cycles = (payload.get_data_length() / (bitWidth / 8 * dataRate)) * tCK
```

It then uses `data_cycles` in:

- `getExecutionTime()` for `RD`, `RDA`, `WR`, `WRA`, `MWR`, and `MWRA`,
- `getIntervalOnDataStrobe()` for read and write CAS commands.

This replaces the fixed `burstDuration` used on master for those calculations. It is important for configurations where a transaction's payload length differs from the default burst length, such as the 256-byte/1-KB experiments added on this branch.

## `AgeGrpFrFcfs` Scheduler

The aging scheduler is implemented as `SchedulerAgeGrpFrFcfs` in [`SchedulerGrpFrFcfs.h`](../../src/libdramsys/DRAMSys/controller/scheduler/SchedulerGrpFrFcfs.h) and [`SchedulerGrpFrFcfs.cpp`](../../src/libdramsys/DRAMSys/controller/scheduler/SchedulerGrpFrFcfs.cpp), with helper types in [`AgePayload.h`](../../src/libdramsys/DRAMSys/controller/scheduler/AgePayload.h).

### Configuration

- `Scheduler` accepts `"AgeGrpFrFcfs"`.
- `MaxAgeWaited` is an `McConfig` field with default `16`.
- The value is stored in the runtime `McConfig` as `maxAgeWaited`.

### Data structures

For each bank, `SchedulerAgeGrpFrFcfs` keeps:

- a read buffer of `AgePayload` entries,
- a write buffer of `AgePayload` entries,
- an `AgeCounter` for each buffer.

`AgeCounter` is a circular counter with period `MaxAgeWaited`. `AgePayload` stores the original payload pointer, the counter year when it was enqueued (`born`), and an `ergent` flag. When a payload is dequeued from a buffer, that buffer's counter advances. A payload becomes urgent when its circular age reaches `MaxAgeWaited`; urgent entries are returned before row-hit candidates.

### Selection behavior and caveats

- The scheduler tracks `lastCommand` and selects the buffer matching that command type.
- In the current implementation, if the selected buffer is empty, `getNextRequest()` returns `nullptr` rather than falling back to the other read/write buffer.
- The age counter advances per dequeue, not per simulation clock cycle.
- `hasFurtherRowHit()` and `hasFurtherRequest()` inspect the buffer corresponding to the supplied command type.
- The constructor reports a warning that this is an experimental row-hit/read-write-queue policy.

These details matter when reproducing branch experiments or comparing `AgeGrpFrFcfs` with `GrpFrFcfs` and `GrpFrFcfsWm`.

## Controller Thread Split

On master, `Controller` registers a single `SC_METHOD(controllerMethod)` sensitive to request, response, controller, and data-response events. WD3 replaces it with four `SC_THREAD`s:

| Thread | Event(s) | Responsibility |
| --- | --- | --- |
| `controllerThread` | `controllerEvent` | Run `controllerMethod()` |
| `dataReqThread` | `beginReqEvent` | Call `manageRequests(SC_ZERO_TIME)` on a full DRAM clock and wake the controller |
| `dataRespThread` | `dataResponseEvent`, `endRespEvent` | Call `manageResponses()` on a full DRAM clock |
| `removeReqThread` | `removeReqEvent` | Call `manageRequests(config.thinkDelayFw)` after a CAS request is removed from the scheduler |

The controller adds a `removeReqEvent` and notifies it immediately after `scheduler->removeRequest(*trans)` for a CAS command. The intent is to decouple request replenishment from the main command-selection loop and to model a shared data path more explicitly.

When debugging timing differences against master, inspect the ordering of `dataReqThread`, `dataRespThread`, and `controllerThread` wakeups at the same simulation timestamp. The branch history contains experiments and reverts around this split and around response timing.

## `RespQueueFifo` Trigger Change

[`RespQueueFifo::getTriggerTime()`](../../src/libdramsys/DRAMSys/controller/respqueue/RespQueueFifo.cpp) returns the front payload's strobe end when it is `>= sc_time_stamp()` instead of strictly greater than the current time. This ensures that a response whose data strobe finishes exactly at the current cycle can trigger `dataResponseEvent` immediately rather than waiting for a later event.

`RespQueueReorder` still uses a strict `>` comparison for its trigger time; keep that difference in mind when comparing FIFO and reorder response timing.

## Debug Logging Additions

The branch adds several lightweight debugging aids:

- `AD(trans)` in [`DebugManager.h`](../../src/libdramsys/DRAMSys/common/DebugManager.h) expands to the transaction address in non-`NDEBUG` builds.
- `LOG` and `LOG_SC` macros in [`log.h`](../../src/libdramsys/DRAMSys/common/log.h) provide function/clock-prefixed console logging when `DEBUG_LOG` is defined.
- `Request` has an `operator<<` in [`Request.h`](../../src/simulator/simulator/request/Request.h).
- `RequestIssuer::sendNextRequest()` calls `LOG_SC(request)`; `DEBUG_LOG` is commented out at the top of the file by default.
- Arbiter and recorder debug messages append `AD(trans)` to make transaction addresses visible.
- `Controller::IdleTimeCollector` logs the idle duration when idle ends.

## Experimental Configurations and Traces

The branch adds a large set of `3d-*` and `CRE_*` configurations under [`configs`](../../configs), including:

- top-level `3d-*.json` simulations,
- `configs/memspec/CRE_*.json` and `configs/addressmapping/cre_*.json` mappings,
- `configs/mcconfig/3d_*.json` controller policies,
- `configs/simconfig/cre_DL2T2.json`,
- generated `.stl` traces and `configs/traces/gen_stl.py`.

These files encode the branch's 3D/CRE experiments (channel/rank/bank/device combinations, burst lengths, interleaving, and row-miss starvation scenarios). Treat them as experiment fixtures rather than as the default DRAMSys configuration set.

## Reviewing or Reverting Branch Changes

To compare the branch with master:

```bash
git diff --stat origin/master...HEAD
git diff origin/master...HEAD -- src/libdramsys/DRAMSys/controller/Controller.cpp
git log --oneline origin/master..HEAD
```

The most important behavioral differences to review before merging are:

1. `Checker3D` selection, the 5-cycle `tRDWR`, payload-derived `data_cycles`, the inter-bank RD bubble, and the auto-precharge release changes,
2. payload-length timing in `MemSpecDDR3`,
3. the four-thread controller event ordering,
4. the `RespQueueFifo` `>=` trigger change,
5. the experimental `AgeGrpFrFcfs` scheduler and its buffer-selection caveat.

## Related Pages

- [Simulation Core](04-simulation-core.md) for the controller and checker integration points.
- [Controller Policies](05-controller-policies.md) for the scheduler and response-queue interfaces.
- [Extending and Troubleshooting](08-extending-and-troubleshooting.md) for testing new timing or scheduler changes.
