# QNX-CAN-Guard

**Self-Healing Vehicle CAN Safety Monitor on QNX OS 8.0 (Raspberry Pi 4B + Real CAN Bus)**

Built for **QNX Global Hackathon 2026**, this project demonstrates QNX 8.0 microkernel fault isolation, native `MsgSend`/`MsgReply` IPC, POSIX Resource Manager (`/dev/can_guard`), and millisecond-level driver self-healing over real physical CAN Bus hardware.

## Architecture

- **`can_rx_drv`** (QNX user-space driver): Reads SLCAN frames from MKS CANable V2.0 Pro S (`/dev/serusb1` via `devc-serusb`) and forwards parsed CAN frames to the safety core using native QNX `MsgSend()`.
- **`can_guard_resmgr`** (QNX Resource Manager): Mounts `/dev/can_guard`, enforces 4 real-time vehicle safety rules (Whitelist, Unsafe Door Unlock Prevention, Speed Spoofing Plausibility Check, CAN Flood/DoS Detection), and exposes live telemetry via standard POSIX `open()`/`read()`.
- **`ha_supervisor`** (High-Availability Supervisor): Supervises `can_rx_drv` at elevated priority, detects crashes (`slay -9 can_rx_drv`) immediately, respawns the driver in milliseconds, and reports recovery latency to `/dev/can_guard` with zero state loss.
- **`guard_cli`** (Live Dashboard): Reads `/dev/can_guard` to render a real-time ANSI dashboard.
- **`host/pc_ecu_sim.py`** (Linux Host ECU Simulator): Sends realistic 500 kbps CAN frames and on-demand attack injections over PCAN-USB FD (`SocketCAN can0`).

## Quick Build & Run

### 1. Cross-Compile on Linux Host (QNX SDP 8.0)

```bash
bash -c 'source /share/develop/dev-tools/qnx800/qnxsdp-env.sh && make -C qnx'
```

### 2. Deploy to Raspberry Pi 4B (QNX 8.0)

```bash
scp qnx/build/* qnx/run_guard.sh qnxuser@<PI4_IP>:~/qnx-can-guard/bin/
```

### 3. Run on Raspberry Pi 4B

```sh
~/qnx-can-guard/start_all.sh
~/qnx-can-guard/bin/run_guard.sh /dev/serusb1
```

In a second terminal on Pi 4B:

```sh
~/qnx-can-guard/bin/guard_cli
```

### 4. Run ECU Simulator on Linux Host (PCAN-USB FD)

```bash
sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0
python3 host/pc_ecu_sim.py
```

### 5. Trigger Microkernel Self-Healing Demo

```sh
sudo slay -9 can_rx_drv
```

Observe `can_rx_drv` respawning within milliseconds on `guard_cli` while `/dev/can_guard` preserves all counters and safety state.

## License

MIT License — see [LICENSE](LICENSE).
