# 2:40 Demo Video Script & Voiceover — QNX-CAN-Guard v2.0

> **Target Length**: `2:35 – 2:45` (strictly under the 3:00 Devpost limit)
> **Narration Rule**: Keep spoken English natural and story-driven (*what happened → what QNX decided → what changed*). Do **not** read raw CAN hex IDs aloud; let the 4 panes and on-screen subtitles carry exact IDs, reason codes, PIDs, and millisecond timings.
> **Scope Accuracy**: Present this transparently as a **CAN safety policy & arbitration prototype** running on an isolated **500 kbps Classic CAN 2.0A** test bench using **synthetic UWB inputs** (no real UWB chip, no cryptographic SecOC).

---

## Fixed 4-Pane Screen Layout

| Pane | Label | Process / Role |
| :--- | :--- | :--- |
| **Top-Left** | `HOST SIMULATOR` | `python3 host/pc_ecu_sim.py` — triggers stages & logs QNX replies |
| **Bottom-Left** | `IVI / SIMULATED VEHICLE` | `python3 host/ivi_dashboard.py` — Standby → Synthetic UWB Radar → Driving Cluster |
| **Top-Right** | `QNX POLICY ENGINE` | Pi 4B QNX 8.0 `guard_cli` — prominent `QNX Decision` banner, PID & 3-stage latencies |
| **Bottom-Right** | `FAULT INJECTION` | Pi 4B QNX 8.0 shell — runs `sudo slay -9 can_rx_drv` |

---

## Pre-Recording Checklist

1. Linux host (`venus`): `sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0`
2. Pi 4B (QNX 8.0, background): `~/qnx-can-guard/start_all.sh && ~/qnx-can-guard/bin/run_guard.sh /dev/serusb1`
3. Top-Right: `~/qnx-can-guard/bin/guard_cli` (`STATUS=NORMAL`, `Telemetry: FRESH`).
4. Bottom-Left: `python3 host/ivi_dashboard.py -c can0` (starts in `STANDBY` sleep screen).
5. Top-Left: `python3 host/pc_ecu_sim.py` (press `d`, or pass `--auto-demo --ssh-fault qnxuser@<PI4_IP>`).
6. Bottom-Right: Pi 4B SSH shell ready with `sudo slay -9 can_rx_drv`.

---

## 2:40 Timeline & Spoken Voiceover Draft (Synced with `demo_subtitles.en.srt`)

### 1. Hardware Hook (`0:00 – 0:08`)
- **Visual**: Quick pan of the physical 500 kbps Classic CAN bench (PCAN-USB ↔ dual 120 Ω twisted pair ↔ MKS CANable ↔ Raspberry Pi 4B running QNX OS 8.0).
- **Voiceover**:
  > "Legacy vehicle CAN buses lack native authentication, and a single crashed driver can blind safety monitoring. This is **QNX-CAN-Guard** — a self-healing CAN safety policy prototype running on **QNX OS 8.0** over real physical CAN hardware."

### 2. Four-Pane Layout & Microkernel Isolation (`0:08 – 0:22`)
- **Visual**: Cut to the 4-pane screen (`IVI` in low-power `STANDBY`) with brief callout labels for the 3 isolated QNX user-space processes (`can_rx_drv` ↔ `MsgSend/MsgReply` ↔ `can_guard_resmgr` `/dev/can_guard` ← `ha_supervisor`).
- **Voiceover**:
  > "Here are our four live views: the host simulator on the top left, our Qt simulated vehicle in standby below, the QNX policy engine on the top right, and fault injection on the bottom right. Instead of a monolithic kernel, QNX isolates bus I/O, policy arbitration, and high-availability supervision into separate user-space processes."

### 3. Parked: Simulated Relay-Risk Denied → Synthetic UWB Unlock → Start Engine (`0:22 – 1:00`)
- **Action**: Press **`d`** in `HOST SIMULATOR`.
- **Visual**:
  - `STAGE 1`: Synthetic UWB input (`1.0m, -95dBm`) wakes IVI → QNX banner flashes `DENY (RSSI_MISMATCH)` → IVI stays `DOOR: LOCKED`.
  - `STAGE 2`: Synthetic owner approaches `15m → <10m Welcome Light → 1.0m Driver` → QNX issues one-time 3-second token (`ALLOW`) → unlock approved (`DOOR: UNLOCKED`), token immediately consumed → door auto-locks, engine starts, IVI switches to the digital cluster accelerating smoothly to ~60 km/h with realistic gear shifts.
- **Voiceover**:
  > "Let's test a simulated relay-risk scenario first. A synthetic UWB signal arrives at one meter, but its signal strength is suspiciously weak. QNX wakes immediately, rejects the request, and keeps the vehicle locked.
  > Now the legitimate owner approaches from fifteen meters. Under ten meters, the welcome light activates. At one meter, QNX validates the synthetic ranging input, issues a one-time three-second token, and approves a single unlock before consuming the token. Once inside, the doors lock, the engine starts, and the IVI switches into the driving cluster as we accelerate to sixty kilometers per hour."

### 4. Driving Protection: Blocked While Driving, Duplicate Seq & Speed Spoof (`1:00 – 1:35`)
- **Visual**: While cruising at ~60 km/h in Drive:
  1. Unlock request → QNX banner shows `DENY (UNSAFE_VEHICLE_STATE)` → IVI keeps `SAFE-LOCK`.
  2. Duplicate sequence number → QNX replies `DENY (DUP_SEQ)`.
  3. Sudden `210 km/h` speed spoof → QNX flags `SPOOF_ALERT`, IVI speedometer stays steady at ~60 km/h.
- **Voiceover**:
  > "While driving at sixty kilometers per hour, an unlock command is injected. QNX denies it immediately based on live vehicle state, keeping Safe-Lock engaged. Replaying the same sequence number is rejected by our forward sequence window — providing policy-level duplicate detection that pairs with cryptographic SecOC in production. Finally, a sudden two-hundred-ten kilometer-per-hour speed spoof is blocked cleanly without corrupting the instrument cluster."

### 5. Climax: Microkernel Driver Crash → Self-Healing Recovery (`1:35 – 2:20`)
- **Action**: Run **`sudo slay -9 can_rx_drv`** in Bottom-Right (or auto-triggered via `--ssh-fault`).
- **Visual**: Zoom/highlight Top-Right (`QNX POLICY ENGINE`): **Old PID → New PID**, separated **Spawn / Driver Ready / End-to-End RX** latencies, `/dev/can_guard` stays online with **zero reset** of accumulated frame and alert counters, and 20 msg/s CAN monitoring resumes seamlessly. *(Optional: if 600 ms Hang via `slay -s STOP` is verified and time allows, trigger once around `2:02`; otherwise keep Hang results in the closing benchmark slide & Devpost.)*
- **Voiceover**:
  > "Now for the core strength of the QNX microkernel. What if the CAN driver crashes catastrophically while driving? We forcibly kill it with `slay -9`. Watch the top-right panel: our high-priority supervisor detects the crash and spawns a fresh driver PID in milliseconds, reporting Spawn, Driver Ready, and End-to-End recovery latencies separately. Crucially, the `/dev/can_guard` resource manager never goes down, zero accumulated safety state or counters are lost, and live bus monitoring resumes seamlessly."

### 6. Benchmarks, Unit Tests & Codelab Wrap-Up (`2:20 – 2:40`)
- **Visual**: Show benchmark summary (Crash + 600 ms Hang), `make -C qnx test` (6 C99 test suites passing), GitHub Actions CI green badge, and `docs/CODELAB_RPI4_QNX8.md`.
- **Voiceover**:
  > "Every rule is verified by host-side C99 unit tests in GitHub Actions CI, alongside automated Crash and 600-millisecond Hang benchmarks. All source code, the Qt IVI, and a step-by-step Raspberry Pi 4B QNX 8.0 Codelab — including user-space USB serial bring-up with zero kernel rebuilds — are open-source on GitHub. Thanks for watching!"
