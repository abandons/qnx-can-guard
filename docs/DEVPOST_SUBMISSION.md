# Devpost Submission Draft — QNX-CAN-Guard

> [English](DEVPOST_SUBMISSION.md) | [繁體中文對照版](DEVPOST_SUBMISSION.zh-TW.md)
>
> Ready-to-paste draft for the **QNX Global Hackathon 2026** Devpost submission form. Update the final benchmark numbers and YouTube link once v2.0 testing and video recording are complete.

---

## Project Name
**QNX-CAN-Guard**

## Tagline (Elevator Pitch)
Self-healing vehicle CAN safety policy & arbitration prototype on QNX OS 8.0 (Raspberry Pi 4B + physical CAN bus) with microkernel process isolation, `/dev/can_guard` Resource Manager, and ~1.1 ms driver spawn recovery.

## Target Categories & Special Prizes
- **Primary Track**: Automotive and Mobility
- **Special Prizes**: Best Use of QNX-specific Technologies & Best Codelab or Tutorial

---

## Inspiration
In modern automotive architectures, Electronic Control Units (ECUs) rely heavily on the Controller Area Network (CAN) bus for safety-critical telemetry and control. However, legacy CAN lacks native authentication, leaving vehicles vulnerable to injected commands, spoofed sensor values, and bus-flooding anomalies. Equally critical is **software fault containment**: if a low-level CAN driver crashes or hangs under malformed traffic, a monolithic architecture risks taking down the safety monitoring pipeline along with it.

We built **QNX-CAN-Guard** to demonstrate how **QNX OS 8.0** addresses both challenges on real physical CAN hardware: isolating untrusted bus I/O into a user-space driver, running a deterministic safety policy engine inside a POSIX Resource Manager (`/dev/can_guard`), and supervising driver health for millisecond-level self-healing.

## What It Does
Running on an isolated physical 500 kbps CAN bench (**Linux Host with PCAN-USB FD** ↔ **Twisted Pair + Dual 120 Ω Termination** ↔ **MKS CANable V2.0 Pro S on Raspberry Pi 4B running QNX OS 8.0**), QNX-CAN-Guard operates as a **CAN Safety Policy Engine & Arbitration Prototype**:

1. **Real-Time Vehicle Telemetry & Safety Policy Enforcement**:
   - **Whitelist Enforcement (`UNKNOWN_ID`)**: Drops unauthorized CAN IDs (e.g., `0x666`).
   - **Unsafe Door Unlock Prevention (`SAFE_LOCK`)**: Denies door unlock requests (`0x200`) while driving (`Gear != P` or `Speed >= 5.0 km/h`).
   - **Speed Plausibility Check (`SPOOF_ALERT`)**: Rejects physically impossible speed jumps (`> 25.0 km/h` per step, e.g., `58.5 -> 210.0 km/h`) without corrupting telemetry.
   - **Bus Rate Anomaly Detection (`FLOOD_ALERT`)**: Sliding 1-second window detects abnormal bursts (`> 50 msg/s` in v1.0; per-CAN-ID thresholds in v2.0) and auto-recovers the status banner after 5 quiet seconds while preserving full audit counts.
2. **POSIX Resource Manager Interface (`/dev/can_guard`)**:
   - Any external tool or dashboard (`guard_cli`, or simply `cat /dev/can_guard`) inspects real-time vehicle state, security events, and high-availability metrics via standard POSIX `open()`/`read()`.
3. **Microkernel Self-Healing (`ha_supervisor`)**:
   - Runs at elevated real-time priority to supervise `can_rx_drv`. When the driver is forcibly terminated (`sudo slay -9 can_rx_drv`), `ha_supervisor` detects the crash and spawns a fresh driver instance in **~1.1 ms** (measured via `CLOCK_MONOTONIC`: `1.08 ms` and `1.17 ms` in v1.0 verification). Throughout driver restarts, `can_guard_resmgr` never crashes and retains all accumulated frame counts, alert counters, and audit history.

## How We Built It
- **Cross-Compilation**: QNX SDP 8.0 (`qcc -Vgcc_ntoaarch64le`) on an x86_64 Linux Mint host, targeting the official QNX 8.0 Quick Start Image for Raspberry Pi 4B.
- **User-Space USB Driver Bring-Up**: Instead of rebuilding a kernel for the MKS CANable (USB CDC-ACM), we copied QNX's prebuilt `aarch64le/sbin/devc-serusb` binary directly from SDP 8.0 and launched it in user space targeting `vid=0x16d0,did=0x117e,module=cdcm`, instantly exposing `/dev/serusb1`.
- **Isolated Multi-Process Architecture**:
  - `can_rx_drv`: Configures `/dev/serusb1` (raw mode, 500 kbps SLCAN), parses frames, and forwards them via native QNX **`MsgSend()`** directly to `/dev/can_guard`.
  - `can_guard_resmgr`: Built with `dispatch_create()`, `resmgr_attach()`, and `message_attach()`, handling both POSIX `io_read()` and custom QNX IPC messages in a single clean server.
  - `ha_supervisor`: Uses `sched_setscheduler()`, `posix_spawn()`, and `CLOCK_MONOTONIC` to detect faults and report recovery metrics back to `/dev/can_guard`.
  - `guard_cli`: 5 Hz ANSI dashboard reading `/dev/can_guard`.
  - `host/pc_ecu_sim.py`: Interactive Linux `python-can` (SocketCAN `can0`) ECU simulator and attack injector.

## Challenges We Ran Into
1. **Missing `devc-serusb` in the Quick Start Image**: The QNX USB stack detected the CANable adapter (`0x16d0:0x117e`), but no `/dev/serusb*` node appeared. Discovering that we could deploy `devc-serusb` as a standalone user-space binary directly from SDP 8.0 turned into our favorite demonstration of QNX's microkernel design.
2. **Wi-Fi Configuration Path on QNX 8.0 RPi 4**: Editing `/boot/wpa_supplicant.conf` had no effect until we inspected running processes with `sudo pidin ar` and found `wpa_supplicant` actually reads `/data/var/etc/settings/wpa_supplicant.conf`.
3. **Resource Manager `io_read()` Pitfalls**: Correctly typing `RESMGR_OCB_T` to `iofunc_ocb_t *` and replying via `MsgReply()` + `_RESMGR_NOREPLY` instead of pointing `SETIOV` at a stack-local buffer.
4. **Shell Compatibility**: `qnxsdp-env.sh` requires Bash semantics rather than `zsh`, which we documented clearly in our Codelab so other developers avoid the same snag.

## Accomplishments That We're Proud Of
- **100% Real Physical CAN Bus Verification**: End-to-end 500 kbps communication between PCAN-USB FD and QNX 8.0 on Raspberry Pi 4B over `4,000+` frames at a steady `20 msg/s`.
- **Sub-2ms Driver Spawn Recovery**: Verified live `sudo slay -9 can_rx_drv` fault injection recovering in `1.08 ms` and `1.17 ms` while `/dev/can_guard` remained uninterrupted with zero reset of accumulated counters.
- **Bilingual Step-by-Step Codelab**: Published complete English and Traditional Chinese Codelabs (`docs/CODELAB_RPI4_QNX8.md`) capturing every real bring-up pitfall and fix.

## What We Learned
- How cleanly QNX's microkernel separates driver bring-up, IPC, and POSIX device presentation—enabling rapid fault isolation and recovery without kernel rebuilds.
- The importance of precise engineering boundaries: clearly distinguishing a single-bus safety policy & arbitration prototype from a dual-bus inline hardware gateway, and measuring both spawn call latency and end-to-end RX recovery transparently.

## What's Next for QNX-CAN-Guard (v2.0 Roadmap)
- **Bidirectional CAN Arbitration (`0x2xx` CMD → `0x4xx` RSP)** with per-ID transaction sequence numbers (`seq`), formal `reason_code` enums, and telemetry freshness fail-safe (`1,000 ms` timeout).
- **Synthetic UWB Ranging Policy Simulation (`0x210` → `0x410`)** with one-time 3-second TTL authorization tokens to demonstrate relay-risk policy checks.
- **Hang Detection (`sudo slay -s STOP can_rx_drv`)** via driver heartbeat progress monitoring and a 10+ run `Min / Median / Max` latency benchmark.
- **Dual-Bus Hardware Extension**: Adding a second isolated CAN interface to evolve from a single-bus arbitration prototype into an inline physical Security Gateway.
