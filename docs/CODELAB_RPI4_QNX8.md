# Codelab: Build a Self-Healing CAN Safety Guard on Raspberry Pi 4B with QNX OS 8.0

> **Level**: Intermediate Embedded / Automotive Software
> **Estimated Time**: 60–90 minutes
> **What You Will Learn**:
> 1. Install QNX SDP 8.0 & flash the Raspberry Pi 4B Quick Start Image on Linux.
> 2. Dynamically load a QNX user-space USB serial driver (`devc-serusb`) **without rebuilding the kernel**.
> 3. Wire and verify a real 500 kbps physical CAN bus (`PCAN-USB FD` ↔ `MKS CANable V2.0 Pro S`).
> 4. Design a fault-isolated QNX microkernel app using **Resource Manager (`/dev/can_guard`)**, **native `MsgSend()` IPC**, and **automatic driver self-healing** (`1.08–1.17 ms` `posix_spawn` call latency in v1.0, plus 3-stage E2E tracking in v2.0).

---

## 1. Hardware & Host Requirements

- **Target Board**: Raspberry Pi 4 Model B + microSD card (≥ 32 GB) + 5V/3A power supply
- **Target CAN Adapter**: MKS CANable V2.0 Pro S (SLCAN / USB CDC-ACM firmware, `VID:PID = 0x16d0:0x117e`)
- **Host Machine**: x86_64 Linux (tested on Linux Mint 22.3 / Ubuntu 24.04) with `QNX SDP 8.0`
- **Host CAN Adapter**: PCAN-USB FD operating in **Classic CAN 2.0A (500 kbps)** mode (or any Linux SocketCAN adapter)
- **Physical Bus**: Twisted pair (`CAN_H`, `CAN_L`) + `GND` + **120 Ω termination enabled at both ends**

![Physical CAN Bus Hardware Bench](assets/hardware-setup-pcan-canable-rpi4.jpg)

| Signal | PCAN DB9 Pin | MKS CANable Terminal |
| :--- | :---: | :---: |
| **CAN_H** | Pin 7 | `CANH` |
| **CAN_L** | Pin 2 | `CANL` |
| **GND** | Pin 3 | `GND` |

---

## 2. Install QNX SDP 8.0 & Flash Raspberry Pi 4B

1. Sign in to [myQNX](https://www.qnx.com/) and ensure your **QNX SDP 8.0 Non-Commercial** license is accepted/deployed.
2. Install **QNX Software Center (QSC)** on your x86_64 Linux host, then install:
   - `QNX Software Development Platform 8.0` (`com.qnx.qnx800`)
   - `Quick Start Target Image for Raspberry Pi 4` (`com.qnx.qnx800.quickstart.rpi4`)
3. Flash the extracted `.img` to your microSD card with Raspberry Pi Imager (**Use Custom**, do *not* apply Linux OS customisation) or `dd`.

> **Pitfall #1 — `zsh` vs `bash` for `qnxsdp-env.sh`**:
> QNX's environment script relies on Bash semantics. If your default shell is `zsh`, wrap build commands in `bash -c 'source .../qnxsdp-env.sh && ...'`.

---

## 3. Boot QNX 8.0 & Enable Networking

Boot the Pi 4B and verify SSH access (`qnxuser@<PI4_IP>`):

```bash
ssh qnxuser@<PI4_IP> uname -a
```

**Expected Output**:

```text
QNX qnxpi 8.0.0 2024/08/21-15:12:40EDT RaspberryPi4B aarch64le
```

> **Pitfall #2 — Where QNX 8.0 Actually Reads `wpa_supplicant.conf`**:
> On the RPi 4 Quick Start Image, `wpa_supplicant` reads `/data/var/etc/settings/wpa_supplicant.conf` (not `/boot/wpa_supplicant.conf`).
> You can confirm this live via `sudo pidin ar | grep wpa`. After copying your Wi-Fi config to `/data/var/etc/settings/wpa_supplicant.conf` and rebooting (`sudo shutdown`), `ifconfig bcm0` will show `status: associated`.

---

## 4. Load `devc-serusb` in User Space (No Kernel Rebuild!)

Plug the MKS CANable V2.0 Pro S into the Pi 4B USB port and check:

```sh
usb | grep -iE "CANable|16d0|117e"
ls -l /dev/ser*
```

**Expected Output (before loading `devc-serusb`)**:

```text
    Vendor              : 0x16d0 (MCS)
    Product             : 0x117e (CANable gs_usb / slcan)
crw-rw-rw-  1 root root  4, 1 ... /dev/ser1
```

> **Pitfall #3 — `devc-serusb` Is Not Bundled in the Quick Start Image**:
> The QNX USB stack detects `0x16d0:0x117e`, but `/dev/serusb1` does not appear because `devc-serusb` is omitted from the minimal Quick Start Image.
> **The QNX Microkernel Advantage**: Unlike Linux where you might rebuild a kernel module, on QNX `devc-serusb` is just a regular user-space binary! Copy it directly from your Linux host's SDP 8.0 target tree:

On your Linux host (adjust `~/qnx800/qnxsdp-env.sh` if installed at a custom path):

```bash
ssh qnxuser@<PI4_IP> 'mkdir -p ~/qnx-can-guard/bin'
bash -c 'source ~/qnx800/qnxsdp-env.sh && scp "$QNX_TARGET/aarch64le/sbin/devc-serusb" qnxuser@<PI4_IP>:~/qnx-can-guard/bin/'
```

On Raspberry Pi 4B (QNX 8.0), start the driver targeting the CANable `VID:PID` with the CDC-ACM module:

```sh
sudo ~/qnx-can-guard/bin/devc-serusb -d vid=0x16d0,did=0x117e,module=cdcm -e -F -S
ls -l /dev/serusb*
```

**Expected Output**:

```text
crw-rw-rw-  1 root root 11, 1 ... /dev/serusb1
```

---

## 5. Verify Physical 500 kbps CAN Communication

1. **On Raspberry Pi 4B (QNX 8.0)** — put `/dev/serusb1` in raw mode, open SLCAN at 500 kbps (`S6`), and listen:

```sh
stty +raw -echo < /dev/serusb1 && printf 'C\rS6\rO\r' > /dev/serusb1 && cat /dev/serusb1
```

2. **On Linux Host** — bring up SocketCAN `can0` at 500 kbps and send a test frame:

```bash
sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0
cansend can0 123#1122334455667788
```

3. **Expected Output on QNX**:

```text
t12381122334455667788
```

Press `Ctrl+C` on QNX once verified.

---

## 6. Build, Unit-Test & Deploy QNX-CAN-Guard

### Run Host-Side Unit Tests (Optional, macOS / Linux)

```bash
git clone https://github.com/abandons/qnx-can-guard.git
cd qnx-can-guard
make -C qnx test
```

**Expected Output**:

```text
[PASS] test_slcan_codec
[PASS] test_self_tx_and_unknown_id
[PASS] test_telemetry_stale_and_speed_spoof
[PASS] test_speed_acceleration_normalization
[PASS] test_uwb_and_door_arbitration_lifecycle
[PASS] test_per_id_rate_limit_and_auto_clear
[PASS] test_three_stage_self_healing_and_state_retention

All QNX-CAN-Guard v2.0 unit tests PASSED!
```

All 7 policy & SLCAN codec test suites compile with `-std=c99 -Wall -Wextra -Werror` and verify bidirectional arbitration, acceleration-normalized speed plausibility, one-time UWB TTL tokens, telemetry fail-safe, per-ID rate limits, and 3-stage self-healing retention.

### Cross-Compile on Linux Host (QNX SDP 8.0)

```bash
bash -c 'source ~/qnx800/qnxsdp-env.sh && make -C qnx && file qnx/build/can_guard_resmgr'
```

**Expected Output**:

```text
qnx/build/can_guard_resmgr: ELF 64-bit LSB pie executable, ARM aarch64, version 1 (SYSV), dynamically linked, interpreter /usr/lib/ldqnx-64.so.2, not stripped
```

Copy the 4 QNX binaries along with the helper scripts to Pi 4B:

```bash
scp qnx/build/can_guard_resmgr qnx/build/can_rx_drv qnx/build/ha_supervisor qnx/build/guard_cli \
    qnx/run_guard.sh qnx/bench_self_heal.sh qnxuser@<PI4_IP>:~/qnx-can-guard/bin/
```

### How the QNX-Specific Architecture Works

| Process | Role | QNX Technology Used |
| :--- | :--- | :--- |
| `can_guard_resmgr` | v2.0 safety policy & arbitration engine (`guard_policy.c`) | **Resource Manager** (`resmgr_attach` → `/dev/can_guard`, `message_attach`) |
| `can_rx_drv` | `poll()`-driven SLCAN RX/TX + 200 ms heartbeat | **Native Synchronous IPC** (`MsgSend`/`MsgReply` returning `0x400`/`0x410` TX frames) |
| `ha_supervisor` | Crash (`SIGCHLD`) + 600 ms Hang recovery | **Real-Time Priority** (`sched_setscheduler`) + `posix_spawn` + `CLOCK_MONOTONIC` |
| `guard_cli` | Real-time ANSI telemetry & arbitration dashboard | Standard POSIX `open()` / `read()` on `/dev/can_guard` |

> **Pitfall #4 — `RESMGR_OCB_T` and Stack Buffers in `io_read()`**:
> Always cast `RESMGR_OCB_T *` to `iofunc_ocb_t *` (or define `RESMGR_OCB_T` before including `<sys/iofunc.h>`), and reply with `MsgReply()` + `return _RESMGR_NOREPLY;` (or a persistent buffer) rather than pointing `SETIOV` at a stack-local buffer.

---

## 7. Run Live Policy Arbitration & Self-Healing Tests

1. **Terminal 1 (Pi 4B QNX)** — launch Resource Manager + Supervisor + Driver (`run_guard.sh` also auto-starts `devc-serusb` if `/dev/serusb1` is not yet mounted):

```sh
~/qnx-can-guard/bin/run_guard.sh /dev/serusb1
```

**Expected Output**:

```text
[INFO] Starting can_guard_resmgr (v2.0)...
[INFO] Starting ha_supervisor (v2.0) -> .../can_rx_drv (/dev/serusb1)...
[INFO] System up! (resmgr pid=..., supervisor pid=...)
```

2. **Terminal 2 (Pi 4B QNX)** — launch Live Dashboard:

```sh
~/qnx-can-guard/bin/guard_cli
```

3. **Terminal 3 (Linux Host)** — start the ECU Simulator & Door Actuator Receiver:

```bash
python3 host/pc_ecu_sim.py
```

4. **Test Bidirectional Policy Arbitration & Attacks** in `pc_ecu_sim.py`:
   - Press **`1`** (Drive at 60 km/h in D), then **`4`** (Door UNLOCK while driving) → `0x400 DENY (REASON_UNSAFE_VEHICLE_STATE)`, Actuator stays `LOCKED`
   - Press **`2`** (Park), **`7`** (UWB Relay `120 cm, -95 dBm`) → `0x410 DENY (REASON_UWB_RSSI_MISMATCH)`
   - Press **`3`** (Valid UWB Auth `120 cm, -55 dBm, flag=1`) → `0x410 ALLOW` (3.0 s one-time token issued)
   - Press **`4`** (Door UNLOCK) → `0x400 ALLOW`, Actuator switches to `UNLOCKED`, token consumed
   - Press **`6`** (Replay last `0x200`) → `0x400 DENY (REASON_DUP_SEQ)`
   - Press **`8`** (Speed Spoof 210 km/h), **`9`** (Unknown ID `0x666`), **`0`** (Per-ID Flood), **`t`** (Telemetry Stale Fail-Safe)

**Expected Sample Output (`pc_ecu_sim.py`)**:

```text
[QNX RSP 0x400] seq=0x01 cmd=UNLOCK -> DENY (UNSAFE_VEHICLE_STATE) | Actuator=LOCKED
[QNX RSP 0x410] seq=0x01 UWB_AUTH -> DENY (UWB_RSSI_MISMATCH)
[QNX RSP 0x410] seq=0x02 UWB_AUTH -> ALLOW (OK)
[QNX RSP 0x400] seq=0x02 cmd=UNLOCK -> ALLOW (OK) | Actuator=UNLOCKED
[QNX RSP 0x400] seq=0x02 cmd=UNLOCK -> DENY (DUP_SEQ) | Actuator=UNLOCKED
```

5. **Test Microkernel Self-Healing (Crash + Hang)** (Terminal 4 on Pi 4B QNX):

```sh
# Single Crash injection
sudo slay -9 can_rx_drv

# Single Hang (freeze) injection (600 ms heartbeat timeout)
sudo slay -s STOP can_rx_drv

# Inspect POSIX Resource Manager snapshot directly
cat /dev/can_guard | grep -E "STATUS|TOTAL_FRAMES|DRV_RESTARTS|DRV_PID|LAST_SPAWN_MS"

# Automated 10x Crash + 3x Hang Min/Median/Max benchmark
~/qnx-can-guard/bin/bench_self_heal.sh 10 3
```

**Expected Output (`cat /dev/can_guard` after fault injection)**:

```text
STATUS=NORMAL
TOTAL_FRAMES=4120
DRV_RESTARTS=2
DRV_PID=192524
LAST_SPAWN_MS=1.08
```

### Measured Real-Hardware Results (Raspberry Pi 4B, QNX OS 8.0)

| Test Case | Measured Result |
| :--- | :--- |
| Normal CAN Throughput (v1.0) | Steady `20 msg/s` at 500 kbps Classic CAN (`4,000+` frames processed) |
| Unsafe Unlock / Speed Spoof / Unknown ID / Flood (v1.0) | `4 / 4` detected and blocked in real time |
| `slay -9 can_rx_drv` `posix_spawn` Call Latency #1 (v1.0) | **`1.08 ms`** (new PID spawned, zero state reset in `/dev/can_guard`) |
| `slay -9 can_rx_drv` `posix_spawn` Call Latency #2 (v1.0) | **`1.17 ms`** (deterministic millisecond respawn, state retained) |
| v2.0 42s Bidirectional Arbitration & Spoof/Flood Demo | **Passed (`2026-12-06`)**: UWB one-time token, `UNSAFE_VEHICLE_STATE`, `DUP_SEQ`, and `210 km/h` `SPOOF_ALERT` verified over physical 500 kbps CAN |
| v2.0 Crash Self-Healing (`bench_self_heal.sh 10 3`, `n=10`) | **0 failures, zero state reset** — Spawn `1.13 / 1.19 / 1.26 ms`, Driver Ready `66.72 / 67.01 / 67.67 ms`, E2E RX `68.59 / 99.66 / 152.25 ms` (Min / Median / Max) |
| v2.0 Hang Self-Healing (`bench_self_heal.sh 10 3`, `n=3`) | **0 failures, zero state reset** — Detect `611.37 / 611.45 / 611.96 ms`, Spawn `0.97 / 0.98 / 1.03 ms`, Driver Ready `68.01 / 68.01 / 69.02 ms`, E2E RX `91.20 / 91.24 / 91.98 ms` (Min / Median / Max) |

---

## Next Steps

- Review the [v2.0 CAN Protocol & Policy Specification](PROTOCOL_SPEC_V2.md) for byte layouts, sequence window rules, and rate-limiting priorities.
- Explore `qnx/can_guard_resmgr/main.c` to add custom DBC-based vehicle signals or GPIO LED hardware indicators.
