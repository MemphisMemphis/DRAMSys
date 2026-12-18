# 2x2 Mesh NoC

`DRAMSys::NoC` is a simple SystemC/TLM-2.0 mesh network-on-chip model.

```text
    node 0 --- node 1
      |          |
    node 2 --- node 3
```

The model exposes:

- `targetSockets[0..3]`: upstream target sockets for four external initiators.
- `initiatorSockets[0..3]`: downstream initiator sockets for four external
  targets, such as DRAMSys instances.

It supports both LT (`b_transport`) and AT (`nb_transport_fw`/`nb_transport_bw`)
forwarding. Routing is deterministic XY routing, and each hop adds `hopDelay` to
the TLM delay. Router contention and buffering are not modeled.

Each target owns a contiguous `targetWindowSize`-byte address window. The
target is selected by `address / targetWindowSize`.

Example binding:

```cpp
DRAMSys::NoC noc("noc");

initiator.iSocket.bind(noc.targetSockets[0]);
noc.initiatorSockets[0].bind(dramsys->tSocket);
```
