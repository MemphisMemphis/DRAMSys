# Recording and Trace Analyzer

DRAMSys records simulation activity into per-channel SQLite databases (`.tdb`) and provides a Qt/Qwt desktop application to inspect the resulting transactions, phases, bandwidth, power, and buffer depth.

## Recording Pipeline

When `SimConfig::DatabaseRecording` is true, [`DRAMSys`](../../src/libdramsys/DRAMSys/simulation/DRAMSys.cpp) creates one `TlmRecorder` per channel and inserts transparent recorders into the socket path:

```text
Arbiter -> [TLM protocol checker] -> [TlmATRecorder] -> Controller -> [DramATRecorder] -> Dram
```

The recorder database name is:

```text
<module-name>_<traceName>_ch<channel>.tdb
```

where `<traceName>` is `SimulationName`, or `<simulationid>_<SimulationName>` when `simulationid` is present. For the standalone executable, the module name is `DRAMSys`, so a typical file is `DRAMSys_example_ch0.tdb`.

`TlmRecorder` is shared by the channel's `Controller`, `Dram`, and the two AT recorders. `DRAMSys::end_of_simulation()` calls `finalize()` on every recorder.

## TlmRecorder

[`TlmRecorder`](../../src/libdramsys/DRAMSys/common/TlmRecorder.cpp) owns the SQLite connection and the transaction state map. It records:

- normal TLM phases (`BEGIN_REQ`, `END_REQ`, `BEGIN_RESP`, `END_RESP`),
- fixed DRAM command phases (`ACT`, `PREPB`, `RD`, `RDA`, `WR`, `WRA`, `MWR`, `MWRA`, refresh and refresh-management phases),
- power-down and self-refresh entry/exit phases,
- optional windowed power, bandwidth, and buffer depth,
- debug messages when debug logging is enabled.

### SQLite schema

The schema is defined in [`TlmRecorder.h`](../../src/libdramsys/DRAMSys/common/TlmRecorder.h):

| Table | Key columns | Purpose |
| --- | --- | --- |
| `Transactions` | `ID`, `Range`, `Address`, `DataLength`, `Thread`, `Channel`, `TimeOfGeneration`, `Command` | One row per transaction |
| `Ranges` | `id`, `begin`, `end` | SQLite R-tree index for fast time-span queries |
| `Phases` | `ID`, `PhaseName`, `PhaseBegin`, `PhaseEnd`, `DataStrobeBegin`, `DataStrobeEnd`, `Rank`, `BankGroup`, `Bank`, `Row`, `Column`, `BurstLength`, `Transact` | One row per phase attached to a transaction |
| `GeneralInfo` | ranks, bank groups, banks, clock, MC/memspec JSON, traces, window size, refresh limits, buffer depth, per-2-bank offset, RAS/CAS bus, pseudo-channel mode | Simulation metadata |
| `CommandLengths` | `Command`, `Length` | Command-bus length in cycles for every `Command` enum value |
| `Power` | `time`, `AveragePower` | Final or windowed power samples |
| `BufferDepth` | `Time`, `BufferNumber`, `AverageBufferDepth` | Windowed scheduler buffer occupancy |
| `Bandwidth` | `Time`, `AverageBandwidth` | Windowed bandwidth samples |
| `Comments` | `Time`, `Text` | User annotations saved by Trace Analyzer |
| `DebugMessages` | `Time`, `Message` | Timestamped debug output |

The database is created with `DROP TABLE IF EXISTS` statements, so a new simulation overwrites an existing database of the same name. SQLite is configured with exclusive locking, `synchronous=OFF`, and `journal_mode=OFF` for recording throughput.

### Buffering and commits

Completed transactions are appended to one of two in-memory vectors. When the current buffer reaches `transactionCommitRate` (8192 transactions), the recorder joins any previous commit thread, swaps buffers, and starts a background thread that writes the completed batch in a single SQLite transaction. `finalize()` terminates any remaining in-flight transactions, joins the writer, flushes the final buffer, and closes the database.

Child transactions created by the controller are attached to their parent transaction for recording. Refresh and power-down transactions are represented as synthetic transactions so that their phases can be displayed on the timeline.

## Bandwidth Recorders

### TlmATRecorder

[`TlmATRecorder`](../../src/libdramsys/DRAMSys/common/TlmATRecorder.cpp) sits between the arbiter and controller. It forwards all TLM calls and records phases into the shared `TlmRecorder`. When bandwidth recording is enabled, it counts write bytes at `BEGIN_REQ` and read bytes at `BEGIN_RESP`, then records bytes per second at each window boundary. In the current `DRAMSys` wiring, this recorder is created with bandwidth recording disabled; it still records phases.

### DramATRecorder

[`DramATRecorder`](../../src/libdramsys/DRAMSys/common/DramATRecorder.cpp) sits between the controller and DRAM. It records phases and, when windowing is enabled, counts CAS burst beats per rank. At each window boundary it converts beats to active time using `tCK / dataRate` and records the resulting average bandwidth. In the current wiring this is the recorder that writes the `Bandwidth` table.

Both recorders use `WindowSize * tCK` as the window period and average HBM pseudo-channel bandwidth when `MemSpec::pseudoChannelMode()` is true.

## Trace Analyzer

[`TraceAnalyzer`](../../src/traceAnalyzer/traceanalyzer.cpp) is a Qt widget application with one tab per opened `.tdb` file.

### Startup and command line

[`src/traceAnalyzer/main.cpp`](../../src/traceAnalyzer/main.cpp):

1. Creates `QApplication` and initializes the embedded Python interpreter with `pybind11::scoped_interpreter`.
2. Adds `${DRAMSYS_TRACE_ANALYZER_EXTENSION_DIR}/scripts` to `sys.path`.
3. Treats positional arguments as `.tdb` paths. If `-f` is present, each remaining argument is treated as a folder and all `*.tdb` files in that folder are opened.
4. Creates `TraceAnalyzer`, opens the requested tabs, and enters the Qt event loop.

### TraceDB

[`TraceDB`](../../src/traceAnalyzer/data/tracedb.cpp) wraps a `QSqlDatabase` connection for one `.tdb` file. On construction it:

- opens the SQLite file,
- prepares the common transaction/phase join query and debug-message queries,
- loads `GeneralInfo` and `CommandLengths`,
- computes transaction count, phase count, and trace length.

The main query joins `Transactions`, `Phases`, and `Ranges` and returns all phases belonging to transactions that overlap the requested time span. `parseTransactionsFromQuery()` groups rows by transaction ID and calls `PhaseFactory::createPhase()` for each phase name.

[`PhaseFactory`](../../src/traceAnalyzer/businessObjects/phases/phasefactory.cpp) maps database phase names to concrete `Phase` subclasses. It handles request/response phases (`REQ`, `RESP`), activation and precharge, all-bank/per-bank/per-2-bank/same-bank refresh and refresh-management commands, and power-down/self-refresh phases. Each phase object carries its time span, optional data-strobe span, rank/bank-group/bank/row/column/burst-length coordinates, command-bus spans, and drawing style.

### TraceFileTab

[`TraceFileTab`](../../src/traceAnalyzer/tracefiletab.cpp) is the per-database view. It owns or connects:

- `TraceNavigator` for time navigation and transaction lookup,
- `McConfigModel` and `MemSpecModel` for the configuration tables,
- available/selected trace-plot line models,
- the Qwt trace plot, scroller, bandwidth plot, power plot, and buffer-depth plot,
- the comment model and database file watcher,
- optional dependency-analysis widgets when `EXTENSION_ENABLED` is defined.

The tab watches the `.tdb` file and reloads when the file changes. Saving comments updates the `Comments` table; saving all tabs commits changes for every open database.

### EvaluationTool

[`EvaluationTool`](../../src/traceAnalyzer/evaluationtool.cpp) compares metrics across multiple trace files. It asks the Python bridge for the available metric names, lets the user select metrics, displays calculated values in a tree, and exports the result as CSV. It also invokes plot generation for selected trace files.

### PythonCaller and expected Python modules

[`PythonCaller`](../../src/traceAnalyzer/businessObjects/pythoncaller.cpp) imports modules from the configured extension scripts directory and calls these functions:

| Module | Function | Contract |
| --- | --- | --- |
| `metrics` | `getMetrics(path)` | Returns a list/sequence of metric names |
| `metrics` | `calculateMetrics(path, selectedMetrics)` | Returns a sequence of `(name, value)` pairs; `selectedMetrics` is a vector of selection flags |
| `plots` | `generatePlots(path)` | Returns a string describing generated plots or an error |
| `vcdExport` | `dumpVcd(path)` | Returns VCD text as a string |

The public repository does not contain these Python modules; they are expected under `extensions/apps/traceAnalyzer/scripts`. The **Metrics** and **Export as VCD** menu actions and dependency analysis are guarded by `EXTENSION_ENABLED`; without the extension build, the UI displays a disclaimer and disables those features.

## Inspecting a Trace Directly

For quick debugging, the SQLite database can be queried without the GUI:

```sql
SELECT ID, Address, DataLength, Command, TimeOfGeneration
FROM Transactions
ORDER BY ID
LIMIT 20;

SELECT PhaseName, PhaseBegin, PhaseEnd, Rank, Bank, Row, Column
FROM Phases
WHERE Transact = 1
ORDER BY PhaseBegin;
```

Times in the database are SystemC time values (the `GeneralInfo` table records the clock period and unit). The Trace Analyzer converts them to display units using the `clk` and `UnitOfTime` metadata.

## Related Pages

- [Configuration](03-configuration.md) for `DatabaseRecording`, `EnableWindowing`, `WindowSize`, and `SimulationName`.
- [Simulation Core](04-simulation-core.md) for the phases that are recorded.
- [Standalone Simulator](06-standalone-simulator.md) for how a trace file is produced from a run.
