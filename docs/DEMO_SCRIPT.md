# 3-Minute Demo Video Script — QNX-CAN-Guard v2.0

> [English](DEMO_SCRIPT.md) | [繁體中文對照版](DEMO_SCRIPT.zh-TW.md)
>
> **Target length**: `2:35 – 2:50` (strictly under the 3:00 Devpost limit)
> **Recording layout**: Split-screen terminal (Top-left: `venus` Linux Host running `pc_ecu_sim.py` with live `0x400/0x410` actuator output; Bottom-left: Pi 4B QNX 8.0 fault-injection terminal; Right: Pi 4B QNX 8.0 running `guard_cli`) + opening shot of the physical CAN bus bench.

---

## Pre-Recording Checklist

1. `venus`: `can0` is UP at 500 kbps (`sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0`).
2. Pi 4B (QNX 8.0): `~/qnx-can-guard/start_all.sh` executed (`/dev/serusb1` ready).
3. Pi 4B (QNX 8.0): `~/qnx-can-guard/bin/run_guard.sh /dev/serusb1` running in background.
4. Pi 4B (QNX 8.0): `~/qnx-can-guard/bin/guard_cli` open in the main right-hand pane (`STATUS=NORMAL`, `Telemetry: FRESH`).
5. `venus`: `python3 ~/develop/code/qnx-can-guard/host/pc_ecu_sim.py` open in the top-left pane.
6. Pi 4B (QNX 8.0): A spare SSH pane in the bottom-left with `sudo slay -9 can_rx_drv` pre-typed (followed by `sudo slay -s STOP can_rx_drv` for Hang demo).

---

## Shot-by-Shot Timeline & Narration

### Scene 1 — Hook & Physical Hardware Setup (`0:00 – 0:22`)
- **Visual**: Show physical bench photo/clip (`venus` PCAN-USB FD → twisted pair CAN_H/CAN_L/GND with dual 120 Ω termination → MKS CANable V2.0 Pro S → Raspberry Pi 4B running QNX OS 8.0), then cut to the v2.0 Architecture diagram.
- **Narration**:
  > "Modern vehicles depend on CAN bus for safety-critical control, yet legacy CAN lacks authentication and a crashed or frozen driver can blind the entire system. Hi, I'm Jeffrey, and this is **QNX-CAN-Guard** — a self-healing vehicle CAN safety policy and arbitration prototype running on **QNX OS 8.0** on a Raspberry Pi 4B with real physical CAN bus hardware."

### Scene 2 — QNX Microkernel & Bidirectional IPC Architecture (`0:22 – 0:48`)
- **Visual**: Highlight the 3 isolated user-space processes: `can_rx_drv` ↔ (`MsgSend`/`MsgReply` IPC) ↔ `can_guard_resmgr` (`/dev/can_guard`) ← `ha_supervisor` (elevated RT priority + `SIGCHLD` + 600 ms heartbeat hang monitor).
- **Narration**:
  > "Rather than running everything inside a monolithic kernel, QNX-CAN-Guard isolates untrusted bus I/O into `can_rx_drv`, which exchanges frames synchronously via native QNX `MsgSend` and `MsgReply` with `can_guard_resmgr` — a POSIX Resource Manager at `/dev/can_guard`. Decisions (`0x400`/`0x410`) flow right back onto the physical CAN bus, while a high-priority `ha_supervisor` watches the driver for both crashes and hangs."

### Scene 3 — Normal Driving Baseline & Safe-Lock (`0:48 – 1:12`)
- **Visual**: `pc_ecu_sim.py` streams 500 kbps telemetry at 20 msg/s (`60 km/h`, `Gear D`, `Telemetry: FRESH`).
- **Action**:
  1. Press **`4`** (Door UNLOCK while driving) → Left pane prints `[QNX RSP 0x400] DENY (REASON_UNSAFE_VEHICLE_STATE) | Actuator=LOCKED`; right pane flashes `SAFE_LOCK`.
- **Narration**:
  > "Over our 500 kbps physical bus, the host simulates highway driving at 60 km/h in Drive. When an unlock request (`0x200`) arrives while moving, QNX immediately replies on `0x400` with `DENY (UNSAFE_VEHICLE_STATE)` and the door actuator stays locked."

### Scene 4 — Two-Stage Synthetic UWB Auth, Replay & Attack Blocking (`1:12 – 1:55`)
- **Actions** (~3 s pause between steps):
  1. Press **`2`** (Park: `0 km/h, Gear P`), then **`7`** (UWB Relay attack: `120 cm, -95 dBm`) → `0x410 DENY (REASON_UWB_RSSI_MISMATCH)`.
  2. Press **`3`** (Valid UWB Auth: `120 cm, -55 dBm, flag=1`) → `0x410 ALLOW`, right pane shows `UWB Token: VALID(3.0s)`.
  3. Press **`4`** (Door UNLOCK) → `0x400 ALLOW | Actuator=UNLOCKED`, token immediately consumed to `NONE`.
  4. Press **`6`** (Replay last `0x200`) → `0x400 DENY (REASON_DUP_SEQ)`.
  5. Press **`8`** (Speed Spoof 210 km/h) & **`0`** (Per-ID Flood) → `SPOOF_ALERT` & `FLOOD_ALERT` (with `≤ 2/s` DENY throttle), auto-recovering to green `NORMAL` after 5 quiet seconds.
- **Narration**:
  > "Once parked, unlocking requires a two-stage synthetic UWB authorization (`0x210`). A relay-like RSSI mismatch is rejected immediately. A valid ranging frame issues a one-time 3-second token, allowing a single unlock before the token is consumed. Replaying the same sequence number is blocked with `DUP_SEQ`, and speed spoofing or per-ID bus floods are caught without corrupting telemetry."

### Scene 5 — Microkernel Self-Healing: Crash + Hang Recovery (`1:55 – 2:32`)
- **Actions** (Bottom-left Pi 4B terminal):
  1. Run **`sudo slay -9 can_rx_drv`** (Crash) → Right panel shows `Crash:1`, new `Active PID`, `Spawn ~1.1 ms`, `Ready` & `E2E_RX` latencies, zero state loss.
  2. Run **`sudo slay -s STOP can_rx_drv`** (Hang / Freeze) → After ~600 ms heartbeat timeout, `ha_supervisor` detects the hang, terminates the frozen driver, and respawns a clean PID (`Hang:1`, `Detect ~600 ms`, `Spawn ~1.2 ms`) while `/dev/can_guard` stays online!
- **Narration**:
  > "Now watch QNX fault isolation under real failures. First, we crash the driver with `sudo slay -9 can_rx_drv`: `ha_supervisor` spawns a fresh driver in just ~1 millisecond with zero state loss. Next, we freeze the driver using `sudo slay -s STOP` to simulate a hang. Within 600 milliseconds, the missed heartbeat triggers automatic kill-and-respawn, restoring CAN reception while `/dev/can_guard` never drops a beat."

### Scene 6 — Wrap-Up, Unit Tests & Codelab (`2:32 – 2:48`)
- **Visual**: Show GitHub repo, `make -C qnx test` all-pass output, and `docs/CODELAB_RPI4_QNX8.md`.
- **Narration**:
  > "All source code, host-side unit tests, automated self-healing benchmarks, and a complete bilingual Raspberry Pi 4B QNX 8.0 Codelab — including user-space `devc-serusb` bring-up with zero kernel rebuilds — are open-source on GitHub. Thanks for watching!"
