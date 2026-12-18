# Simulation Core

This page follows the runtime path from the top-level [`DRAMSys`](../../src/libdramsys/DRAMSys/simulation/DRAMSys.h) module through arbitration, address decoding, the per-channel controller, bank machines, and the DRAM device model.

## Top-Level Wiring

[`DRAMSys::DRAMSys()`](../../src/libdramsys/DRAMSys/simulation/DRAMSys.cpp) builds the complete subsystem in a fixed order:

1. `createMemSpec()` converts the DRAMUtils memory-spec variant into a DRAMSys `MemSpec` subclass.
2. `McConfig` resolves controller defaults and converts cycle-based delays to `sc_time`.
3. `AddressDecoder` is built from the address-mapping configuration.
4. `createArbiter()` selects `ArbiterSimple`, `ArbiterFifo`, or `ArbiterReorder`.
5. `addressDecoder->plausibilityCheck()` validates geometry and bit coverage; `print()` shows the resulting mapping.
6. One `Controller` and one `Dram` are created per channel.
7. If `DatabaseRecording` is enabled, one `TlmRecorder` is created per channel, together with a `TlmATRecorder` and `DramATRecorder`.

The socket chain is:

```text
initiator
  -> DRAMSys::tSocket
  -> Arbiter::tSocket / Arbiter::iSocket[channel]
  -> [TLM protocol checker] -> [TlmATRecorder] -> Controller::tSocket
  -> Controller::iSocket -> [DramATRecorder] -> Dram::tSocket
```

The protocol checker and recorders are inserted only when their corresponding `SimConfig` flags are enabled. The recorders are transparent TLM pass-through modules; they record phases without changing the transaction path.

`DRAMSys::idle()` is true when every controller has `totalNumberOfPayloads == 0`. `registerIdleCallback()` forwards a callback to all controllers, which invoke it when their payload count returns to zero. `end_of_simulation()` reports DRAMPower results and finalizes every recorder.

## Arbiter

[`Arbiter`](../../src/libdramsys/DRAMSys/simulation/Arbiter.h) is a multi-passthrough target on the initiator side and a multi-passthrough initiator on the channel side. Its common front-end does the following for a `BEGIN_REQ`:

1. Subtracts `SimConfig::AddressOffset` from the transaction address.
2. Decodes the target channel with `AddressDecoder::decodeChannel()` and asserts that the whole request stays in that channel.
3. Attaches `ArbiterExtension` with the initiator thread ID and channel.
4. Acquires the payload and schedules it in the payload event queue.

The arbiter aligns incoming notifications to the DRAM clock and uses queueing to enforce at most one active request/response transaction per channel or thread where required.

### Arbiter variants

| Variant | Request behavior | Response behavior | Best use |
| --- | --- | --- | --- |
| `ArbiterSimple` | One outstanding request per channel. Requests for a busy channel wait in `pendingRequestsOnChannel`; the initiator receives `END_REQ` only after the controller accepts the request. | One response at a time per initiator thread. Responses wait in `pendingResponsesOnThread`. | Lowest buffering and easiest protocol trace |
| `ArbiterFifo` | Accepts up to `MaxActiveTransactions` per initiator. Sends `END_REQ` immediately, arbitrates the request into a per-channel queue, and forwards it to the controller. | Forwards controller responses in FIFO order per initiator, with a one-cycle gap between back-to-back responses. | Multiple outstanding requests with in-order completion |
| `ArbiterReorder` | Same request buffering and immediate `END_REQ` behavior as `ArbiterFifo`. | Stores responses in a set keyed by per-thread payload ID and returns them in original request order. | Multiple outstanding requests when channels complete out of order |

`ArbiterFifo` and `ArbiterReorder` keep `activeTransactionsOnThread` and an `outstandingEndReqOnThread` slot for requests that arrive while the per-initiator active limit is full. The limit applies to the number of active transactions, not directly to bytes.

`b_transport()` and `transport_dbg()` bypass the non-blocking arbitration queues. They subtract the address offset, decode the channel, and forward directly to that channel's controller. Blocking transport therefore does not model the full request/response pipeline; see the warning in [`Dram::b_transport()`](../../src/libdramsys/DRAMSys/simulation/Dram.cpp).

## Address Decoder

[`AddressDecoder`](../../src/libdramsys/DRAMSys/simulation/AddressDecoder.cpp) stores an ordered bit vector for every address component:

- `CHANNEL_BIT`, `RANK_BIT`, `STACK_BIT`, `PSEUDOCHANNEL_BIT`,
- `BANKGROUP_BIT`, `BANK_BIT`, `ROW_BIT`, `COLUMN_BIT`, `BYTE_BIT`.

`PSEUDOCHANNEL_BIT` is appended to the rank bits because HBM pseudo-channels are modeled as ranks internally.

### Decoding

`decodeAddress()` first applies XOR groups. For an XOR group, all listed address bits are XORed together and the result is written into the group's first bit; the other bits remain in the address. The decoder then extracts each field as a compact integer.

Bank-group and bank indices are converted from relative to absolute form:

```text
bankgroup = bankgroup + rank * bankgroupsPerRank
bank      = bank      + bankgroup * banksPerGroup
```

This makes `ControllerExtension` indices usable directly in channel-wide vectors. `decodeChannel()` applies the same XOR step and extracts only the channel field.

`encodeAddress()` is the inverse for non-XOR mappings. XOR encoding is marked `TODO` in the implementation, so callers that need an encoded address should account for that limitation.

### Plausibility checks

`plausibilityCheck()` fails the simulation if:

- any address bit in the mapped range is used zero times or more than once,
- byte bits are not contiguous starting at bit 0,
- the column bits do not contain a contiguous region large enough for `maxBurstLength`,
- the decoded channel/rank/bank-group/bank/row/column dimensions do not match the selected `MemSpec`.

Addresses above `maximumAddress` produce a warning, not a fatal error.

## Controller

[`Controller`](../../src/libdramsys/DRAMSys/controller/Controller.cpp) is the per-channel policy engine. Its constructor instantiates:

- the memory-standard `CheckerIF`,
- the configured `SchedulerIF` and `BufferCounterIF`,
- the configured `CmdMuxIF` and `RespQueueIF`,
- one `BankMachine` per bank,
- one `RefreshManagerIF` and one `PowerDownManagerIF` per rank.

The controller owns a small payload pool (`Controller::MemoryManager`) for child transactions created when a request spans multiple bursts.

### Threads and events (WD3)

The WD3 branch splits the original single `SC_METHOD` into four `SC_THREAD`s:

| Thread | Waits for | Work |
| --- | --- | --- |
| `controllerThread` | `controllerEvent` | Runs `controllerMethod()`, the command scheduling loop |
| `dataReqThread` | `beginReqEvent` | On a full DRAM clock, calls `manageRequests(SC_ZERO_TIME)` and wakes the controller |
| `dataRespThread` | `dataResponseEvent` or `endRespEvent` | On a full DRAM clock, calls `manageResponses()` |
| `removeReqThread` | `removeReqEvent` | Calls `manageRequests(config.thinkDelayFw)` after a CAS request is removed from the scheduler |

`recordBufferDepth()` remains an `SC_METHOD` triggered by the window event when recording and windowing are enabled.

### Request acceptance and splitting

`nb_transport_fw(BEGIN_REQ)` records the payload and arrival time (`now + delay + ThinkDelayFw`) and notifies `beginReqEvent`. `manageRequests()` accepts the payload when its arrival time has been reached and the scheduler reports enough buffer space.

The request buffer requirement is computed from the data length and `maxBytesPerBurst`. A naturally aligned request that fits in one burst becomes one scheduled payload. A larger request is split by `createChildTranses()` into child payloads of `maxBytesPerBurst` (with a smaller first/last child when the original address is not aligned to a burst boundary). Each child receives its own decoded address and `ControllerExtension`; the parent receives a `ParentExtension` that tracks child completion.

After acceptance, the controller sends `END_REQ` back to the arbiter. If the scheduler is full, the payload remains pending and the controller applies backpressure.

### Command scheduling loop

`controllerMethod()` runs in this order:

1. Optionally accumulate buffer-depth samples for the current window.
2. Evaluate every refresh manager and power-down manager.
3. Collect ready commands into `readyCommands`:
   - a power-down command for a rank suppresses refresh and bank commands for that rank,
   - otherwise refresh commands and bank-machine commands are collected.
4. Ask the timing checker for each command's earliest legal issue time.
5. Let the command mux select one command.
6. Apply the selected command to the affected bank machines, refresh manager, power-down manager, and timing checker.
7. For a CAS command, remove the payload from the scheduler, notify `removeReqEvent`, insert it into the response queue with its data-strobe end plus PHY/think delays, and schedule `dataResponseEvent`.
8. Forward the command phase to the `Dram` through `iSocket`.
9. Re-evaluate managers and compute `timeForNextTrigger` for the next `controllerEvent`.

If no command can be issued, the controller still computes the next time at which a bank, refresh manager, or power-down manager may become ready.

### Response handling

`manageResponses()` first releases the previous response after `END_RESP`. It then asks the response queue for the next payload whose data strobe is complete. For a child transaction, `ParentExtension::notifyChildTransCompletion()` aggregates completions; the parent receives `BEGIN_RESP` only after all children finish. For a normal payload, the controller sends `BEGIN_RESP` to the arbiter and waits for the initiator's `END_RESP` before releasing the payload and updating idle state.

## Bank Machines and Page Policies

[`BankMachine`](../../src/libdramsys/DRAMSys/controller/BankMachine.h) holds per-bank state: `Precharged` or `Activated`, `openRow`, the current payload, `keepTrans`, `blocked`, `sleeping`, and a refresh-management counter. `evaluate()` asks the scheduler for the next request and proposes one command; `update()` applies the command that was actually issued.

| Page policy | Row hit behavior | Row miss behavior | Notes |
| --- | --- | --- | --- |
| `Open` | `RD`/`WR` (or masked write) with the row left open | `PREPB`, then activate on a later cycle | Default; maximizes row-buffer reuse |
| `Closed` | `RDA`/`WRA`/`MWRA` auto-precharge after every access | `PREPB` then `ACT` | Keeps banks precharged between requests |
| `OpenAdaptive` | Auto-precharge on a row hit only when another request exists in the bank but no further row hit exists | `PREPB` | Balances row hits against precharge cost |
| `ClosedAdaptive` | Leaves the row open when another row hit exists; otherwise auto-precharges | `PREPB` | Defaults to closed behavior while preserving useful row hits |

`update()` also handles `ACT`, `PREPB`, `PRESB`, `PREAB`, `REFPB`, `REFP2B`, `REFSB`, `REFAB`, refresh-management commands (`RFM*`), power-down entry/exit, and self-refresh entry/exit. Refresh and power-down managers can block a bank so that no new command is proposed while maintenance is in progress.

## DRAM Device Model

[`Dram`](../../src/libdramsys/DRAMSys/simulation/Dram.h) is the terminal TLM target for one channel. It has two storage modes:

- `NoStorage`: commands update timing and optional DRAMPower state, but no data is stored.
- `Store`: allocates `channelSize` bytes using `mmap` (default) or `malloc` when `UseMalloc` is set. Reads and writes copy data between the payload and this backing store, honoring byte enables when present.

`nb_transport_fw()` asserts that the phase is a DRAM command phase, optionally feeds the command and target coordinates to DRAMPower, and performs the data movement for read/write phases when storage is enabled. `transport_dbg()` performs an immediate read or write but requires `StoreMode = Store`. `b_transport()` also requires storage for data movement and prints a one-time warning that blocking-mode timings are not representative.

When power analysis is enabled, `Dram` creates a DRAMPower object from the memory specification. In `NoStorage` mode, `SimConfig::TogglingRate` is required. `powerWindow()` periodically records average power into the trace database when windowing is enabled. `reportPower()` prints total energy and average power at the end of simulation.

`serialize()` and `deserialize()` write and read the raw channel memory image, which is useful for checkpointing or coupling experiments.

## Related Pages

- [Controller Policies](05-controller-policies.md) for scheduler, refresh, power-down, command-mux, and timing-checker details.
- [Configuration](03-configuration.md) for the JSON fields that select these implementations.
- [Recording and Trace Analyzer](07-recording-and-trace-analyzer.md) for the recorder modules inserted around the controller and DRAM.
