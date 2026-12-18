# Extending and Troubleshooting

This page is a practical checklist for extending DRAMSys and diagnosing common configuration or simulation failures.

## Adding a Memory Standard

A new memory standard touches both the DRAMUtils specification layer and the DRAMSys runtime layer.

1. **Add or select the DRAMUtils memory-spec type.** The JSON memory specification is parsed into a `DRAMUtils::MemSpec::MemSpecVariant` member. Add the corresponding type upstream in DRAMUtils if it does not already exist.
2. **Implement a DRAMSys `MemSpec` subclass.** Follow an existing class such as [`MemSpecDDR4`](../../src/libdramsys/DRAMSys/configuration/memspec/MemSpecDDR4.h). The subclass must provide geometry and timing through the base constructor and implement:
   - `getExecutionTime(command, payload)`,
   - `getIntervalOnDataStrobe(command, payload)`,
   - refresh intervals and per-2-bank offset if applicable,
   - `requiresMaskedWrite()` if the standard has masked writes,
   - `toDramPowerObject()` if DRAMPower supports the standard.
3. **Register the class in CMake.** Add the new `.cpp` file to `add_library(libdramsys ...)` in [`src/libdramsys/CMakeLists.txt`](../../src/libdramsys/CMakeLists.txt).
4. **Dispatch in `DRAMSys::createMemSpec()`.** Add the `std::is_same_v` branch in [`DRAMSys.cpp`](../../src/libdramsys/DRAMSys/simulation/DRAMSys.cpp). Guard optional standards with the existing `DDR5_SIM`, `LPDDR5_SIM`, or `HBM3_SIM` pattern if needed.
5. **Implement a timing checker.** Derive from [`CheckerIF`](../../src/libdramsys/DRAMSys/controller/checker/CheckerIF.h), add it to CMake, and select it in the `Controller` constructor's `memoryType` dispatch.
6. **Add command support if required.** If the standard introduces new commands, update [`Command.h`](../../src/libdramsys/DRAMSys/controller/Command.h), `Command.cpp`, `BankMachine::update()`, the relevant refresh/power-down managers, the timing checker, and `TlmRecorder` phase handling. Keep the command enum order stable because phase values are compared numerically in several places.
7. **Create configuration files.** Add a `configs/memspec/*.json`, a matching address mapping, and a top-level simulation configuration. Verify the mapping with `AddressDecoder::plausibilityCheck()`.
8. **Verify timing and power.** Run a small read/write trace, inspect the recorded phases, and compare command timing against the datasheet. Check `StoreMode = Store` for data integrity and `PowerAnalysis = true` for DRAMPower support.

## Adding a Scheduler

1. Add the enum value and JSON string in [`Config/McConfig.h`](../../src/configuration/DRAMSys/config/McConfig.h). Add a matching `NLOHMANN_JSON_SERIALIZE_ENUM` entry.
2. Add any new configuration fields as `std::optional` fields in the config struct and include them in `NLOHMANN_JSONIFY_ALL_THINGS`.
3. Resolve defaults and validate the fields in [`McConfig.cpp`](../../src/libdramsys/DRAMSys/controller/McConfig.cpp) and the runtime [`McConfig`](../../src/libdramsys/DRAMSys/controller/McConfig.h).
4. Implement [`SchedulerIF`](../../src/libdramsys/DRAMSys/controller/scheduler/SchedulerIF.h). Reuse a `BufferCounterIF` for admission and `getBufferDepth()`.
5. Add the `.cpp` to `libdramsys` in CMake and select it in the `Controller` constructor.
6. Check interactions with all four page policies. In particular, implement `hasFurtherRowHit()` and `hasFurtherRequest()` consistently with the scheduler's ordering rules, because `OpenAdaptive` and `ClosedAdaptive` use them to decide whether to auto-precharge.
7. Check `CmdMuxStrict` compatibility. Strict mode expects CAS requests to be issued in channel payload ID order; a scheduler that reorders CAS requests can deadlock or stall if combined with it.
8. Check `TlmRecorder` buffer-depth recording. The returned vector length determines `BufferDepth` rows and must stay stable after construction.

## Adding a Refresh Policy

1. Add the enum value and JSON string in `Config/McConfig.h`; add any parameters to both config and runtime `McConfig`.
2. Implement [`RefreshManagerIF`](../../src/libdramsys/DRAMSys/controller/refresh/RefreshManagerIF.h), including `evaluate()`, `getNextCommand()`, `update()`, `getTimeForNextTrigger()`, and serialization of refresh state.
3. Add the source file to CMake and instantiate one manager per rank in `Controller`.
4. Add the refresh interval and command support to the relevant `MemSpec` subclass and timing checker. Refresh commands must be recognized by `Command::isRankCommand()`, `isBankCommand()`, `isGroupCommand()`, or `is2BankCommand()` as appropriate so `Controller` updates the right bank machines.
5. Coordinate with `PowerDownManagerIF` through `triggerInterruption()`, `triggerEntry()`, and `triggerExit()`.
6. Verify that `RefreshMaxPostponed`, `RefreshMaxPulledin`, and `RefreshManagement` behave sensibly for the new policy. A refresh manager that never blocks banks can starve refresh under heavy traffic.

## Adding a Configuration Field

The configuration path has two layers: JSON-facing structs in [`src/configuration`](../../src/configuration) and resolved runtime structs in [`src/libdramsys`](../../src/libdramsys).

For a field in `McConfig`:

1. Add `std::optional<T>` to `DRAMSys::Config::McConfig` and to `NLOHMANN_JSONIFY_ALL_THINGS`.
2. Add the resolved field to runtime `DRAMSys::McConfig`.
3. Resolve it with `.value_or(DEFAULT_...)` in `McConfig.cpp` and add a default constant.
4. Validate invalid values with `SC_REPORT_FATAL` or a warning.
5. Pass it through any policy constructors that need it.
6. If the field affects trace interpretation, add it to `TlmRecorder::GeneralInfo` and `TraceDB::getGeneralInfoFromDB()`.

For a `SimConfig` field, follow the same pattern in [`Config/SimConfig.h`](../../src/configuration/DRAMSys/config/SimConfig.h) and [`SimConfig.cpp`](../../src/libdramsys/DRAMSys/simulation/SimConfig.cpp). For a trace-setup field, add it to the appropriate struct in [`TraceSetup.h`](../../src/configuration/DRAMSys/config/TraceSetup.h), include it in `NLOHMANN_JSONIFY_ALL_THINGS`, and consume it in [`Simulator.cpp`](../../src/simulator/simulator/Simulator.cpp).

Note that some schema fields are parsed but not consumed by the public core in this branch, including `SimConfig::ThermalSimulation` and `TrafficGenerator::maxTransactions`. Do not assume that adding a JSON field is enough; verify that a runtime object reads it.

## Adding an Initiator or Traffic Producer

### Producer inside the standalone simulator

1. Implement [`RequestProducer`](../../src/simulator/simulator/request/RequestProducer.h): `nextRequest()`, `totalRequests()`, and `reset()` if the producer participates in state-machine transitions.
2. Wrap it with `SimpleInitiator<YourProducer>` or construct a `RequestIssuer` directly.
3. Add the source file to `add_library(simulator ...)` in [`src/simulator/CMakeLists.txt`](../../src/simulator/CMakeLists.txt).
4. Add a configuration struct to `TraceSetup.h` with a unique `id`, include it in `InitiatorTypes`, and add a branch to `Simulator::instantiateInitiator()`.
5. Make sure `totalRequests()` is accurate before simulation starts; `Simulator` calls it while constructing the progress bar.

### External TLM initiator

An external initiator only needs to bind to `DRAMSys::tSocket` and follow the TLM-2.0 non-blocking protocol:

- send `BEGIN_REQ`,
- accept `END_REQ` or backpressure,
- accept `BEGIN_RESP` and return `END_RESP`.

The initiator must keep payloads alive until `END_RESP` and must use naturally aligned power-of-two data lengths if it relies on the controller's burst-splitting assumptions. `SimConfig::AddressOffset` can be used when the external address space has a nonzero base.

## Common Fatal Checks and Pitfalls

| Symptom / report | Likely cause | Fix |
| --- | --- | --- |
| `AddressDecoder: Not all address bits occur exactly once` | A mapping bit is missing, duplicated, or overlaps another field | Make the union of all mapping bit vectors cover every bit in the mapped address range exactly once |
| `AddressDecoder: Byte bits are not continuous starting from 0` | `BYTE_BIT` does not start at bit 0 or has a gap | Map byte bits contiguously from bit 0 |
| `AddressDecoder: No continuous column bits for maximum burst length` | The column field is too small or interleaved with another field | Provide enough contiguous column bits immediately above the byte bits |
| `AddressDecoder: Memspec and address mapping do not match` | Channel/rank/bank/row/column dimensions disagree with the memory specification | Regenerate or correct the address mapping |
| `McConfig: Invalid ...` | An enum string is misspelled or unsupported | Use the exact names listed in [Configuration](03-configuration.md) |
| `Configuration: Minimum request buffer size is 1!` | A buffer size is zero | Set `RequestBufferSize`, `RequestBufferSizeRead`, and `RequestBufferSizeWrite` to at least 1 |
| `SchedulerGrpFrFcfsWm: Invalid watermark configuration` | `LowWatermark == 0` or `LowWatermark >= HighWatermark` | Choose `0 < LowWatermark < HighWatermark` |
| `Simulator: No traffic initiators specified` | `tracesetup` is missing or empty | Add at least one initiator to the top-level config |
| `Simulator: ... is not a valid trace format` | Trace file extension is neither `.stl` nor `.rstl` | Rename the file or use a supported extension |
| `StlPlayer: Could not open trace` | Trace path is wrong or resolved relative to the wrong directory | Remember trace paths are relative to the top-level config file's directory |
| `StlPlayer: Malformed trace file line` | Missing timestamp/command/address, invalid command, or wrong write-data length | Check the line syntax and, in `Store` mode, provide `0x` plus two hex characters per byte |
| `DRAM: Toggling rates ... must be provided for storeMode NoStorage` | `PowerAnalysis = true` with `NoStorage` and no `TogglingRate` | Provide `TogglingRate` or use `Store` mode |
| `DRAM: Debug Transport is used in combination with NoStorage` | `transport_dbg()` called while storage is disabled | Enable `StoreMode = Store` for debug transport |
| `MemSpec: All-bank refresh not supported` (or per-bank/per-2-bank/same-bank) | Selected refresh policy is not implemented by the memory standard | Choose a supported refresh policy or implement the missing `MemSpec` methods |
| `MemSpec: Standard does not support masked writes!` | A partial write reached a standard without masked-write support | Avoid partial writes or use a supported memory standard |
| `Controller: Selected refresh mode not supported` | Refresh enum reached the controller without a matching branch | Add the controller dispatch branch and implementation |
| `Wrong MemSpec chosen` | `MemSpec` variant and checker `dynamic_cast` disagree | Check `createMemSpec()` and `Controller`'s checker dispatch |
| `SchedulerGrpFrFcfs: Hazard detection not yet implemented!` | Expected warning for the experimental grouped scheduler | Do not use it when same-address read/write hazards must be modeled precisely |
| `Arbiter: Payload event queue ... unknown phase` | An initiator sent a phase the arbiter does not handle | Check the external initiator's TLM phase sequence |
| `tlm2_protocol_checker` fatal | The transaction sequence violates TLM-2.0 rules | Enable `CheckTLM2Protocol` during debugging and inspect the reported phase/transaction |

## Build and Runtime Troubleshooting

### The CLI cannot find a trace or nested config

Relative sub-configuration paths and trace paths are resolved against the directory of the top-level configuration file. Run the executable from any directory, but pass the correct top-level path and keep nested paths relative to that file.

### Debug messages are missing

`PRINTDEBUGMESSAGE` is compiled out under `NDEBUG`. Build a debug configuration and set `SimConfig::Debug = true`:

```bash
cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug
./build-debug/bin/DRAMSys configs/ddr4-example.json
```

The WD3 branch also adds `AD(trans)` address suffixes to many debug messages and a `LOG`/`LOG_SC` helper in [`log.h`](../../src/libdramsys/DRAMSys/common/log.h). `RequestIssuer.cpp` has `DEBUG_LOG` commented out by default; enable it locally if you need request-level logs.

### The simulation hangs or never becomes idle

Check these first:

- an initiator has a pending-request limit of zero or never receives `BEGIN_RESP`,
- `CmdMuxStrict` is combined with a scheduler that reorders CAS requests,
- a custom scheduler returns a payload that the bank machine cannot advance,
- a custom refresh/power-down manager never clears `blocked` or `sleeping`,
- `SimulationTime` is unset and an initiator's `totalRequests()` never reaches `Stop`.

`DRAMSys::idle()` and `registerIdleCallback()` are useful for diagnosing whether the controller or the initiator is stuck. The progress bar also reveals whether requests are sent but responses are not completing.

### Trace Analyzer features are disabled

The public build shows disclaimers for metrics, VCD export, and dependency analysis unless `EXTENSION_ENABLED` is defined by the proprietary extension build. The Python bridge also requires the extension scripts directory to contain `metrics.py`, `plots.py`, and `vcdExport.py`. Check the CMake configuration and `DRAMSYS_TRACE_ANALYZER_EXTENSION_DIR` when those actions do nothing.

### Recorded bandwidth or buffer depth is empty

- `DatabaseRecording` must be true to create `.tdb` files.
- `EnableWindowing` must be true for `Bandwidth` and `BufferDepth` samples.
- `WindowSize` must be at least 1 and is measured in DRAM clock cycles.
- `TlmRecorder` writes windowed data only when the simulation reaches the window boundary; very short runs may produce few or no samples.

## Related Pages

- [Architecture](01-architecture.md) for the module boundaries an extension should preserve.
- [Controller Policies](05-controller-policies.md) for policy interfaces and behavior.
- [Configuration](03-configuration.md) for field names and defaults.
- [WD3 Branch Notes](09-wd3-branch-notes.md) for branch-specific behavior to preserve or revisit.
