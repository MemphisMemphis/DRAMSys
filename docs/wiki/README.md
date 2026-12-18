# DRAMSys Code Wiki

This wiki is a code-oriented guide to the DRAMSys repository (DRAMSys 5.0, branch `WD3`). It explains how the simulator is structured, how a transaction travels through it, where each policy is implemented, and how to extend the code.

## Start Here

| Page | What it covers |
| --- | --- |
| [Architecture](01-architecture.md) | Layered design, object graph, TLM transaction lifecycle, extensions, and timing conventions |
| [Build and Entry Points](02-build-and-entrypoints.md) | CMake targets/options, dependencies, CLI, and library embedding |
| [Configuration](03-configuration.md) | JSON loading, simulation/memory/controller/address-mapping config, and trace setup |
| [Simulation Core](04-simulation-core.md) | `DRAMSys`, arbiters, address decoding, controller threads, bank machines, and DRAM model |
| [Controller Policies](05-controller-policies.md) | Schedulers, buffer counters, command muxes, response queues, refresh, power-down, and timing checkers |
| [Standalone Simulator](06-standalone-simulator.md) | `sc_main`, `Simulator`, initiators, request producers/issuers, trace players, generators, and utilities |
| [Recording and Trace Analyzer](07-recording-and-trace-analyzer.md) | SQLite trace recording, bandwidth/power windows, Trace Analyzer data flow, and Python bridge |
| [Extending and Troubleshooting](08-extending-and-troubleshooting.md) | Checklists for adding standards/policies/config fields and common failure modes |
| [WD3 Branch Notes](09-wd3-branch-notes.md) | Branch-specific changes: `Checker3D`, payload-length timing, aging scheduler, and controller thread split |

## Architecture at a Glance

```mermaid
flowchart LR
    subgraph Frontend["Frontend / Initiators"]
        CLI["Standalone Simulator<br/>StlPlayer, TrafficGenerator, RowHammer"]
        EXT["External TLM-2.0 initiator<br/>or gem5"]
    end

    subgraph Core["libdramsys"]
        ARB["Arbiter<br/>Simple / Fifo / Reorder"]
        DEC["AddressDecoder"]
        CTRL["Controller per channel"]
        SCH["Scheduler + BufferCounter"]
        BM["BankMachine per bank"]
        CHK["Timing Checker"]
        MUX["CmdMux"]
        REF["Refresh Manager"]
        PD["PowerDown Manager"]
        RQ["RespQueue"]
        DRAM["Dram per channel<br/>storage + DRAMPower"]
    end

    subgraph Analysis["Analysis"]
        REC["TlmRecorder / AT Recorders<br/>SQLite .tdb"]
        TA["Trace Analyzer<br/>Qt + Qwt + Python"]
    end

    CLI --> ARB
    EXT --> ARB
    ARB --> DEC
    ARB --> CTRL
    CTRL --> SCH
    CTRL --> BM
    CTRL --> CHK
    CTRL --> MUX
    CTRL --> REF
    CTRL --> PD
    CTRL --> RQ
    CTRL --> DRAM
    CTRL -.-> REC
    DRAM -.-> REC
    REC --> TA
```

The core idea is a cycle-accurate, channel-parallel memory controller attached to a TLM-2.0 non-blocking socket. Requests are decoded into channel/rank/bank/row/column coordinates, buffered and scheduled per bank, constrained by a memory-standard timing checker, serialized onto the command bus by a command mux, and finally applied to the DRAM model. Responses are queued and returned to the initiator in FIFO or reordered form.

## Repository Map

| Path | Responsibility |
| --- | --- |
| [`src/configuration`](../../src/configuration) | JSON-facing configuration structs and recursive sub-config loader |
| [`src/libdramsys`](../../src/libdramsys) | Reusable SystemC/TLM DRAM subsystem library |
| [`src/simulator`](../../src/simulator) | Standalone `DRAMSys` executable and traffic frontends |
| [`src/traceAnalyzer`](../../src/traceAnalyzer) | Qt/Qwt desktop viewer and Python-backed metric tool |
| [`configs`](../../configs) | Example simulation, memory, controller, mapping, and trace files |
| [`cmake`](../../cmake) | Helper modules for coverage and proprietary extensions |
| [`lib/sqlite3`](../../lib/sqlite3) | Bundled SQLite CMake integration |

## Key Runtime Objects

| Object | File | Role |
| --- | --- | --- |
| `DRAMSys` | [`simulation/DRAMSys.h`](../../src/libdramsys/DRAMSys/simulation/DRAMSys.h) | Top-level SystemC module; builds and wires channels |
| `Arbiter` | [`simulation/Arbiter.h`](../../src/libdramsys/DRAMSys/simulation/Arbiter.h) | Multi-initiator to multi-channel routing and buffering |
| `AddressDecoder` | [`simulation/AddressDecoder.h`](../../src/libdramsys/DRAMSys/simulation/AddressDecoder.h) | Bit-granular address mapping with XOR support |
| `Controller` | [`controller/Controller.h`](../../src/libdramsys/DRAMSys/controller/Controller.h) | Per-channel request/command/response pipeline |
| `BankMachine` | [`controller/BankMachine.h`](../../src/libdramsys/DRAMSys/controller/BankMachine.h) | Per-bank open/closed page state machine |
| `SchedulerIF` implementations | [`controller/scheduler`](../../src/libdramsys/DRAMSys/controller/scheduler) | Per-bank request ordering and buffer accounting |
| `CheckerIF` implementations | [`controller/checker`](../../src/libdramsys/DRAMSys/controller/checker) | Memory-standard timing constraints |
| `Dram` | [`simulation/Dram.h`](../../src/libdramsys/DRAMSys/simulation/Dram.h) | Storage model, command sink, and DRAMPower integration |
| `Simulator` | [`simulator/Simulator.h`](../../src/simulator/simulator/Simulator.h) | Standalone frontend that instantiates initiators |
| `TraceDB` | [`traceAnalyzer/data/tracedb.h`](../../src/traceAnalyzer/data/tracedb.h) | SQLite reader used by Trace Analyzer |

## Quick Build and Run

```bash
cmake -S . -B build
cmake --build build
./build/bin/DRAMSys configs/ddr4-example.json
```

The default configuration is `configs/ddr4-example.json`. The Trace Analyzer is optional and is enabled with `-DDRAMSYS_BUILD_TRACE_ANALYZER=ON`. See [Build and Entry Points](02-build-and-entrypoints.md) for dependencies and presets.

## Reading Order for New Contributors

1. Read [Configuration](03-configuration.md) to understand the inputs.
2. Read [Architecture](01-architecture.md) and [Simulation Core](04-simulation-core.md) for the runtime path.
3. Read [Controller Policies](05-controller-policies.md) when changing scheduling, refresh, or timing behavior.
4. Read [Standalone Simulator](06-standalone-simulator.md) when changing traffic generation or trace playback.
5. Read [Recording and Trace Analyzer](07-recording-and-trace-analyzer.md) when changing output or analysis.
6. Read [WD3 Branch Notes](09-wd3-branch-notes.md) before modifying DDR3/3D timing or the aging scheduler.
