# Stage 2: Authoritative 128-Player Networking & Movement

**Status:** complete on Windows. Linux still builds only Server, Bots and Tests, and is still
unverified locally. Date: 2026-11-30.

## Scope delivered

- **Protocol v3** (`bq/net/GameMessages`):
  - input batches (60 Hz commands, 30 Hz batches, 6× redundancy);
  - snapshots (exact own state, plus 12-byte quantised entity updates);
  - reliable entity spawn/despawn;
  - chunk stream messages: column info, chunk data, unloads, requests;
  - server corrections.

  The handshake now carries the stream radius, a debug spawn, the entity id and spawn, the AOI
  radius and fly permission. The version is checked before the hello is decoded.
- **Session layer:** generic send/receive on `ServerHost` and `ClientConnection`, a game-message
  inbox, per-client payload counters, ENet wire/datagram totals, and reliable bytes in flight for
  backpressure.
- **Server authority** (`bq/sim/`, all in Shared):
  - `GameServer`: the session.
  - `ServerWorld`: the simulation radius generated on jobs, hashes, edits/versions, audits.
  - `PlayerSim`: input queue, real-time command budget (anti speed-hack), fly permission, hold
    while terrain loads, gravity for silent clients.
  - `Replication`: spatial grid, AOI with hysteresis, priority-budgeted snapshots.
  - `ChunkStreamer`: hybrid, hash-verified streaming with audits, data for edits and mismatches,
    unloads, byte budget and backpressure.
- **Client:**
  - prediction and reconciliation (`Predictor`) with error smoothing;
  - remote players interpolated 100 ms behind (`EntityInterpolator`);
  - `ClientWorld` network mode: generates announced columns only, verifies hashes, requests and
    applies chunk data, remeshes edits;
  - instanced coloured avatars (`entity.*.hlsl`) and name tags;
  - an overlay "Network" section, and the `--bench-observe` mode.
- **Bots:** `Bots` executable plus `bq/sim/BotClient`. They are real ENet clients with hub and
  explorer behaviours and a stats summary.
- **Metrics:**
  - per-second server stats, logged every 10 s, with `--stats-csv`, and a PASS/FAIL `--summary-out`;
  - `scripts/run_load_test.ps1`, a single PASS/FAIL report that also checks the observer actually
    saw the crowd.
- **Config:** `game.json` `network` and `load_test` sections.
- **Docs:**
  - new: NETCODE, LOAD_TESTING, and ADR-0009/0010/0011;
  - updated: NETWORK_PROTOCOL (all byte layouts), ARCHITECTURE, BUILD, WORLD_ENGINE, SCHEMAS.

## Definition of Done: evidence

**Load test:** `scripts\run_load_test.ps1 -Bots 128 -Seconds 120 -WithClient` on Release, loopback,
steady state of 100 s after a 20 s warm-up. The setup was 128 bots plus 1 real observer client
(129 players at peak). Half the bots crowded around spawn and half explored 600 m out.

| Target | Result | |
|---|---|---|
| Server holds 20 Hz | **20.00 Hz** measured, 0 overruns | PASS |
| Tick average ≤ 10 ms | **4.91 ms** (sim + replication + streaming) | PASS |
| Tick p99 ≤ 25 ms | **6.71 ms**, max 18.7 ms | PASS |
| Downstream per player ≤ 32 KB/s | **11.55 KB/s** average (worst second 30.7 KB/s) | PASS |
| Upstream per player ≤ 4 KB/s | **2.43 KB/s** average (worst second 4.9 KB/s) | PASS |
| Real client keeps 60+ FPS with everyone in view | observer drew **68 players** on average with name tags: p99 **0.85 ms**, max 3.4 ms, **0 frames over 16.7 ms** | PASS |

**Other measurements from the load test:**
- 42 entities in each player's area of interest on average, 82 at most.
- Every bot got 20 snapshots/s.
- The stalest entity update was 1.05 s, which is the refresh rule for entities standing still.
- Bots walked 74 km in total with 0 server corrections.
- The chunk stream sent 31k generate tokens and 24k hash infos. No chunk data was needed: every
  generated column matched the server.

**Bandwidth** counts ENet wire bytes plus the 28-byte UDP/IP header per datagram. The worst seconds
are the join and leave bursts: initial chunk announcements, and despawns as 128 bots disconnect at
the end.

**Full-data worst case** (`-StreamFull`, informational, ADR-0009):

| Measure | Result |
|---|---|
| Downstream per player | 32.4 KB/s steady, 55 KB/s including the join, worst second 64 KB/s |
| Tick average / p99 | 9.3 / 15.5 ms |
| Chunks sent as data | 198k, all valid |

This is why streaming is hybrid.

### Tests

**86 test cases, 60,577 assertions** pass in Debug, Dev and Release, from a clean cache. New in
Stage 2:

| Suite | What it shows |
|---|---|
| `test_messages` | every message round-trips; quantisation within 1/64 m; truncated or garbage packets rejected |
| `test_player_sim` | flooding 160 commands/s moves no faster than real time; duplicates and gaps handled; fly needs permission; players held without terrain; silent clients fall |
| `test_prediction` | over ramps and a partial step, at 100 ms RTT with ±15 ms jitter and 10% loss both ways: **0 corrections, 0 m error, 0 lost inputs**. Corrections converge and smooth; remote interpolation and gap handling |
| `test_aoi` | hysteresis spawn/despawn; snapshot budget never exceeded with 127 players crowded around a client; every entity refreshed within 1 s (worst 0.2 s); idle entities not re-sent |
| `test_chunk_stream` | nearest-first announcements; server hashes equal client-generated hashes; edits stream as data; requests served; unloads on moving away; audits verify far columns |
| `test_server_loopback` | a real `GameServer` and 16 bots over ENet for 8 s: everyone sees everyone, everyone moves, the chunk stream arrives, bandwidth within target (4.8 / 2.4 KB/s), clean disconnects |

### Manual checks

- **Client among bots (Dev):** smooth remote avatars and name tags. Prediction showed 0
  corrections at 18–22 ms RTT, and the chunk stream logged hashes verified with 0 mismatches.
- **Edits:** `--test-edits` delivers the spawn pillar's chunk as `ChunkData`. The overlay shows
  "0 mismatched, 1 chunk downloaded".
- **Regressions:**
  - offline (`--no-connect`) still uses local generation;
  - the Stage 1 benchmark is unchanged (1,388–1,467 FPS, 0–1 frames over 16.7 ms);
  - `run_multi_client.ps1 -Count 3` gives 3 handshakes and 3 clean disconnects.

## Bugs found and fixed during the stage

- **ServerFull for the observer.** The 128 bots filled a 128-player server, but the DoD is bots
  *plus* real clients. The load test now runs with `--max-players Bots+8`, and the report fails if
  the observer didn't actually see the crowd. The first run had wrongly passed it.
- **Tick rate shown as 20.6 Hz.** Stats windows are slightly longer than 1 s; the rate is now
  computed from the real window durations.
- **False hash mismatch on edited columns.** Verification ran before the pushed `ChunkData`
  arrived. Edited columns now wait briefly before being verified.
- **`bench_client.ps1` never ran the benchmark.** The Stage 1 commit had `*> $null` on a native
  call, which PowerShell 5.1 skipped entirely. Restored `2>&1 | Out-Null`.

## Known gaps / carried forward

- **Linux:** `Bots` and the new Shared code are portable but uncompiled here. CI is still pending a
  remote.
- **Loopback only:** the load test runs on one machine without real latency or loss. Prediction
  under latency, jitter and loss is covered by the deterministic test instead.
- **Edits:** there is no gameplay voxel editing yet. The edit and data path is exercised only by
  `--test-edits` and the tests.
- **Persistence:** pinned (edited) columns live only in memory until Stage 6.
- **Snapshots:** no delta compression (ADR-0010). There is ample headroom today: 11.6 of the
  32 KB/s budget.
- **Visuals:** avatars are placeholder boxes until the Stage 7 model builder. Third-person camera
  comes in Stage 4.
