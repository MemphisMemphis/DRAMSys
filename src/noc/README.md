# DRAMSys NoC models

`DRAMSys::NoC_2x2` is a lightweight demo NoC. It preserves the existing
four-port DRAMSys interface while routing directly to the selected target and
adding a Manhattan-distance hop delay.

`DRAMSys::NoC` is the abstract base interface. It owns the per-instance
initiator and target counts (`NumInitiator` and `NumTarget`) and the public
`targetSockets`/`initiatorSockets`; concrete implementations derive from it and
define their own topology dimensions.

```text
    DRAMSys port 0 --- port 1
          |              |
    DRAMSys port 2 --- port 3
```

The public API is unchanged:

- `targetSockets[0..3]`: upstream target sockets for external initiators.
- `initiatorSockets[0..3]`: downstream initiator sockets for DRAMSys targets.
- `decodeTarget(address)`, `transactionsRouted()`, `totalHops()`, and
  `resetStats()`.

## Demo NoC

`DRAMSys::NoC_2x2` provides a dependency-free 2x2 topology:

```text
    0 --- 1
    |     |
    2 --- 3
```

It decodes the target from the configured address window, routes the transaction
directly to `initiatorSockets[target]`, and adds `hopDelay * hopCount` to the
TLM timing annotation. The demo supports blocking and non-blocking TLM-2.0,
debug transport, and DMI invalidation. It does not model router contention,
buffers, or separate request/response channels.

`transactionsRouted()` counts accepted upstream request transactions.
`totalHops()` is the exact Manhattan distance on the demo 2x2 topology.

## Optional generated backend

An optional generated NoC backend preserves the same four-port interface. Its
build configuration, runtime libraries, topology, address translation, TLM
limitations, statistics, and binding example are documented in
[skc/README.md](skc/README.md).
