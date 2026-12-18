# Build and Entry Points

## CMake Targets

The top-level [`CMakeLists.txt`](../../CMakeLists.txt) defines four main build areas:

| Target / subdirectory | CMake option | Output |
| --- | --- | --- |
| `configuration` / `DRAMSys::config` | Always built | JSON configuration structs and loader |
| `libdramsys` / `DRAMSys::libdramsys` | Always built | Reusable SystemC/TLM DRAM subsystem library |
| `simulator` + `DRAMSys` executable | `DRAMSYS_BUILD_CLI` (ON when top-level) | Standalone trace/traffic simulator |
| `TraceAnalyzer` executable | `DRAMSYS_BUILD_TRACE_ANALYZER` (OFF by default) | Qt/Qwt trace viewer |

Additional options:

- `DRAMSYS_BUILD_TESTS` (OFF): enables the `tests` directory.
- `DRAMSYS_BUILD_BENCHMARKS` (OFF): enables the `benches` directory.
- `DRAMSYS_BUILD_TOOLS` (OFF): enables the `tools` directory.
- `DRAMSYS_ENABLE_COVERAGE` (OFF): includes `cmake/coverage.cmake`.
- `DRAMSYS_ENABLE_EXTENSIONS` / `DRAMSYS_EXTENSIONS_DIR`: proprietary extension hook; if an `extensions/` directory exists it is added automatically.
- `DRAMSYS_USE_FETCH_CONTENT` (ON when top-level): fetches SystemC 2.3.4, SQLite3, nlohmann_json, DRAMUtils 1.7.0, and DRAMPower 5.4.1.
- `DRAMSYS_USE_FETCH_CONTENT_INTERNAL`, `..._SYSTEMC`, `..._SQLITE3`, `..._NLOHMANN_JSON`, `..._PYBIND`: per-dependency switches.

The project requires C++17 and CMake 3.21+ (presets declare 3.25+ for their own use).

## Dependencies

Core dependencies:

- SystemC 2.3.4 (fetched or provided externally; set `SYSTEMC_HOME` and `DRAMSYS_USE_EXTERNAL_SYSTEMC` for a preinstalled copy),
- SQLite3,
- DRAMUtils (memory specifications and JSON helpers),
- DRAMPower (power model),
- nlohmann_json (fetched).

Trace Analyzer adds:

- Qt5 Core/Gui/Widgets/Sql,
- Qwt,
- Python 3 development and interpreter,
- pybind11,
- Python packages listed in [`requirements.txt`](../../requirements.txt): `matplotlib`, `numpy`, `pyvcd`, `tqdm`.

## Build Commands

Basic build:

```bash
cmake -S . -B build
cmake --build build
```

Build only the reusable library (no CLI):

```bash
cmake -S . -B build -DDRAMSYS_BUILD_CLI=OFF
cmake --build build
```

Enable the Trace Analyzer:

```bash
cmake -S . -B build -DDRAMSYS_BUILD_TRACE_ANALYZER=ON
cmake --build build
```

The repository also provides [`CMakePresets.json`](../../CMakePresets.json): `dev`, `dev-local`, `dev-vcpkg`, and `coverage`, with matching build/test presets. `dev` enables tests, benchmarks, and Trace Analyzer; `dev-local` disables FetchContent; `dev-vcpkg` uses vcpkg for system dependencies.

## Standalone CLI Entry Point

[`src/simulator/main.cpp`](../../src/simulator/main.cpp) is the `sc_main` entry point:

1. Determine the configuration path: `argv[1]` if provided, otherwise `${DRAMSYS_RESOURCE_DIR}/ddr4-example.json`.
2. Parse it with `DRAMSys::Config::from_path()`.
3. Construct `Simulator(std::move(configuration), std::move(baseConfig))`.
4. Call `simulator.run()`.

Typical invocations:

```bash
cd build/bin
./DRAMSys
./DRAMSys ../../configs/lpddr4-example.json
./DRAMSys path/to/sim.json path/to/config-dir/
```

The second optional argument is accepted by the historical CLI convention; in the current code, trace paths are resolved relative to the directory of the base configuration file.

## Library Embedding Entry Point

To embed DRAMSys in another SystemC/TLM project:

```cpp
#include <DRAMSys/config/DRAMSysConfiguration.h>
#include <DRAMSys/simulation/DRAMSys.h>

auto config = DRAMSys::Config::from_path("configs/ddr4-example.json");
DRAMSys::DRAMSys memory("memory", config);

// Bind one or more initiator sockets to memory.tSocket.
// Start the SystemC simulation with sc_core::sc_start().
```

Useful public APIs on `DRAMSys`:

- `tSocket`: multi-passthrough target socket for initiators.
- `idle()`: true when every channel controller has no outstanding payloads.
- `registerIdleCallback()`: invoked when a controller transitions to idle.
- `getSimConfig()`, `getMcConfig()`, `getMemSpec()`, `getAddressDecoder()`: read-only access to resolved configuration and mapping.

The library is built with `DRAMSYS_RESOURCE_DIR` defined to the repository `configs/` directory, which is used by the standalone CLI default path.

## Extension Hook

If a directory named `extensions/` exists at the repository root, the top-level CMake file adds it as a subdirectory. [`cmake/enable_extensions.cmake`](../../cmake/enable_extensions.cmake) provides `dramsys_enable_extensions()` for proprietary subdirectories. Trace Analyzer code uses `EXTENSION_ENABLED` guards for features that only exist in the extended build.
