# ADR-0011: Load-test bots are real ENet clients in a separate process

**Status:** accepted (Stage 2, 2026-11-30)

**Context.** The Stage 2 DoD needs 128 simulated players moving in the world while we measure tick
time and bandwidth. Bots simulated *inside* the server process would skip the network: no packet
encoding, no ENet reliability/acks, no socket I/O. That would understate both CPU and bandwidth.

**Decision.**
- **What a bot is:** `bq/sim/BotClient` is a headless client that speaks the real protocol over
  its own ENet host. It does the handshake, 60 Hz input in 30 Hz redundant batches, snapshots,
  spawns, and the full chunk stream (decoded and counted).
- **The harness:** a separate `Bots` executable (Windows + Linux, Shared only) drives N of them
  from one thread.
- **Tests:** the loopback test reuses `BotClient` in-process against a real `GameServer`.
- **Spawn positions:** bots choose where they spawn through a debug field in `ClientHello`. Only
  servers started with `--allow-debug-spawn` honour it.

**Consequences.**
- **What the measurements cover:** the server's numbers include the real network path. Bandwidth
  is measured from ENet's wire counters plus the UDP/IP header per datagram.
- **No prediction in bots:** bots don't predict, so they don't measure client prediction cost.
  The real observer client covers client-side cost (`-WithClient`).
- **Loopback only:** a single machine and loopback means no real latency or loss. Prediction under
  latency, jitter and loss is covered by the deterministic in-process test
  (`test_prediction.cpp`).
