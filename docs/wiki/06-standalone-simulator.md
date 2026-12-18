# Standalone Simulator

The standalone `DRAMSys` executable is a thin SystemC frontend around `libdramsys`. It reads a JSON configuration, creates one or more traffic initiators, binds them to the top-level DRAM subsystem, and runs the simulation until every initiator has completed or `SimulationTime` expires.

## Entry Point and Driver

[`src/simulator/main.cpp`](../../src/simulator/main.cpp) defines `sc_main()`:

1. Use `argv[1]` as the configuration path, or `${DRAMSYS_RESOURCE_DIR}/ddr4-example.json` when no argument is given.
2. Parse it with `DRAMSys::Config::from_path()`.
3. Construct `Simulator(std::move(configuration), std::move(baseConfig))`.
4. Run `simulator.run()`.

[`Simulator`](../../src/simulator/simulator/Simulator.cpp) owns:

- the `DRAMSys` instance,
- a shared `MemoryManager` for payload reuse,
- a vector of polymorphic `Initiator` objects,
- callbacks that update the optional progress bar and stop SystemC when all initiators terminate.

The constructor requires a `tracesetup` array. For each entry, `instantiateInitiator()` creates the concrete initiator, adds its `totalRequests()` to the progress total, and binds its socket to `dramSys->tSocket`.

`Simulator::run()` calls `sc_start()` with no duration unless `SimConfig::SimulationTime` is set. If the simulation stops without an explicit `sc_stop()`, it emits a warning and stops SystemC before reporting wall-clock runtime.

## Initiator Abstraction

[`Initiator`](../../src/simulator/simulator/Initiator.h) is a small interface with two operations: `bind()` and `totalRequests()`. Most traffic sources use [`SimpleInitiator<Producer>`](../../src/simulator/simulator/SimpleInitiator.h), which combines:

- a `RequestProducer` that generates `Request` values,
- a `RequestIssuer` that converts each request into a TLM payload and drives the non-blocking protocol.

`Simulator::instantiateInitiator()` selects the producer from the `TraceSetup` variant:

| Trace setup type | Producer / initiator | Notes |
| --- | --- | --- |
| `player` | `StlPlayer` + `SimpleInitiator<StlPlayer>` | `.stl` is absolute time, `.rstl` is relative delay; no pending-request limits are set |
| `generator` | `TrafficGenerator` | Single active state using `RandomProducer` or `SequentialProducer` |
| `statemachine` | `TrafficGenerator` | Multiple active/idle states and probabilistic transitions |
| `rowhammer` | `RowHammer` + `SimpleInitiator<RowHammer>` | One pending read and one pending write allowed |

Trace paths are resolved relative to the directory containing the top-level configuration file, not the current working directory.

## RequestIssuer

[`RequestIssuer`](../../src/simulator/simulator/request/RequestIssuer.cpp) is the bridge from the simple `Request` struct to TLM-2.0. It is an `sc_module` with a `simple_initiator_socket` and an internal `peq_with_cb_and_phase`.

### Sending a request

`sendNextRequest()` runs in an `SC_THREAD` and:

1. Calls the producer's `nextRequest()` callback. `Request::Command::Stop` marks the producer finished.
2. Allocates a payload of the requested length from the shared `MemoryManager` and acquires it.
3. Sets address, data length, streaming width, command, response status, and data bytes.
4. Computes `sendingTime = now + request.delay` and rounds it up to the next DRAM interface clock edge.
5. Calls `nb_transport_fw(BEGIN_REQ)` with the adjusted delay.
6. Increments the pending read or write count and `transactionsSent`.

The optional `maxPendingReadRequests` and `maxPendingWriteRequests` limits are checked before sending another request. If a limit is reached, the issuer postpones the next request until a response completes.

### Receiving responses

On `END_REQ`, the issuer tries to send the next request immediately; if it cannot, it sets `transactionPostponed`. On `BEGIN_RESP`, it:

1. Sends `END_RESP` with a one-interface-clock delay.
2. Releases the payload back to the `MemoryManager`.
3. Calls the `transactionFinished` callback.
4. Decrements the corresponding pending count.
5. Resumes a postponed request if the limits now allow it.

When the producer has returned `Stop` and `transactionsSent == transactionsReceived`, the issuer calls the termination callback. `Simulator` stops SystemC when every initiator has terminated.

## Request Producers

[`RequestProducer`](../../src/simulator/simulator/request/RequestProducer.h) defines `nextRequest()`, `totalRequests()`, and an optional `reset()`. [`Request`](../../src/simulator/simulator/request/Request.h) contains a command (`Read`, `Write`, or `Stop`), address, length, delay, and optional data bytes.

### RandomProducer

[`RandomProducer`](../../src/simulator/simulator/generator/RandomProducer.cpp) samples addresses uniformly from `[minAddress, maxAddress]`, defaulting to `[0, memorySize - dataLength]`, and aligns each address down to `dataAlignment`. It selects read with probability `rwRatio` (clamped to `[0, 1]`) and otherwise write. Each request has length `dataLength` and zero delay.

### SequentialProducer

[`SequentialProducer`](../../src/simulator/simulator/generator/SequentialProducer.cpp) generates:

```text
address = generatedRequests * addressIncrement % (maxAddress - minAddress) + minAddress
```

Defaults are `addressIncrement = dataLength`, `minAddress = 0`, and `maxAddress = memorySize - 1`. Its `reset()` restores `generatedRequests` to zero, which is used when a state-machine generator re-enters a state.

### TrafficGenerator

[`TrafficGenerator`](../../src/simulator/simulator/generator/TrafficGenerator.cpp) wraps one `RequestIssuer` and one or more `RequestProducer` instances. It supports both a single `TrafficGenerator` config and a `TrafficGeneratorStateMachine`.

For a state machine:

- active states are keyed by `id` and hold a `RandomProducer` or `SequentialProducer`,
- idle states map an `id` to `idleClks`,
- transitions are selected with `std::discrete_distribution` over the outgoing probabilities,
- after a state's request count is exhausted, the producer is reset and the next state is chosen; consecutive idle states accumulate their idle clocks into the next request's delay,
- `totalRequests()` walks the transition graph using a copy of the random generator so the progress bar can be sized without changing the simulation sequence.

The generator period is `1 / clkMhz` microseconds. A generated request receives `generatorPeriod * (1 + idleClks)` as its delay.

### StlPlayer

[`StlPlayer`](../../src/simulator/simulator/player/StlPlayer.cpp) reads a text trace in two 10,000-line buffers. A background parser thread fills the next buffer while the simulation consumes the current one. Blank lines and lines beginning with `#` are ignored.

Line format:

```text
<time>: [(length)] <read|write> <hex-address> [hex-data]
```

Examples:

```text
31: read 0x400140
56: write 0x7fff8000 0x123456789abcdef0
81: (128) read 0x400180
```

`length` defaults to the memory specification's `defaultBytesPerBurst`. In `Store` mode, write lines must include a `0x`-prefixed hex payload with exactly two characters per byte. In `.stl` mode, timestamps are absolute player-clock cycles; if the simulation is already past a timestamp, the request delay is clamped to zero. In `.rstl` mode, the parsed timestamp is treated as a relative delay from the current simulation time.

### RowHammer

[`RowHammer`](../../src/simulator/simulator/hammer/RowHammer.cpp) generates reads that alternate between address `0x0` and `rowIncrement`. It uses the default data length and stops after `numRequests`.

## MemoryManager

[`MemoryManager`](../../src/simulator/simulator/MemoryManager.cpp) pools `tlm_generic_payload` objects by data length. When storage is enabled, it also allocates and zero-initializes a data buffer for each new payload. Released payloads are pushed back onto the per-length stack and reused by later requests. The manager is shared by all initiators created by `Simulator`.

## Utility Modules

Two non-blocking utility modules are compiled into the `simulator` library but are not instantiated by `Simulator` by default.

### Cache

[`Cache`](../../src/simulator/simulator/Cache.h) is a non-blocking set-associative cache with:

- configurable size, associativity, line size, MSHR depth, write-buffer depth, and target request-list limit,
- separate hit queue, MSHR queue, and write buffer,
- LRU-style eviction based on the oldest `lastAccessTime`,
- optional data storage and hit/miss counters,
- TLM non-blocking sockets on both initiator and target sides.

It is intended to be inserted manually between an initiator and `DRAMSys::tSocket` when cache behavior is being studied.

### EccModule

[`EccModule`](../../src/simulator/simulator/EccModule.h) is a non-blocking wrapper that can inject an extra read for an uninitialized ECC block before forwarding the original request. The `ECC_ENABLE` compile-time switch controls ECC generation. It tracks per-bank ECC block history and records a latency histogram, printing the average latency at the end of simulation. Like `Cache`, it must be wired manually.

## Related Pages

- [Configuration](03-configuration.md) for the trace-setup JSON schema.
- [Simulation Core](04-simulation-core.md) for the TLM protocol seen by `RequestIssuer`.
- [Recording and Trace Analyzer](07-recording-and-trace-analyzer.md) for the output produced by a standalone run.
