# Architecture

DRAMSys is organized as a reusable TLM-2.0 library (`libdramsys`) with optional frontends and analysis tools built around it. The library is independent of the standalone simulator: external SystemC models can bind directly to `DRAMSys::tSocket`.

## Layered View

```mermaid
flowchart TB
    A["Configuration layer<br/>Config::Configuration, from_path()"]
    B["Top-level composition<br/>DRAMSys"]
    C["Fabric<br/>Arbiter + AddressDecoder"]
    D["Channel controller<br/>Controller"]
    E["Policy layer<br/>Scheduler, BankMachine, Checker, CmdMux,<br/>Refresh, PowerDown, RespQueue"]
    F["Device model<br/>Dram + DRAMPower + optional storage"]
    G["Observability<br/>TlmRecorder, TlmATRecorder, DramATRecorder"]
    H["Frontends<br/>Standalone Simulator, gem5, custom TLM initiator"]

    H --> B
    A --> B
    B --> C
    C --> D
    D --> E
    D --> F
    D -.-> G
    F -.-> G
```

### Configuration layer

[`src/configuration`](../../src/configuration) contains JSON-facing structs in namespace `DRAMSys::Config`. [`DRAMSysConfiguration.cpp`](../../src/configuration/DRAMSys/config/DRAMSysConfiguration.cpp) parses the top-level file and recursively replaces sub-configuration filenames with their JSON objects. The library then converts these structs into runtime objects such as `SimConfig`, `McConfig`, `MemSpec`, and `AddressDecoder`.

### Top-level composition

[`DRAMSys`](../../src/libdramsys/DRAMSys/simulation/DRAMSys.h) is a SystemC module that owns:

- one `MemSpec` implementation selected from the memory type,
- one `AddressDecoder`,
- one `Arbiter`,
- one `Controller` and one `Dram` per channel,
- optional TLM protocol checkers and recorders.

Its public `tSocket` is a `tlm_utils::multi_passthrough_target_socket`, so multiple initiators can bind to one DRAMSys instance.

### Fabric and channel controllers

The arbiter receives requests from all initiators, subtracts `AddressOffset`, decodes the target channel, and forwards the transaction to the corresponding controller. Each controller has its own scheduler, bank machines, timing checker, refresh/power-down managers, command mux, and response queue. Channels therefore execute independently after arbitration.

### Device model

Each [`Dram`](../../src/libdramsys/DRAMSys/simulation/Dram.h) receives DRAM commands from its controller. It can:

- ignore data (`StoreMode = NoStorage`),
- maintain a byte-addressable backing store (`StoreMode = Store`) using `mmap` or `malloc`,
- feed commands to DRAMPower for live energy/power estimation.

## Object Graph

```mermaid
classDiagram
    class DRAMSys {
      +tSocket
      +idle()
      +registerIdleCallback()
    }
    class Arbiter {
      +tSocket
      +iSocket
    }
    class AddressDecoder {
      +decodeAddress()
      +decodeChannel()
      +encodeAddress()
    }
    class Controller {
      +tSocket
      +iSocket
      +idle()
    }
    class SchedulerIF
    class BankMachine
    class CheckerIF
    class CmdMuxIF
    class RefreshManagerIF
    class PowerDownManagerIF
    class RespQueueIF
    class Dram {
      +tSocket
      +reportPower()
    }
    class TlmRecorder

    DRAMSys --> Arbiter
    DRAMSys --> AddressDecoder
    DRAMSys --> "1..*" Controller
    DRAMSys --> "1..*" Dram
    DRAMSys --> "0..*" TlmRecorder
    Arbiter --> AddressDecoder
    Arbiter --> "1..*" Controller
    Controller --> SchedulerIF
    Controller --> "1..*" BankMachine
    Controller --> CheckerIF
    Controller --> CmdMuxIF
    Controller --> "1..*" RefreshManagerIF
    Controller --> "1..*" PowerDownManagerIF
    Controller --> RespQueueIF
    Controller --> Dram
    Controller --> TlmRecorder
    Dram --> TlmRecorder
```

## TLM Transaction Lifecycle

DRAMSys uses the TLM-2.0 non-blocking transport protocol with extended phases for DRAM commands.

```mermaid
sequenceDiagram
    participant I as Initiator
    participant A as Arbiter
    participant C as Controller
    participant S as Scheduler/BankMachine
    participant D as Dram

    I->>A: nb_transport_fw(BEGIN_REQ)
    A->>A: decode channel, attach ArbiterExtension
    A->>C: nb_transport_fw(BEGIN_REQ)
    C->>C: decode address, split if needed, buffer request
    C-->>A: nb_transport_bw(END_REQ)
    A-->>I: nb_transport_bw(END_REQ)
    loop command scheduling
        C->>C: evaluate managers, check timing, select command
        C->>D: nb_transport_fw(BEGIN_ACT/RD/WR/PRE/REF...)
    end
    C-->>A: nb_transport_bw(BEGIN_RESP)
    A-->>I: nb_transport_bw(BEGIN_RESP)
    I->>A: nb_transport_fw(END_RESP)
    A->>C: nb_transport_fw(END_RESP)
    C->>C: release payload, update idle state
```

The extended phases are declared in [`Command.h`](../../src/libdramsys/DRAMSys/controller/Command.h). They cover NOP, read/write/masked-write with or without auto-precharge, activate, per-bank/per-2-bank/same-bank/all-bank precharge and refresh, refresh-management commands, and power-down/self-refresh entry and exit. `Command` provides helpers such as `isCasCommand()`, `isRasCommand()`, `isBankCommand()`, `isRankCommand()`, and conversion to/from `tlm_phase`.

## Transaction Extensions

DRAMSys attaches metadata to `tlm_generic_payload` objects through TLM extensions in [`dramExtensions.h`](../../src/libdramsys/DRAMSys/common/dramExtensions.h):

| Extension | Attached by | Contains |
| --- | --- | --- |
| `ArbiterExtension` | Arbiter | Initiator thread ID, channel, per-thread payload ID, generation time |
| `ControllerExtension` | Controller | Channel payload ID, rank, stack, bank group, bank, row, column, burst length |
| `ChildExtension` | Controller | Parent transaction for a split multi-burst transaction |
| `ParentExtension` | Controller | Child list and completion counter for the parent transaction |
| `EccExtension` | Optional ECC module | Marks an internal ECC transaction so it is excluded from normal response accounting |

The extensions are auto-allocated and reused by the payload memory managers, which keeps the hot path allocation-light.

## Timing Conventions

- `MemSpec::tCK` is the DRAM clock period; all controller timing is expressed in `sc_core::sc_time`.
- `McConfig` converts cycle-count fields (`ArbitrationDelayFw`, `ThinkDelayFw`, `PhyDelayFw`, etc.) into `sc_time` by multiplying by `tCK` in [`McConfig.cpp`](../../src/libdramsys/DRAMSys/controller/McConfig.cpp).
- `Controller` only performs request/response management on full DRAM clock edges using `isFullCycle()` from [`utils.cpp`](../../src/libdramsys/DRAMSys/common/utils.cpp).
- `Arbiter` aligns incoming request delays to the DRAM clock and inserts a one-cycle gap between back-to-back requests or responses on the same channel/thread.
- `PhyDelayFw`/`PhyDelayBw` model the delay between command issuance and bus occupation, and between read data on the bus and its arrival at the controller.

## End-of-Simulation Behavior

`DRAMSys::end_of_simulation()` performs two finalization tasks:

1. If `PowerAnalysis` is enabled, each `Dram` reports total energy and average power.
2. If `DatabaseRecording` is enabled, each `TlmRecorder` flushes buffered transactions and closes its SQLite database.

`Controller::end_of_simulation()` reports per-channel bandwidth, bandwidth excluding idle time, and peak theoretical bandwidth.
