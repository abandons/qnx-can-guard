# QNX-CAN-Guard

[![CI](https://github.com/abandons/qnx-can-guard/actions/workflows/ci.yml/badge.svg)](https://github.com/abandons/qnx-can-guard/actions/workflows/ci.yml)

> [English](README.md) | [繁體中文](README.zh-TW.md)

**Self-Healing Vehicle CAN Safety Policy & Arbitration Prototype on QNX OS 8.0 (Raspberry Pi 4B + Real Physical CAN Bus)**

Built for **QNX Global Hackathon 2026**, **QNX-CAN-Guard** demonstrates why a real-time microkernel matters for automotive safety: isolated user-space processes, native synchronous `MsgSend`/`MsgReply` IPC, a POSIX Resource Manager (`/dev/can_guard`), bidirectional CAN policy arbitration (`0x2xx` → `0x4xx`), and **millisecond-level automatic driver self-healing** (Crash + 600 ms Hang detection) over real 500 kbps physical CAN bus hardware.

![Physical CAN Bus Hardware Setup](docs/assets/hardware-setup-pcan-canable-rpi4.jpg)

---

## Documentation (Bilingual EN / 繁體中文)

- **Step-by-Step Codelab**: [English](docs/CODELAB_RPI4_QNX8.md) | [繁體中文](docs/CODELAB_RPI4_QNX8.zh-TW.md)
- **3-Minute Demo Script & Subtitles**: [English](docs/DEMO_SCRIPT.md) | [繁體中文](docs/DEMO_SCRIPT.zh-TW.md) | [English SRT Subtitles](docs/demo_subtitles.en.srt)
- **Devpost Submission Draft**: [English](docs/DEVPOST_SUBMISSION.md) | [繁體中文](docs/DEVPOST_SUBMISSION.zh-TW.md)
- **v2.0 CAN Protocol & Policy Spec**: [English](docs/PROTOCOL_SPEC_V2.md) | [繁體中文](docs/PROTOCOL_SPEC_V2.zh-TW.md)

---

## System Architecture (v2.0 Bidirectional Arbitration + Hang Supervision)

![QNX-CAN-Guard v2.0 Architecture](docs/assets/architecture-v2.svg)

### Vehicle IVI Cockpit (Standby → UWB Approach Radar → Driving Instrument Cluster)

![Qt IVI Three Modes](docs/assets/ivi-three-modes.png)

```mermaid
flowchart LR
    subgraph Host["Linux Host (Simulated Vehicle ECU & Actuator)"]
        SIM["host/pc_ecu_sim.py\nTelemetry, UWB Auth, Attacks & Door Actuator"]
        PCAN["PCAN-USB FD\n(SocketCAN can0)"]
        SIM <--> PCAN
    end

    PCAN <-->|"Physical CAN_H / CAN_L / GND\n500 kbps + Dual 120Ω\nCMD 0x1xx/0x2xx <-> RSP 0x4xx"| CANABLE

    subgraph RPi4["Raspberry Pi 4B (QNX OS 8.0)"]
        CANABLE["MKS CANable V2.0 Pro S\n(SLCAN /dev/serusb1)"]
        RX["can_rx_drv\nUser-Space SLCAN RX/TX\n200ms Heartbeat"]
        GUARD["can_guard_resmgr\nResource Manager\n/dev/can_guard\nPolicy Engine (v2.0)"]
        SUP["ha_supervisor\nElevated RT Priority\nCrash + 600ms Hang Recovery"]
        CLI["guard_cli\nLive ANSI Dashboard"]

        CANABLE <-->|"USB CDC-ACM"| RX
        RX <-->|"QNX MsgSend / MsgReply IPC"| GUARD
        SUP -.->|"SIGCHLD + Heartbeat Pipe / posix_spawn"| RX
        SUP -->|"3-Stage Latency IPC"| GUARD
        GUARD -->|"POSIX open/read /dev/can_guard"| CLI
    end
```

---

## Key Features & Verification Status

| Capability | Details & Verification |
| :--- | :--- |
| **Bidirectional Policy Arbitration (`0x200`/`0x210` → `0x400`/`0x410`)** | Synchronous `ALLOW`/`DENY` responses with formal `reason_code` (`0x00–0x09`) and per-ID `seq` replay protection |
| **Two-Stage Synthetic UWB Auth (`0x210` → `0x200`)** | Validates distance (`≤ 300 cm`), RSSI cross-check (`≤ 150 cm & ≥ -85 dBm`), and `auth_flag == 1`; issues **one-time 3.0 s TTL token** consumed on unlock |
| **Telemetry Freshness Fail-Safe (`0x100`)** | Denies `0x200 UNLOCK` (`REASON_TELEMETRY_STALE`) if `0x100` is missing or older than `1,000 ms`; `LOCK` remains unconditionally allowed |
| **Plausibility & Whitelist (`SPOOF_ALERT`, `UNKNOWN_ID`)** | Rejects `> 220 km/h`, invalid gear, or `> 25 km/h` jumps within 2 s; silently drops unknown IDs (no `0x4xx` reflection) |
| **Per-CAN-ID Rate Limiting (`FLOOD_ALERT`)** | 1 s sliding window per ID (`> 25/s` telemetry, `> 10/s` cmd/unknown) with `≤ 2/s` DENY reply throttle; auto-clears banner after 5 s quiet |
| **Microkernel Self-Healing (Crash + Hang)** | v1.0 real-hardware verified `slay -9` spawn recovery in **`1.08 ms`** / **`1.17 ms`** across `4,000+` frames with zero state loss; v2.0 adds **600 ms Hang detection** (`slay -s STOP`) and 3-stage latency (`Spawn` / `Ready` / `E2E RX`) |
| **Host-Side Unit Tests (`make -C qnx test`)** | 6 test suites compiled with `-std=c99 -Wall -Wextra -Werror` covering every v2.0 rule, TTL, seq wrap-around, rate-limit throttle, and self-healing retention |

---

## Quick Build, Test & Run

### 1. Run Host-Side Unit Tests (macOS / Linux)

```bash
make -C qnx test
```

### 2. Cross-Compile on Linux Host (QNX SDP 8.0)

```bash
bash -c 'source /share/develop/dev-tools/qnx800/qnxsdp-env.sh && make -C qnx'
```

### 3. Deploy to Raspberry Pi 4B (QNX 8.0)

```bash
scp qnx/build/can_guard_resmgr qnx/build/can_rx_drv qnx/build/ha_supervisor qnx/build/guard_cli \
    qnx/run_guard.sh qnx/bench_self_heal.sh qnxuser@<PI4_IP>:~/qnx-can-guard/bin/
```

### 4. Start on Raspberry Pi 4B

```sh
~/qnx-can-guard/start_all.sh
~/qnx-can-guard/bin/run_guard.sh /dev/serusb1
```

In a second Pi 4B terminal, open the live dashboard:

```sh
~/qnx-can-guard/bin/guard_cli
```

### 5. Start ECU Simulator & Optional Qt IVI Cockpit on Linux Host (PCAN-USB FD)

```bash
sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0
python3 host/pc_ecu_sim.py              # Press [d] for fixed ~55s Auto Demo
python3 host/ivi_dashboard.py           # Optional Qt IVI (Approach Radar -> Driving Cluster)
```

### 6. Trigger Self-Healing & Automated Benchmark (QNX Pi 4B)

```sh
# Single Crash test
sudo slay -9 can_rx_drv

# Single Hang (freeze) test
sudo slay -s STOP can_rx_drv

# Automated 10x Crash + 3x Hang Min/Median/Max benchmark
~/qnx-can-guard/bin/bench_self_heal.sh 10 3
```

---

## License

MIT License — see [LICENSE](LICENSE).
