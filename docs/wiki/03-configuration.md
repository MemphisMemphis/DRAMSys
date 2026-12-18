# Configuration

## Loading Pipeline

Configuration enters through [`DRAMSys::Config::from_path()`](../../src/configuration/DRAMSys/config/DRAMSysConfiguration.cpp). The loader:

1. Opens the top-level JSON file and records its parent directory as the base for relative paths.
2. Walks the JSON with nlohmann_json's parser callback.
3. At depth 2, recognizes the keys `memspec`, `addressmapping`, `mcconfig`, `simconfig`, and `tracesetup`.
4. If a recognized value is a string filename, loads that file relative to the base directory and replaces the string with the nested JSON object under the expected key.
5. Deserializes the resulting object into `DRAMSys::Config::Configuration`.

This means a configuration can either reference sub-files or inline the sub-objects directly.

Top-level shape:

```json
{
  "simulation": {
    "simulationid": "ddr4-example",
    "simconfig": "simconfig/example.json",
    "memspec": "memspec/JEDEC_4Gb_DDR4-1866_8bit_A.json",
    "addressmapping": "addressmapping/am_ddr4_8x4Gbx8_dimm_p1KB_brc.json",
    "mcconfig": "mcconfig/fr_fcfs.json",
    "tracesetup": [
      { "type": "player", "clkMhz": 200, "name": "traces/example.stl" }
    ]
  }
}
```

`simulationid` is optional and is prefixed to output database names when present. `tracesetup` is used only by the standalone simulator; library users invoke `DRAMSys` directly.

## Simulation Configuration

Defined in [`Config/SimConfig.h`](../../src/configuration/DRAMSys/config/SimConfig.h) and resolved in [`SimConfig.cpp`](../../src/libdramsys/DRAMSys/simulation/SimConfig.cpp).

| Field | Type | Default | Meaning |
| --- | --- | --- | --- |
| `SimulationName` | string | `"default"` | Name used in output database names and reporting |
| `SimulationTime` | double (seconds) | unset | Forced simulation stop time; unset runs until initiators stop |
| `Debug` | bool | `false` | Enables debug messages in non-`NDEBUG` builds |
| `DatabaseRecording` | bool | `false` | Enables SQLite trace recording |
| `PowerAnalysis` | bool | `false` | Enables live DRAMPower analysis |
| `EnableWindowing` | bool | `false` | Enables periodic bandwidth/buffer-depth windows |
| `WindowSize` | unsigned | `1000` | Window size in DRAM clock cycles; must be >= 1 |
| `SimulationProgressBar` | bool | `false` | Shows transaction progress in the standalone simulator |
| `CheckTLM2Protocol` | bool | `false` | Inserts TLM-2.0 protocol checkers on controller sockets |
| `UseMalloc` | bool | `false` | Use `malloc` instead of `mmap` for storage |
| `AddressOffset` | uint64 | `0` | Subtracted from incoming addresses (used by gem5 coupling) |
| `StoreMode` | `"NoStorage"` / `"Store"` | `"NoStorage"` | Whether the DRAM model stores data |
| `TogglingRate` | object | unset | DRAMPower toggle-rate definition; required for power analysis with `NoStorage` |
| `ThermalSimulation` | bool | unset | Present in the schema; not consumed by the public core |

## Memory Specification

`memspec` is parsed by DRAMUtils into a `MemSpecVariant`. [`DRAMSys::createMemSpec()`](../../src/libdramsys/DRAMSys/simulation/DRAMSys.cpp) dispatches to a DRAMSys `MemSpec` subclass:

- DDR3, DDR4, LPDDR4,
- Wide I/O, Wide I/O 2,
- HBM2,
- GDDR5, GDDR5X, GDDR6,
- STT-MRAM.

Optional compile-time guards (`DDR5_SIM`, `LPDDR5_SIM`, `HBM3_SIM`) can enable additional standards in extended builds.

The `MemSpec` base class ([`MemSpec.h`](../../src/libdramsys/DRAMSys/configuration/memspec/MemSpec.h)) exposes geometry (`numberOfChannels`, `ranksPerChannel`, `banksPerRank`, `groupsPerRank`, `banksPerGroup`, `banksPerChannel`, `rowsPerBank`, `columnsPerRow`, `devicesPerRank`), burst geometry, `tCK`, refresh intervals, command execution times, data-strobe intervals, masked-write requirements, and `toDramPowerObject()`.

The configuration files under [`configs/memspec`](../../configs/memspec) contain architecture, timing, and power fields. `memoryId` and `memoryType` identify the device; the concrete type is inferred from the JSON structure by DRAMUtils.

## Address Mapping

Defined in [`Config/AddressMapping.h`](../../src/configuration/DRAMSys/config/AddressMapping.h) and consumed by [`AddressDecoder`](../../src/libdramsys/DRAMSys/simulation/AddressDecoder.cpp). Each field is an ordered list of address bit positions:

- `BYTE_BIT`, `COLUMN_BIT`, `ROW_BIT`,
- `BANK_BIT`, `BANKGROUP_BIT`,
- `RANK_BIT`, `CHANNEL_BIT`,
- `STACK_BIT`, `PSEUDOCHANNEL_BIT`.

An entry can be a single bit or an XOR group. For example:

```json
{
  "addressmapping": {
    "XOR": [{ "FIRST": 13, "SECOND": 16 }],
    "BYTE_BIT": [0, 1, 2],
    "COLUMN_BIT": [3, 4, 5, 6, 7, 8, 9, 10, 11, 12],
    "BANK_BIT": [13, 14, 15],
    "ROW_BIT": [16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29]
  }
}
```

`AddressDecoder::plausibilityCheck()` verifies that every address bit in the mapped range appears exactly once, byte bits are contiguous from bit 0, enough contiguous column bits exist for the maximum burst length, and the mapping dimensions match the selected `MemSpec`. Mismatches are fatal.

## Memory Controller Configuration

Defined in [`Config/McConfig.h`](../../src/configuration/DRAMSys/config/McConfig.h) and resolved with defaults in [`McConfig.cpp`](../../src/libdramsys/DRAMSys/controller/McConfig.cpp).

| Field | Values / default | Effect |
| --- | --- | --- |
| `PagePolicy` | `Open` (default), `OpenAdaptive`, `Closed`, `ClosedAdaptive` | Selects `BankMachine` implementation |
| `Scheduler` | `FrFcfs` (default), `Fifo`, `FrFcfsGrp`, `GrpFrFcfs`, `AgeGrpFrFcfs`, `GrpFrFcfsWm` | Selects per-bank request scheduler |
| `SchedulerBuffer` | `Bankwise` (default), `ReadWrite`, `Shared` | Selects buffer accounting/partitioning |
| `RequestBufferSize` | 8 | Per-bank or shared buffer depth |
| `RequestBufferSizeRead` / `Write` | 8 / 8 | Read/write buffer depths for `ReadWrite` mode |
| `LowWatermark` / `HighWatermark` | 0 / 0 | Write-mode switch thresholds for `GrpFrFcfsWm`; low must be > 0 and < high |
| `MaxAgeWaited` | 16 | Aging threshold for `AgeGrpFrFcfs` (WD3) |
| `CmdMux` | `Oldest` (default), `Strict` | Command selection policy |
| `RespQueue` | `Fifo` (default), `Reorder` | Response ordering policy |
| `RefreshPolicy` | `AllBank` (default), `NoRefresh`, `PerBank`, `Per2Bank`, `SameBank` | Refresh manager selection |
| `RefreshMaxPostponed` / `Pulledin` | 0 / 0 | Refresh flexibility limits |
| `PowerDownPolicy` | `NoPowerDown` (default), `Staggered` | Power-down manager selection |
| `Arbiter` | `Simple` (default), `Fifo`, `Reorder` | Multi-initiator/multi-channel arbitration |
| `MaxActiveTransactions` | 64 | Per-initiator limit for `Fifo`/`Reorder` arbiters |
| `RefreshManagement` | `false` | Enables RFM commands for standards that support them |
| `ArbitrationDelayFw` / `Bw` | 0 / 0 cycles | Arbitration latency |
| `ThinkDelayFw` / `Bw` | 1 / 0 cycles | Minimum controller turnaround delays |
| `PhyDelayFw` / `Bw` | 0 / 0 cycles | PHY latency on command/data paths |
| `BlockingReadDelay` / `WriteDelay` | 60 / 60 cycles | Constant delays for blocking transport (inaccurate; use with caution) |

Invalid enum values and zero buffer sizes are rejected with fatal reports.

## Trace Setup

[`Config/TraceSetup.h`](../../src/configuration/DRAMSys/config/TraceSetup.h) defines a type-tagged variant (`Initiator`) with four shapes:

1. **Trace player** (`type: "player"`): `clkMhz`, `name` (trace path), optional pending read/write limits. File extension selects `.stl` (absolute timestamps) or `.rstl` (relative delays).
2. **Traffic generator** (`type: "generator"`): `clkMhz`, `name`, `numRequests`, `rwRatio`, `addressDistribution` (`random` or `sequential`), optional `seed`, `minAddress`, `maxAddress`, `addressIncrement`, `dataLength`, `dataAlignment`, `maxTransactions`, and pending limits.
3. **State-machine generator** (`type: "statemachine"`): `states` containing active states (same fields plus `id`) or idle states (`id`, `idleClks`), plus `transitions` (`from`, `to`, `probability`).
4. **Row Hammer** (`type: "rowhammer"`): `numRequests`, `rowIncrement`, `clkMhz`, `name`; alternates reads between address `0x0` and `rowIncrement` with one outstanding request.

Trace file syntax:

```text
# cycle: [(length)] command hex-address [hex-data]
31: read 0x400140
56: write 0x7fff8000 0x123456789abcdef...
81: (128) read 0x400180
```

In `.stl`, timestamps are absolute cycles of the player clock. In `.rstl`, each timestamp is relative to the previous transaction's completion. If storage is enabled, write lines must include hex data whose length matches the request length.
