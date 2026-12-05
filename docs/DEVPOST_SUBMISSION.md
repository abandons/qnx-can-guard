# Devpost Submission Draft — QNX-CAN-Guard (v2.0)

> Ready-to-paste draft for the **QNX Global Hackathon 2026** Devpost submission form. After running `bench_self_heal.sh 10 3` on Pi 4B, replace the `[TODO]` benchmark placeholders and attach your YouTube link.

---

## Project Name
**QNX-CAN-Guard**

## Tagline (Elevator Pitch)
Self-healing vehicle CAN safety policy & bidirectional arbitration prototype on QNX OS 8.0 (Raspberry Pi 4B + physical CAN bus) with `/dev/can_guard` Resource Manager, two-stage UWB policy tokens, and Crash + 600 ms Hang recovery.

## Target Categories & Special Prizes
- **Primary Track**: Automotive and Mobility
- **Special Prizes**: Best Use of QNX-specific Technologies & Best Codelab or Tutorial

---

## Inspiration
In modern automotive architectures, Electronic Control Units (ECUs) rely heavily on the Controller Area Network (CAN) bus for safety-critical telemetry and control. However, legacy CAN lacks native authentication, leaving vehicles vulnerable to injected commands, replay attacks, spoofed sensor values, and bus-flooding anomalies. Equally critical is **software fault containment**: if a low-level CAN driver crashes or silently hangs under malformed traffic, a monolithic architecture risks taking down the entire safety pipeline along with it.

We built **QNX-CAN-Guard** to demonstrate how **QNX OS 8.0** addresses both challenges on real physical CAN hardware: isolating untrusted bus I/O into a user-space driver, running a deterministic safety policy & arbitration engine inside a POSIX Resource Manager (`/dev/can_guard`), and supervising driver health for both crash and hang self-healing.

## What It Does
Running on an isolated physical **500 kbps Classic CAN 2.0A** bench (**Linux Host with PCAN-USB FD in Classic CAN mode** ↔ **Twisted Pair + Dual 120 Ω Termination** ↔ **MKS CANable V2.0 Pro S on Raspberry Pi 4B running QNX OS 8.0**), QNX-CAN-Guard operates as a **Bidirectional CAN Safety Policy & Arbitration Prototype** *(plaintext `seq` and synthetic UWB fields demonstrate policy arbitration and duplicate/out-of-order detection without claiming cryptographic authentication or dual-bus physical inline blocking)*:

1. **Bidirectional CAN Policy Arbitration (`0x200`/`0x210` → `0x400`/`0x410`)**:
   - Evaluates commands synchronously and transmits `ALLOW`/`DENY` decisions with formal `reason_code` enums (`0x00–0x09`) back onto the physical CAN bus. The host-side simulated door actuator and Qt IVI unlock **only** upon receiving `0x400 ALLOW`.
   - Enforces **per-CAN-ID 8-bit forward-window sequence checking (`1 <= delta <= 127`)** with natural `0xFF → 0x00` wrap-around to reject duplicate or stale/out-of-order requests (`REASON_DUP_SEQ`).
2. **Two-Stage Synthetic UWB Authorization & Telemetry Fail-Safe**:
   - `0x210` (Synthetic UWB Ranging Policy Input) checks distance (`≤ 300 cm`), near-range RSSI consistency (`≤ 150 cm & ≥ -85 dBm`), and `auth_flag == 1`, issuing a **one-time 3.0 s TTL token** that is immediately consumed upon `0x200 UNLOCK`.
   - Enforces a **1,000 ms telemetry freshness Fail-Safe**: if `0x100` (Speed/Gear) is missing or stale, all `UNLOCK` requests are denied (`REASON_TELEMETRY_STALE`), while `LOCK` remains unconditionally allowed.
3. **Plausibility, Whitelist & Per-ID Rate Limiting**:
   - Rejects out-of-range speed (`> 220 km/h`), invalid gear, or sudden jumps (`> 25 km/h` within 2 s) as `SPOOF_ALERT`.
   - Silently drops unknown IDs (`UNKNOWN_ID`, no `0x4xx` reflection to prevent amplification).
   - Tracks 1-second sliding windows per CAN ID (`> 25/s` telemetry, `> 10/s` command/unknown) with `≤ 2/s` DENY reply throttling and automatic 5-second recovery to `NORMAL`.
4. **Microkernel Self-Healing for Both Crash & Hang (`ha_supervisor`)**:
   - Combines `SIGCHLD` self-pipe notification (for ~1 ms crash respawn) with a `200 ms` driver heartbeat pipe (`600 ms` hang timeout via `sudo slay -s STOP can_rx_drv`).
   - Measures **3-stage recovery latency** via `CLOCK_MONOTONIC` (`Spawn Call`, `Driver Ready`, and `End-to-End RX Recovery`) while `/dev/can_guard` remains online with **zero state or counter loss**.

## How We Built It
- **Cross-Compilation & Host Unit Testing**: QNX SDP 8.0 (`qcc -Vgcc_ntoaarch64le`) on Linux targeting the official RPi 4B QNX 8.0 Quick Start Image, plus a decoupled pure-C99 policy module (`qnx/common/guard_policy.c`) verified with `-Wall -Wextra -Werror` host-side unit tests (`make -C qnx test`).
- **User-Space USB Driver Bring-Up**: Copied QNX's prebuilt `aarch64le/sbin/devc-serusb` directly from SDP 8.0 and launched it in user space (`vid=0x16d0,did=0x117e,module=cdcm`) to expose `/dev/serusb1` without rebuilding a kernel.
- **Isolated Multi-Process Design**:
  - `can_rx_drv`: `poll()`-driven SLCAN RX/TX driver with `200 ms` heartbeat, `MSG_DRV_READY` notification, and synchronous `MsgSend`/`MsgReply` round-trip to `/dev/can_guard`.
  - `can_guard_resmgr`: POSIX Resource Manager (`dispatch_create`, `resmgr_attach`, `message_attach`) exposing live snapshots at `/dev/can_guard`.
  - `ha_supervisor`: Elevated real-time priority supervisor (`sched_setscheduler`, `posix_spawn`, `SIGCHLD` + heartbeat pipe) with automated benchmark script (`qnx/bench_self_heal.sh`).
  - `guard_cli` & `host/pc_ecu_sim.py`: 5 Hz ANSI dashboard and interactive Linux SocketCAN ECU/actuator simulator.

## Challenges We Ran Into
1. **Missing `devc-serusb` in the Quick Start Image**: Solved by deploying `devc-serusb` as a standalone user-space binary directly from SDP 8.0—a textbook showcase of QNX's microkernel architecture.
2. **Wi-Fi Config Path on QNX 8.0 RPi 4**: Found via `sudo pidin ar` that `wpa_supplicant` reads `/data/var/etc/settings/wpa_supplicant.conf` rather than `/boot/`.
3. **Resource Manager `io_read()` Safety**: Cast `RESMGR_OCB_T *` to `iofunc_ocb_t *` and replied via `MsgReply()` + `_RESMGR_NOREPLY` instead of pointing `SETIOV` at stack-local buffers.
4. **Zero-Latency Crash Detection Alongside Hang Detection**: Used a non-blocking `SIGCHLD` self-pipe multiplexed with the heartbeat pipe in `poll()`, preserving ~1 ms crash spawn latency while cleanly catching `SIGSTOP` hangs at 600 ms.

## Accomplishments That We're Proud Of
- **100% Real Physical Classic CAN 2.0A Verification**: End-to-end 500 kbps communication between PCAN-USB (Classic CAN mode) and QNX 8.0 on Raspberry Pi 4B over `4,000+` frames at `20 msg/s`.
- **Transparent Self-Healing Benchmarks**:
  - **v1.0 Pi 4B verified** (`sudo slay -9 can_rx_drv`, 2 samples): `1.08 ms` and `1.17 ms` `posix_spawn` call latency with zero state reset in `/dev/can_guard`.
  - **v2.0 Pi 4B benchmark (`bench_self_heal.sh 10 3`)**: `[TODO: paste Min/Median/Max for Crash Spawn/Ready/E2E RX & Hang Detect/Spawn/Ready/E2E RX after Pi 4B run]`.
- **Complete Engineering Package**: Open-source C/Python codebase, 6 C99 host-side unit test suites (`make -C qnx test`) + GitHub Actions CI, Qt IVI digital cockpit, formal v2.0 protocol spec, and step-by-step RPi 4B QNX 8.0 Codelab (`docs/CODELAB_RPI4_QNX8.md`).

## What We Learned
- How cleanly QNX's microkernel decouples user-space drivers, synchronous IPC, and POSIX device interfaces—making both crash and hang fault containment straightforward without kernel rebuilds.
- The value of transparent engineering boundaries: clearly distinguishing a single-bus policy arbitration prototype from a dual-bus inline hardware gateway, and separating `Spawn`, `Driver Ready`, and `End-to-End RX` recovery latencies.

## What's Next for QNX-CAN-Guard
- **Dual-Bus Inline Hardware Gateway**: Add a second isolated CAN interface on Pi 4B to physically filter frames before forwarding between external and internal vehicle networks.
- **Cryptographic SecOC (AES-CMAC)**: Upgrade sequence numbers with hardware-backed MAC verification aligned with AUTOSAR SecOC.
- **Real UWB Hardware Integration**: Connect a physical IEEE 802.15.4z UWB ranging module (e.g., NXP NCJ29D6) to feed live STS ranging telemetry into `0x210`.
