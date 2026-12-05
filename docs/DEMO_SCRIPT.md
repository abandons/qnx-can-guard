# 2:40 Demo Video Script — QNX-CAN-Guard v2.0 (4-Pane Layout)

> **Target length**: `2:35 – 2:45` (strictly under the 3:00 Devpost limit)
> **Scope & Accuracy**: Explicitly present this as a **CAN safety policy & arbitration prototype** running on an isolated **500 kbps Classic CAN 2.0A** test bench with **synthetic UWB inputs** (no real UWB chip, no cryptographic SecOC). Keep narration focused on *"what happened → what QNX decided → what changed"*.

---

## Fixed 4-Pane Screen Layout

| Pane | Title Label | Process / Role |
| :--- | :--- | :--- |
| **Top-Left** | `HOST SIMULATOR` | `python3 host/pc_ecu_sim.py` — shows stage banners & live `0x400`/`0x410` replies |
| **Bottom-Left** | `IVI / SIMULATED VEHICLE` | `python3 host/ivi_dashboard.py` — Standby → Synthetic UWB Radar → Driving Cluster |
| **Top-Right** | `QNX POLICY ENGINE` | Pi 4B QNX 8.0 `guard_cli` — prominent `QNX Decision` banner, telemetry, PID & latencies |
| **Bottom-Right** | `FAULT INJECTION` | Pi 4B QNX 8.0 shell — runs `sudo slay -9 can_rx_drv` during Stage 4 |

---

## Pre-Recording Checklist

1. Linux host (`venus`): `sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0`
2. Pi 4B (QNX 8.0, background): `~/qnx-can-guard/start_all.sh && ~/qnx-can-guard/bin/run_guard.sh /dev/serusb1`
3. Top-Right: `~/qnx-can-guard/bin/guard_cli` (`STATUS=NORMAL`, `Telemetry: FRESH`).
4. Bottom-Left: `python3 host/ivi_dashboard.py -c can0` (starts in `STANDBY` sleep view).
5. Top-Left: `python3 host/pc_ecu_sim.py` (ready to press `d`, or run with `--auto-demo --ssh-fault qnxuser@<PI4_IP>`).
6. Bottom-Right: Pi 4B SSH pane with `sudo slay -9 can_rx_drv` pre-typed.

---

## Unified 2:40 Shot-by-Shot Timeline (Synced with `demo_subtitles.en.srt` & `[d]`)

| Time | Focus Pane & On-Screen Tag | Visual Evidence & Narration Goal |
| :--- | :--- | :--- |
| **`0:00 – 0:15`** | Physical CAN Bench → 4-Pane Overview | Show PCAN-USB (Classic CAN 2.0A, 500 kbps) ↔ dual 120 Ω twisted pair ↔ MKS CANable ↔ Raspberry Pi 4B QNX 8.0, then reveal the 4 panes with IVI in `STANDBY`. |
| **`0:15 – 0:30`** | Architecture Overlay (`architecture-v2.svg`) | Briefly highlight the 3 isolated user-space processes (`can_rx_drv` ↔ `MsgSend`/`MsgReply` ↔ `can_guard_resmgr` `/dev/can_guard` ← `ha_supervisor`). |
| **`0:30 – 1:05`** | **STAGE 1 & 2**: `SIMULATED RELAY-RISK DENIED` → `ONE-TIME TOKEN UNLOCK` | Press **`d`** in Top-Left:<br>1) Synthetic UWB input (`1.0m, -95dBm`) wakes IVI → QNX replies `0x410 DENY (RSSI_MISMATCH)` → Door stays `LOCKED`.<br>2) Synthetic owner walks `15m → <10m Welcome → 1.0m Driver` → `0x210 → 0x410 ALLOW` (3s token) → `0x200 → 0x400 ALLOW` → IVI shows `DOOR: UNLOCKED` and token consumed.<br>3) Auto-lock, engine start, IVI switches to digital cluster (`0 → 60 km/h` with gear-shift RPM). |
| **`1:05 – 1:40`** | **STAGE 3**: `BLOCKED WHILE DRIVING` → `DUP_SEQ` → `SPOOF_ALERT` | While cruising at ~60 km/h (Gear D):<br>1) Unlock request (`0x200`) → QNX banner shows `0x400 DENY (UNSAFE_VEHICLE_STATE)` → IVI keeps `SAFE-LOCK`.<br>2) Duplicate sequence number → QNX replies `0x400 DENY (DUP_SEQ)`.<br>3) Speed spoof (`210 km/h` jump) → QNX flags `SPOOF_ALERT`, IVI speedometer stays steady at ~60 km/h. |
| **`1:40 – 2:15`** | **STAGE 4**: `DRIVER CRASH -> RECOVERED` (Bottom-Right + Top-Right) | Run **`sudo slay -9 can_rx_drv`**.<br>Highlight in Top-Right: **Old PID → New PID**, separated **Spawn / Ready / E2E RX** latencies, `/dev/can_guard` stays online with **zero state reset**, and 20 msg/s CAN reception resumes immediately. *(Note: 600 ms Hang detection via `slay -s STOP` is documented in the repo & Devpost benchmarks.)* |
| **`2:15 – 2:40`** | Repo, CI & Codelab Wrap-Up | Show GitHub repo, `make -C qnx test` (6 suites passing), GitHub Actions CI, and the step-by-step RPi 4B QNX 8.0 Codelab. |
