# Controller Policies

The controller is assembled from independent policy interfaces. This page maps each configuration choice to its implementation and describes the behavior that matters when interpreting simulation results.

## Schedulers

All schedulers implement [`SchedulerIF`](../../src/libdramsys/DRAMSys/controller/scheduler/SchedulerIF.h) and maintain per-bank request storage. The interface answers four questions:

- `hasBufferSpace(entries)`: can a request with this many burst entries be admitted?
- `storeRequest()` / `removeRequest()`: insert or retire a payload.
- `getNextRequest(bankMachine)`: which payload should the bank machine consider next?
- `hasFurtherRowHit()` / `hasFurtherRequest()`: does the bank have another row hit or another request of the same command type?

The buffer accounting policy is separate from the scheduling policy, so any scheduler can be combined with `Bankwise`, `ReadWrite`, or `Shared` accounting.

| Scheduler | Selection policy | Implementation notes |
| --- | --- | --- |
| `Fifo` | Returns the front request of the bank's deque | Strict per-bank FIFO; row hits do not jump ahead |
| `FrFcfs` | If the bank is active, scans for a request to the open row; otherwise returns the oldest request | First-ready, first-come-first-served; row hits are preferred |
| `FrFcfsGrp` | Prefers row hits, then prefers row hits of the same read/write type as `lastCommand`, with a simple same-address hazard check | The oldest row hit is used if no same-type candidate is found |
| `GrpFrFcfs` | Separates read and write buffers per bank. Prefers the command type of `lastCommand`, then a row hit in that buffer | Experimental; constructor reports that hazard detection is not implemented |
| `AgeGrpFrFcfs` | WD3 aging variant of `GrpFrFcfs`. Tracks per-bank read/write age counters and prioritizes aged entries | See the aging details below; experimental |
| `GrpFrFcfsWm` | Uses read/write buffers and switches read/write mode using `LowWatermark` and `HighWatermark` | Experimental; hazard detection is not implemented |

### Aging scheduler (`AgeGrpFrFcfs`)

`SchedulerAgeGrpFrFcfs` is declared alongside `SchedulerGrpFrFcfs` in [`SchedulerGrpFrFcfs.h`](../../src/libdramsys/DRAMSys/controller/scheduler/SchedulerGrpFrFcfs.h) and uses [`AgePayload.h`](../../src/libdramsys/DRAMSys/controller/scheduler/AgePayload.h).

Each bank has separate read and write lists of `AgePayload` objects and an `AgeCounter`. When a payload is enqueued, its `born` value is set to the current counter year. When a payload is removed from that buffer, the counter increments and wraps at `MaxAgeWaited`. `is_aged()` reports true when the circular distance equals `MaxAgeWaited`; such a payload is marked `ergent` and returned before a normal row hit.

Important details of the current implementation:

- `MaxAgeWaited` defaults to `16` in [`McConfig`](../../src/libdramsys/DRAMSys/controller/McConfig.h).
- The scheduler chooses the buffer corresponding to `lastCommand`; it does not fall back to the other read/write buffer when that buffer is empty.
- The age counter advances per dequeue from the selected command buffer, not per simulation cycle.
- The constructor emits a warning that this is an experimental row-hit/read-write-queue policy.

## Buffer Counters

[`BufferCounterIF`](../../src/libdramsys/DRAMSys/controller/scheduler/BufferCounterIF.h) implementations decide admission and expose the buffer-depth vector used by windowed recording.

| Policy | Capacity model | `getBufferDepth()` shape |
| --- | --- | --- |
| `Bankwise` | `RequestBufferSize` entries per bank | One entry per bank |
| `ReadWrite` | `RequestBufferSizeRead` read entries and `RequestBufferSizeWrite` write entries globally | Two entries: read, write |
| `Shared` | One `RequestBufferSize` pool shared by all requests | One entry |

`BufferCounterBankwise::hasBufferSpace()` uses the bank of the most recently stored request (`lastBankID`) to decide whether the next request fits. This is an implementation detail worth remembering when debugging admission behavior.

## Command Muxes

[`CmdMuxIF`](../../src/libdramsys/DRAMSys/controller/cmdmux/CmdMuxIF.h) chooses one command from the ready set after timing checks have computed each command's earliest legal timestamp.

### `Oldest`

`CmdMuxOldest` compares `timestamp + commandLength` and chooses the earliest; ties are broken by the lowest channel payload ID. It returns `std::nullopt` if the selected command's timestamp is not the current simulation time.

`CmdMuxOldestRasCas` is selected automatically when `MemSpec::hasRasAndCasBus()` is true. It chooses the best RAS command and the best CAS command separately, then compares those two candidates.

### `Strict`

`CmdMuxStrict` uses the same oldest-first ordering but only allows a CAS command whose channel payload ID equals `nextPayloadID`; RAS commands remain eligible. After issuing a CAS command, `nextPayloadID` increments. This enforces request order for read/write commands and is intended for use with the `Fifo` scheduler.

`CmdMuxStrictRasCas` applies the same strict CAS rule while keeping RAS and CAS candidate selection separate.

## Response Queues

[`RespQueueIF`](../../src/libdramsys/DRAMSys/controller/respqueue/RespQueueIF.h) holds completed CAS payloads until their data strobe has finished.

| Queue | Ordering | Trigger behavior |
| --- | --- | --- |
| `Fifo` | Insertion order | Returns the front payload when `strobeEnd <= now`; `getTriggerTime()` returns the front time when `>= now` (WD3) |
| `Reorder` | Channel payload ID order | Returns only `nextPayloadID` when its strobe has completed; later payloads wait behind it |

The response queue is what makes `RespQueue = Reorder` useful with a scheduler that can complete younger requests first. The arbiter's `Reorder` mode provides a second, per-initiator ordering layer.

## Refresh Managers

Refresh managers implement [`RefreshManagerIF`](../../src/libdramsys/DRAMSys/controller/refresh/RefreshManagerIF.h) and run per rank. They decide when to issue precharge/refresh commands, coordinate with power-down, and track postponement/pull-in flexibility.

| Policy | Granularity | Commands | Notes |
| --- | --- | --- | --- |
| `NoRefresh` | None | none | `RefreshManagerDummy` |
| `AllBank` | Rank | `PREAB`, `REFAB`, optional `RFMAB` | Rank-level refresh; uses rank staggering based on the first-trigger calculation |
| `PerBank` | Bank | `PREPB`, `REFPB` | Rotates through banks and refreshes an idle bank or precharges an active one |
| `Per2Bank` | Bank pair | `PREPB`, `REFP2B` | Pairs banks using `MemSpec::getPer2BankOffset()` |
| `SameBank` | Same bank across bank groups | `PRESB`, `REFSB`, optional `RFMSB` | Groups banks by bank-group position |

`RefreshMaxPostponed` and `RefreshMaxPulledin` control how far a refresh may be postponed or pulled in. When the postponement limit is reached, the manager blocks the affected banks so that a refresh cannot be starved. `RefreshManagement` enables refresh-management (`RFM*`) commands for standards that support them; the manager checks the per-bank refresh-management counter against the memory specification's IMT/MMT thresholds.

Refresh managers serialize and deserialize `timeForNextTrigger`, allowing controller state to be checkpointed together with DRAM contents.

## Power-Down Managers

[`PowerDownManagerIF`](../../src/libdramsys/DRAMSys/controller/powerdown/PowerDownManagerIF.h) receives idle/active notifications from the controller and refresh interruption signals from refresh managers.

| Policy | Behavior |
| --- | --- |
| `NoPowerDown` | `PowerDownManagerDummy`; always returns `NOP` |
| `Staggered` | Tracks `Idle`, `ActivePdn`, `PrechargePdn`, `SelfRefresh`, and `ExtraRefresh` states; issues `PDEA`/`PDEP`, `SREFEN`, and exits with `PDXA`/`PDXP`/`SREFEX` followed by `REFAB` where required |

`PowerDownManagerStaggered` enters active or precharge power-down depending on whether any bank in the rank is activated. If the controller remains idle after precharge power-down, it can enter self-refresh. A refresh interruption forces exit before the refresh command is issued.

## Timing Checkers

Each memory standard has a checker implementing [`CheckerIF`](../../src/libdramsys/DRAMSys/controller/checker/CheckerIF.h):

`Checker3D`, `CheckerDDR3`, `CheckerDDR4`, `CheckerLPDDR4`, `CheckerWideIO`, `CheckerWideIO2`, `CheckerHBM2`, `CheckerGDDR5`, `CheckerGDDR5X`, `CheckerGDDR6`, and `CheckerSTTMRAM`. Optional guards add DDR5, LPDDR5, and HBM3 checkers in extended builds.

The common pattern is:

- `nextCommandByBank[command][bank]` and `nextCommandByRank[command][rank]` store the earliest time at which each command is legal,
- `nextCommandOnBus` enforces command-bus occupancy,
- `last4ActivatesOnRank` tracks the four-activate window for `tFAW`,
- `timeToSatisfyConstraints()` returns the maximum of the current time and the relevant stored constraints,
- `insert()` updates the constraints after a command is issued using the memory specification's timing parameters.

The checker is also where data-strobe timing is derived through `MemSpec::getIntervalOnDataStrobe()`. In the WD3 branch, DDR3 uses `Checker3D` instead of `CheckerDDR3`; see [WD3 Branch Notes](09-wd3-branch-notes.md) for the branch-specific timing changes.

## Policy Interaction Checklist

When changing a policy, check all of these interactions:

1. `Controller` constructs the implementation and passes the resolved `McConfig` and `MemSpec`.
2. The implementation satisfies the full interface, including `getBufferDepth()` for recording.
3. `BankMachine` page policies receive accurate `hasFurtherRowHit()` and `hasFurtherRequest()` answers.
4. Refresh and power-down managers can block banks and receive `update()` for every issued command.
5. The timing checker receives every command and updates constraints consistently.
6. `TlmRecorder` can still record the resulting phases and buffer-depth shape.

## Related Pages

- [Simulation Core](04-simulation-core.md) for how the controller calls these policies.
- [Configuration](03-configuration.md) for the JSON names and defaults.
- [Extending and Troubleshooting](08-extending-and-troubleshooting.md) for adding a new policy implementation.
