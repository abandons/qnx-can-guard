# QNX-CAN-Guard v2.0 — CAN Arbitration Protocol & Policy Specification

> **Status**: Implementation-Ready Specification (target branch: `feat/v2-policy-arbitration`)
> **System Scope**: Isolated physical 500 kbps CAN bench acting as a **CAN Safety Policy Engine & Arbitration Prototype**. On a single physical CAN bus, QNX returns authoritative arbitration responses (`0x4xx`) and the host's simulated actuator honors `ALLOW`/`DENY`; physical inline frame blocking requires a dual-bus hardware topology.
> **Design Lineage & Standards Reference**: This is a **custom lightweight prototype protocol** created specifically for this open-source project (containing no proprietary OEM DBCs). Its structure draws inspiration from established automotive standards and Tier-1 practices:
> - **ISO 11898-1**: Standard 11-bit CAN 2.0A framing at `500 kbps` with dual `120 Ω` termination.
> - **Automotive Functional ID Grouping**: Separating telemetry (`0x1xx`), commands (`0x2xx`), responses (`0x4xx`), and notifications (`0x6xx`) for clean filtering and network-matrix clarity.
> - **AUTOSAR SecOC & ISO 26262 (Conceptual Inspiration)**: Per-ID transaction sequence (`seq`) and `1,000 ms` telemetry freshness fail-safe reflect freshness/anti-replay and fail-safe-to-locked principles (production SecOC additionally requires cryptographic MACs such as AES-CMAC).
> - **CCC Digital Key / IEEE 802.15.4z (Conceptual Inspiration)**: Two-step proximity authorization (`0x210`) followed by one-time door unlock (`0x200`); production systems replace synthetic inputs with hardware STS secure ranging and a Secure Element (SE).

---

## 1. Framing, Endianness & Sequence Rules

- **Bitrate & Frame Mode**: Standard 11-bit **Classic CAN 2.0A** at `500 kbps` (dual `120 Ω` termination). Even when a PCAN-USB FD adapter is used on the host, the bench operates strictly in Classic CAN 2.0A mode (no CAN FD BRS or >8-byte payloads).
- **Byte Order**: All multi-byte fields use **Big-Endian (network byte order)**.
- **Transaction Sequence (`seq`) — Duplicate / Out-of-Order Detection (Non-Cryptographic)**:
  - `seq` (`uint8_t`, `0x00–0xFF`) is scoped **per CAN ID** (`0x200` and `0x210` each maintain an independent `has_seq` / `last_seq`).
  - **Initialization**: The first syntactically valid frame received after `can_guard_resmgr` startup initializes `last_seq`.
  - **Forward Window & Wrap-Around**: Subsequent frames compute `uint8_t delta = (uint8_t)(seq - last_seq)`. Only `1 <= delta <= 127` is accepted as a new advancing transaction (naturally supporting `0xFF -> 0x00` where `delta == 1`). Duplicates (`delta == 0`) and stale/out-of-order sequences (`delta >= 128`) are rejected with `0x02 REASON_DUP_SEQ` without advancing `last_seq`.
  - **Security Boundary**: Plaintext `seq`, synthetic UWB distance, and RSSI fields provide **policy & duplicate/out-of-order detection only** — they do not provide cryptographic authentication or anti-spoofing (production systems require hardware MACs such as AUTOSAR SecOC AES-CMAC and IEEE 802.15.4z STS).
- **External Spoofed Response Detection**: Because SLCAN does not echo QNX's own transmissions, receiving `0x400`, `0x410`, or `0x600` on `/dev/serusb1` indicates an external spoofed response on the bus; QNX increments `SPOOF_ALERT` (`RESPONSE_SPOOF`) and emits a rate-limited `0x600` alert notification. The Host simulator and IVI dashboard additionally track `pending_door_seq` (2.0 s window) and ignore unsolicited or mismatched `0x400` frames.
- **Unknown CAN IDs**: Any ID outside the whitelist is logged as `UNKNOWN_ID` and dropped without `0x4xx` reflection, while emitting a rate-limited (`≤ 2 msg/s`) `0x600` alert notification.

---

## 2. CAN Message Table

| CAN ID | Direction | DLC | Payload Layout (Big-Endian) | Behavior |
| :---: | :---: | :---: | :--- | :--- |
| **`0x100`** | Host → QNX | 3 | `B0..1`: Speed (`uint16`, 0.1 km/h)<br>`B2`: Gear (`0=P, 1=R, 2=N, 3=D`) | Reject & log `SPOOF_ALERT` if speed `> 220.0 km/h`, gear `> 3`, or jump exceeds acceleration bound `min(25.0, 5.0 + 43.0 * dt)` km/h (within 2s) |
| **`0x101`** | Host → QNX | 3 | `B0..1`: RPM (`uint16`)<br>`B2`: Brake (`0=released, 1=pressed`) | Valid range `0–8000 RPM` |
| **`0x200`** | Host → QNX | 2 | `B0`: `seq` (`uint8`)<br>`B1`: Door cmd (`0=LOCK, 1=UNLOCK`) | Always replies `0x400`. `LOCK` always `ALLOW`; `UNLOCK` requires fresh telemetry + Park + speed `< 5.0 km/h` + valid UWB token |
| **`0x210`** | Host → QNX | 6 | `B0`: `seq` (`uint8`)<br>`B1..2`: Synthetic distance (`uint16`, cm)<br>`B3`: Synthetic RSSI (`int8`, dBm)<br>`B4`: Auth flag (`0/1`)<br>`B5`: Reserved (`0x00`) | **Synthetic UWB Ranging Policy Input** (not a calibrated production UWB chip). Always replies `0x410` |
| **`0x400`** | **QNX → Host** | 4 | `B0`: `seq`<br>`B1`: Echo cmd (`0x00=LOCK, 0x01=UNLOCK`)<br>`B2`: Decision (`0=DENY, 1=ALLOW`)<br>`B3`: `reason_code` | Host simulated door actuator unlocks only on `ALLOW` matching `pending_door_seq` |
| **`0x410`** | **QNX → Host** | 4 | `B0`: `seq`<br>`B1`: `0x10` (UWB sub-cmd)<br>`B2`: Decision (`0=DENY, 1=ALLOW`)<br>`B3`: `reason_code` | Correlates 1:1 with `0x210` via `seq`; `ALLOW` mints a one-time UWB auth token |
| **`0x600`** | **QNX → Host** | 4 | `B0`: `alert_type` (`1=UNKNOWN_ID, 3=SPOOF_ALERT, 4=FLOOD_ALERT`)<br>`B1..2`: `src_can_id` (Big-Endian)<br>`B3`: `ntf_reason` (`0x00=UNKNOWN_ID, 0x01=RESPONSE_SPOOF, 0x02=SPEED_JUMP, 0x03=INVALID_FORMAT, 0x04=BUS_FLOOD`) | Rate-limited (`≤ 2 msg/s`) active alert notification driving IVI danger banners |

---

## 3. Authorization Lifecycle & Telemetry Fail-Safe

1. **One-Time UWB Authorization Token (`0x210` → `0x200`)**:
   - When `0x210` passes all policy checks, `can_guard_resmgr` stores `uwb_auth_valid = 1` with **TTL = `3,000 ms`** (`CLOCK_MONOTONIC`).
   - When `0x200 (UNLOCK)` is approved (`ALLOW`), the token is **immediately consumed (cleared)** to prevent replay by subsequent unlock commands.
   - Missing, expired (`> 3,000 ms`), or already-consumed tokens result in `0x400 DENY (0x05)`.
2. **Telemetry Freshness Fail-Safe (`0x100`)**:
   - Latest valid speed/gear telemetry expires after **`1,000 ms`**.
   - If `0x100` has never been received or is older than `1,000 ms`, all `0x200 (UNLOCK)` requests fail safe with `0x400 DENY (0x03 REASON_TELEMETRY_STALE)` and an Audit UI event.

---

## 4. Synthetic UWB Prototype Policy Thresholds

> **Disclaimer**: These values are **prototype policy parameters** for synthetic test inputs, not calibrated production automotive security thresholds.

Evaluated in order upon receiving `0x210`:
1. `dlc < 6` → `0x410 DENY (0x01 REASON_ERR_FORMAT)`
2. `auth_flag != 1` → `0x410 DENY (0x08 REASON_UWB_AUTH_FLAG_INVALID)`
3. `dist_cm > 300` (`> 3.0 m`) → `0x410 DENY (0x06 REASON_UWB_DIST_EXCEEDED)`
4. `dist_cm <= 150 && rssi_dbm < -85` (short distance contradicted by very weak auxiliary RSSI) → `0x410 DENY (0x07 REASON_UWB_RSSI_MISMATCH)`
5. Otherwise → `0x410 ALLOW (0x00 REASON_OK)` and mint 3-second one-time token.

---

## 5. Formal `reason_code` Enumeration (`0x400` & `0x410`)

| Code | Enum | Meaning |
| :---: | :--- | :--- |
| `0x00` | `REASON_OK` | Request approved (`ALLOW`) |
| `0x01` | `REASON_ERR_FORMAT` | Insufficient DLC, invalid field value, or unknown sub-command |
| `0x02` | `REASON_DUP_SEQ` | Duplicate transaction `seq` for the same CAN ID |
| `0x03` | `REASON_TELEMETRY_STALE` | `0x100` telemetry missing or older than `1,000 ms` (Fail-Safe) |
| `0x04` | `REASON_UNSAFE_VEHICLE_STATE` | Unlock attempted while `Gear != P` or `Speed >= 5.0 km/h` |
| `0x05` | `REASON_AUTH_MISSING_OR_EXPIRED` | No valid `0x210` token, already consumed, or `> 3,000 ms` TTL |
| `0x06` | `REASON_UWB_DIST_EXCEEDED` | Synthetic UWB distance `> 300 cm` |
| `0x07` | `REASON_UWB_RSSI_MISMATCH` | Synthetic distance `<= 150 cm` with auxiliary RSSI `< -85 dBm` |
| `0x08` | `REASON_UWB_AUTH_FLAG_INVALID` | Synthetic auth flag `!= 1` |
| `0x09` | `REASON_RATE_LIMITED` | Per-CAN-ID bus rate anomaly threshold exceeded |

---

## 6. Evaluation Priority Order, Malformed Frame Handling & Rate Limits

### 6.1 Deterministic Evaluation Priority (Highest → Lowest)
Every incoming CAN frame is evaluated in strict order so conflicting conditions always yield a deterministic result:
1. **SLCAN Parsing (`can_rx_drv`)**: Filters out CANable `0x07` (BELL) error indicators; unparseable lines, non-`t` frames, invalid hex digits, or `DLC > 8` are **silently discarded** in user space before IPC.
2. **External Spoofed Response Check**: Receiving `0x400`, `0x410`, or `0x600` on `/dev/serusb1` triggers `SPOOF_ALERT` (`NTF_REASON_RESPONSE_SPOOF`) and emits a rate-limited `0x600` alert.
3. **Unknown CAN ID**: Non-whitelisted IDs are counted in the `UNKNOWN` 1-second sliding window, logged, and dropped without `0x4xx` reflection (emitting a rate-limited `0x600` alert).
4. **Per-CAN-ID 1-Second Sliding Window Rate Limit** (evaluated before format/seq so floods cannot burn policy state):
   - **`0x100` / `0x101`** (normal 10 Hz): `> 25 msg/s` → drop excess frames & aggregate `FLOOD_ALERT`.
   - **`0x200` / `0x210`** (event commands): `> 10 msg/s` → reply `DENY (0x09 REASON_RATE_LIMITED)` (replies throttled to `≤ 2 msg/s` per ID; excess drops silently to avoid bus amplification).
   - **Window Semantics**: Exact 1-second (`1,000,000,000 ns`) sliding ring buffer per ID (`CLOCK_MONOTONIC`). Status banner auto-clears to `NORMAL` after **5 continuous quiet seconds** while preserving all counters and audit logs.
5. **Format & Field Validation** (does **not** update `last_seq`):
   - `0x100` with `DLC < 3` → rejected as `SPOOF_ALERT` (no `0x4xx`).
   - `0x101` with `DLC < 3` or `RPM > 8000` → silently ignored.
   - `0x200` with `DLC < 2` or sub-command `not in {0x00, 0x01}` → `0x400 DENY (0x01 REASON_ERR_FORMAT)`.
   - `0x210` with `DLC < 6` → `0x410 DENY (0x01 REASON_ERR_FORMAT)`. Trailing bytes beyond minimum DLC (up to `DLC=8`) are ignored; `B5` carries an optional UI zone hint (`0x00=DRIVER`, `0x01=TRUNK`, `0x02=APPROACH`) with `0x00` as default.
6. **Per-ID Sequence Forward Window (`1..127`)**: `delta == 0` or `delta >= 128` → `DENY (0x02 REASON_DUP_SEQ)`.
7. **Safety Policy Checks**: Telemetry freshness (`1,000 ms`) → Vehicle state (`Park & < 5.0 km/h`) → One-time UWB token (`3,000 ms` TTL).

---

## 7. Self-Healing Measurement & Hang Detection Spec

All timings use `CLOCK_MONOTONIC` under a documented `500 kbps Classic CAN / 20 msg/s` baseline (automated via `qnx/bench_self_heal.sh`):
1. **`Spawn Call Latency`**: Start = `waitpid()` / hang timeout detects fault in `ha_supervisor`; End = `posix_spawn()` returns new driver PID.
2. **`Driver Ready Latency`**: Start = fault detected; End = new `can_rx_drv` finishes `/dev/serusb1` SLCAN init and sends `MSG_DRV_READY` to `/dev/can_guard`.
3. **`End-to-End RX Recovery`**: Start = fault detected; End = new `can_rx_drv` delivers the next valid CAN frame to `can_guard_resmgr`.

- **State Preservation vs. Bus Drops**: During driver restarts, `can_guard_resmgr` never crashes and retains all accumulated frame counts, alert totals, audit history, and safety policy state without reset (**zero state loss**). Frames transmitted on the physical bus while `can_rx_drv` is re-opening `/dev/serusb1` may be missed on the wire; v1.0 `1.08 ms` / `1.17 ms` measurements represent `Spawn Call Latency` (2 samples), reported separately from v2.0 3-stage `Min / Median / Max` benchmarks.
- **Hang Detection (executed on Raspberry Pi 4B QNX 8.0)**:
  - `can_rx_drv` sends a heartbeat every `200 ms` to `ha_supervisor`; timeout at `600 ms` triggers `SIGKILL` and respawn.
  - Crash benchmark (QNX): `sudo slay -9 can_rx_drv` (10 runs → `Min / Median / Max` + failures).
  - Hang benchmark (QNX): `sudo slay -s STOP can_rx_drv` (3+ runs → `Detect`, `Spawn`, `Ready`, `E2E RX`).
