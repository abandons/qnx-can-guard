# QNX-CAN-Guard

> [English](README.md) | [繁體中文](README.zh-TW.md)

**Self-Healing Vehicle CAN Safety Monitor on QNX OS 8.0 (Raspberry Pi 4B + Real Physical CAN Bus)**

Built for **QNX Global Hackathon 2026**, **QNX-CAN-Guard** demonstrates why a real-time microkernel matters for automotive safety: isolated user-space processes, native `MsgSend`/`MsgReply` IPC, a POSIX Resource Manager (`/dev/can_guard`), and **~1.1 ms automatic driver self-healing** over real 500 kbps physical CAN bus hardware.

![Physical CAN Bus Hardware Setup](docs/assets/hardware-setup-pcan-canable-rpi4.jpg)

---

## Documentation (Bilingual EN / 繁體中文)

- **Step-by-Step Codelab**: [English](docs/CODELAB_RPI4_QNX8.md) | [繁體中文](docs/CODELAB_RPI4_QNX8.zh-TW.md)
- **3-Minute Demo Script**: [English](docs/DEMO_SCRIPT.md) | [繁體中文](docs/DEMO_SCRIPT.zh-TW.md)
- **Devpost Submission Draft**: [English](docs/DEVPOST_SUBMISSION.md) | [繁體中文](docs/DEVPOST_SUBMISSION.zh-TW.md)
- **v2.0 CAN Protocol & Policy Spec**: [English](docs/PROTOCOL_SPEC_V2.md) | [繁體中文](docs/PROTOCOL_SPEC_V2.zh-TW.md)

---

## System Architecture

```mermaid
flowchart LR
    subgraph Host["Linux Host (Simulated Vehicle ECU)"]
        SIM["host/pc_ecu_sim.py\nNormal Driving & Attack Injector"]
        PCAN["PCAN-USB FD\n(SocketCAN can0)"]
        SIM --> PCAN
    end

    PCAN -->|"Physical CAN_H / CAN_L / GND\n500 kbps + Dual 120Ω"| CANABLE

    subgraph RPi4["Raspberry Pi 4B (QNX OS 8.0)"]
        CANABLE["MKS CANable V2.0 Pro S\n(SLCAN /dev/serusb1)"]
        RX["can_rx_drv\nUser-Space SLCAN Driver"]
        GUARD["can_guard_resmgr\nResource Manager\n/dev/can_guard"]
        SUP["ha_supervisor\nElevated RT Priority\n~1 ms Self-Healing"]
        CLI["guard_cli\nLive ANSI Dashboard"]

        CANABLE -->|"USB CDC-ACM"| RX
        RX -->|"QNX MsgSend IPC"| GUARD
        SUP -.->|"waitpid / posix_spawn"| RX
        SUP -->|"Recovery Telemetry IPC"| GUARD
        GUARD -->|"POSIX open/read /dev/can_guard"| CLI
    end
```

---

## Key Features & Verified Real-Hardware Results

| Capability | Verification on Raspberry Pi 4B (QNX OS 8.0) |
| :--- | :--- |
| **Whitelist Enforcement (`UNKNOWN_ID`)** | Blocks unauthorized CAN IDs (e.g. `0x666`) immediately |
| **Unsafe Door Unlock (`SAFE_LOCK`)** | Blocks `0x200` unlock while driving (`Gear != P` or `Speed >= 5 km/h`) |
| **Speed Plausibility (`SPOOF_ALERT`)** | Rejects sudden jumps `> 25 km/h` (e.g. `58.5 -> 210.0 km/h`) without corrupting telemetry |
| **CAN Flood / DoS (`FLOOD_ALERT`)** | Sliding 1-second window detects `> 50 msg/s` bursts; auto-clears banner after 5s quiet |
| **Microkernel Self-Healing** | `sudo slay -9 can_rx_drv` recovered in **`1.08 ms`** (#1) and **`1.17 ms`** (#2) with **zero state loss** across `4,000+` frames |

---

## Quick Build & Run

### 1. Cross-Compile on Linux Host (QNX SDP 8.0)

```bash
bash -c 'source /share/develop/dev-tools/qnx800/qnxsdp-env.sh && make -C qnx'
```

### 2. Deploy to Raspberry Pi 4B (QNX 8.0)

```bash
scp qnx/build/* qnx/run_guard.sh qnxuser@<PI4_IP>:~/qnx-can-guard/bin/
```

### 3. Start on Raspberry Pi 4B

```sh
~/qnx-can-guard/start_all.sh
~/qnx-can-guard/bin/run_guard.sh /dev/serusb1
```

In a second Pi 4B terminal, open the live dashboard:

```sh
~/qnx-can-guard/bin/guard_cli
```

### 4. Start ECU Simulator on Linux Host (PCAN-USB FD)

```bash
sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0
python3 host/pc_ecu_sim.py
```

### 5. Trigger Microkernel Self-Healing

```sh
sudo slay -9 can_rx_drv
```

---

## License

MIT License — see [LICENSE](LICENSE).
