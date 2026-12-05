# 3-Minute Demo Video Script — QNX-CAN-Guard

> [English](DEMO_SCRIPT.md) | [繁體中文對照版](DEMO_SCRIPT.zh-TW.md)
>
> **Target length**: `2:35 – 2:50` (strictly under the 3:00 Devpost limit)
> **Recording layout**: Split-screen terminal (Left: `venus` Linux Host running `pc_ecu_sim.py` / Pi 4B kill terminal; Right: Pi 4B QNX 8.0 running `guard_cli`) + picture-in-picture or opening shot of the physical CAN Bus bench.

---

## Pre-Recording Checklist

1. `venus`: `can0` is UP at 500 kbps (`sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0`).
2. Pi 4B (QNX 8.0): `~/qnx-can-guard/start_all.sh` executed (`/dev/serusb1` ready).
3. Pi 4B (QNX 8.0): `~/qnx-can-guard/bin/run_guard.sh /dev/serusb1` running in background.
4. Pi 4B (QNX 8.0): `~/qnx-can-guard/bin/guard_cli` open in the main right-hand pane.
5. `venus`: `python3 ~/develop/code/qnx-can-guard/host/pc_ecu_sim.py` open in the top-left pane.
6. Pi 4B (QNX 8.0): A spare SSH pane in the bottom-left with `sudo slay -9 can_rx_drv` pre-typed (do not press Enter yet).

---

## Shot-by-Shot Timeline & Narration

### Scene 1 — Hook & Physical Hardware Setup (`0:00 – 0:25`)
- **Visual**: Show physical bench photo/clip (`venus` PCAN-USB FD → twisted pair CAN_H/CAN_L/GND with dual 120Ω termination → MKS CANable V2.0 Pro S → Raspberry Pi 4B running QNX OS 8.0), then cut to the Architecture diagram.
- **Narration**:
  > "Modern vehicles rely on CAN bus for critical control, yet a single compromised ECU or crashed driver can jeopardize safety. Hi, I'm Jeffrey, and this is **QNX-CAN-Guard** — a self-healing vehicle CAN safety monitor running on **QNX OS 8.0** on a Raspberry Pi 4B with real physical CAN bus hardware."

### Scene 2 — QNX Microkernel Architecture (`0:25 – 0:50`)
- **Visual**: Brief diagram overlay highlighting the 3 isolated user-space processes: `can_rx_drv` → (`MsgSend` IPC) → `can_guard_resmgr` (`/dev/can_guard`) ← `ha_supervisor` (elevated real-time priority).
- **Narration**:
  > "Instead of putting everything into a monolithic kernel, QNX-CAN-Guard splits the system into isolated user-space processes: `can_rx_drv` parses SLCAN frames from `/dev/serusb1` and forwards them via native QNX `MsgSend` IPC to `can_guard_resmgr` — a POSIX Resource Manager mounted at `/dev/can_guard`. Meanwhile, a high-priority `ha_supervisor` watches the driver for faults."

### Scene 3 — Normal Driving Baseline (`0:50 – 1:10`)
- **Visual**: Split terminal. `pc_ecu_sim.py` streams 500 kbps CAN frames at 20 msg/s (`0x100` Speed/Gear, `0x101` RPM/Brake). `guard_cli` displays green `NORMAL`, `~60 km/h`, `Gear D`, `2200 RPM`, `Door: LOCKED`, and live `Active PID`.
- **Narration**:
  > "Here is the live system over a 500 kbps physical CAN bus. Our Linux host simulates normal highway driving at 60 km/h in Drive. On the right, `guard_cli` simply opens and reads `/dev/can_guard` via standard POSIX calls, showing a steady 20 messages per second and green `NORMAL` status."

### Scene 4 — Real-Time Intrusion & Safety Enforcement (`1:10 – 1:55`)
- **Actions** (wait ~3–4 seconds between attacks so the viewer sees the red alert banner and event log):
  1. Press `3` (`Send Door UNLOCK`): Highlight `SAFE_LOCK` — `BLOCKED UNSAFE UNLOCK: Gear=D Speed=58.5 km/h -> SAFE_LOCK`, Door stays `LOCKED`.
  2. Press `5` (`Speed Spoofing`): Highlight `SPOOF_ALERT` — `BLOCKED SPOOF: jump 58.5 -> 210.0 km/h`, displayed speed stays uncorrupted.
  3. Press `6` (`Unknown CAN ID 0x666`): Highlight `UNKNOWN_ID` — blocked by whitelist.
  4. Press `7` (`CAN Flood / DoS`): Highlight `FLOOD_ALERT` — rate spikes past 50 msg/s, then auto-recovers back to green `NORMAL` after 5 quiet seconds while preserving alert counters.
- **Narration**:
  > "Now let's inject four real-world CAN attacks. First, sending a door-unlock command while driving at 60 km/h — instantly blocked as `SAFE_LOCK`. Second, a speed spoofing jump to 210 km/h — rejected by our plausibility check without corrupting the dashboard. Third, an unauthorized CAN ID `0x666` — blocked by the whitelist. Fourth, a CAN flood burst — caught immediately above 50 messages per second, and once the bus calms down, the status banner cleanly returns to `NORMAL` while preserving full audit counts."

### Scene 5 — Microkernel Self-Healing Demo (`1:55 – 2:30`)
- **Action**: In the bottom-left Pi 4B terminal, run `sudo slay -9 can_rx_drv` (twice if desired!).
- **Visual**: Zoom into the `[Microkernel Self-Healing]` panel on `guard_cli`:
  - `Driver Restarts` increments (`0 -> 1 -> 2`)
  - `Active PID` changes immediately
  - `Last Recovery: ~1.08 ms`
  - `Total Frames` keeps counting with **zero state loss** and **no crash** of `/dev/can_guard`!
- **Narration**:
  > "Now for the true power of the QNX microkernel. What happens if our CAN driver crashes catastrophically? Let's forcibly kill it with `sudo slay -9 can_rx_drv`. Watch the right panel: `ha_supervisor` detects the fault and respawns a fresh driver PID in **just 1.1 milliseconds**! Notice that `/dev/can_guard` never went down, zero safety state or frame counters were lost, and 20 messages per second resumed seamlessly."

### Scene 6 — Wrap-Up & Codelab Callout (`2:30 – 2:45`)
- **Visual**: Show GitHub repo structure + `docs/CODELAB_RPI4_QNX8.md` quick preview.
- **Narration**:
  > "All source code, Makefile, and a complete step-by-step Raspberry Pi 4B QNX 8.0 Codelab — including how we loaded `devc-serusb` in user space without rebuilding the kernel — are open-source in our GitHub repository. Thanks for watching!"
