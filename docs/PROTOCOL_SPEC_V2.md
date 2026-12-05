# QNX-CAN-Guard v2.0 — CAN Arbitration Protocol & Policy Specification

> [English](PROTOCOL_SPEC_V2.md) | [繁體中文對照版](PROTOCOL_SPEC_V2.zh-TW.md)
>
> **Status**: Implementation-Ready Specification (target branch: `feat/v2-policy-arbitration`)
> **System Scope**: Isolated physical 500 kbps CAN bench acting as a **CAN Safety Policy Engine & Arbitration Prototype**. On a single physical CAN bus, QNX returns authoritative arbitration responses (`0x4xx`) and the host's simulated actuator honors `ALLOW`/`DENY`; physical inline frame blocking requires a dual-bus hardware topology.
> **Design Lineage & Standards Reference**: This is a **custom lightweight prototype protocol** created specifically for this open-source project (containing no proprietary OEM DBCs). Its structure draws inspiration from established automotive standards and Tier-1 practices:
> - **ISO 11898-1**: Standard 11-bit CAN 2.0A framing at `500 kbps` with dual `120 Ω` termination.
> - **Automotive Functional ID Grouping**: Separating telemetry (`0x1xx`), commands (`0x2xx`), responses (`0x4xx`), and notifications (`0x6xx`) for clean filtering and network-matrix clarity.
> - **AUTOSAR SecOC & ISO 26262 (Conceptual Inspiration)**: Per-ID transaction sequence (`seq`) and `1,000 ms` telemetry freshness fail-safe reflect freshness/anti-replay and fail-safe-to-locked principles (production SecOC additionally requires cryptographic MACs such as AES-CMAC).
> - **CCC Digital Key / IEEE 802.15.4z (Conceptual Inspiration)**: Two-step proximity authorization (`0x210`) followed by one-time door unlock (`0x200`); production systems replace synthetic inputs with hardware STS secure ranging and a Secure Element (SE).

---

## 1. Framing, Endianness & Sequence Rules

- **Bitrate**: Standard 11-bit CAN 2.0A at `500 kbps` (dual `120 Ω` termination).
- **Byte Order**: All multi-byte fields use **Big-Endian (network byte order)**.
- **Transaction Sequence (`seq`)**:
  - `seq` (`uint8_t`, `0x00–0xFF`) is scoped **per CAN ID** (`0x200` and `0x210` each maintain their own `last_seq`).
  - If an incoming frame has `seq == last_seq`, it is rejected as a duplicate (`0x02 REASON_DUP_SEQ`).
  - Natural wrap-around (`0xFF -> 0x00`) is permitted; any `seq != last_seq` is accepted as a new transaction.
- **Self-Transmission Filtering**: QNX ignores frames with IDs `0x400`, `0x410` (and optional `0x600`) to prevent self-triggering `UNKNOWN_ID`.
- **Unknown CAN IDs**: Any ID outside the whitelist is logged as `UNKNOWN_ID` and silently dropped (**no `0x4xx` response** to avoid reflection amplification).

---

## 2. CAN Message Table

| CAN ID | Direction | DLC | Payload Layout (Big-Endian) | Behavior |
| :---: | :---: | :---: | :--- | :--- |
| **`0x100`** | Host → QNX | 3 | `B0..1`: Speed (`uint16`, 0.1 km/h)<br>`B2`: Gear (`0=P, 1=R, 2=N, 3=D`) | Reject & log `SPOOF_ALERT` if speed `> 220.0 km/h`, gear `> 3`, or single-step jump `> 25.0 km/h` (within 2s) |
| **`0x101`** | Host → QNX | 3 | `B0..1`: RPM (`uint16`)<br>`B2`: Brake (`0=released, 1=pressed`) | Valid range `0–8000 RPM` |
| **`0x200`** | Host → QNX | 2 | `B0`: `seq` (`uint8`)<br>`B1`: Door cmd (`0=LOCK, 1=UNLOCK`) | Always replies `0x400`. `LOCK` always `ALLOW`; `UNLOCK` requires fresh telemetry + Park + speed `< 5.0 km/h` + valid UWB token |
| **`0x210`** | Host → QNX | 6 | `B0`: `seq` (`uint8`)<br>`B1..2`: Synthetic distance (`uint16`, cm)<br>`B3`: Synthetic RSSI (`int8`, dBm)<br>`B4`: Auth flag (`0/1`)<br>`B5`: Reserved (`0x00`) | **Synthetic UWB Ranging Policy Input** (not a calibrated production UWB chip). Always replies `0x410` |
| **`0x400`** | **QNX → Host** | 4 | `B0`: `seq`<br>`B1`: Echo cmd (`0x00=LOCK, 0x01=UNLOCK`)<br>`B2`: Decision (`0=DENY, 1=ALLOW`)<br>`B3`: `reason_code` | Host simulated door actuator unlocks only on `ALLOW` |
| **`0x410`** | **QNX → Host** | 4 | `B0`: `seq`<br>`B1`: `0x10` (UWB sub-cmd)<br>`B2`: Decision (`0=DENY, 1=ALLOW`)<br>`B3`: `reason_code` | Correlates 1:1 with `0x210` via `seq`; `ALLOW` mints a one-time UWB auth token |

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

## 6. Per-CAN-ID Bus Rate Anomaly Rules

Tracked with a 1-second sliding window per CAN ID (describes bus traffic anomalies rather than claiming physical attacker attribution):
- **`0x100` / `0x101`** (normal 10 Hz): `> 25 msg/s` → drop excess frames & aggregate event.
- **`0x200` / `0x210`** (event commands): `> 10 msg/s` → reply `DENY (0x09)` (responses rate-limited to `≤ 2 msg/s` to avoid bus amplification).
- **Unknown IDs (combined)**: `> 10 msg/s` → aggregate log entry.
- **Recovery**: Status banner auto-clears to `NORMAL` after **5 continuous quiet seconds** below all thresholds while preserving accumulated counters and audit logs.

---

## 7. Self-Healing Measurement & Hang Detection Spec

All timings use `CLOCK_MONOTONIC` under a documented `500 kbps / 20 msg/s` baseline:
1. **`Spawn Call Latency`**: Fault detected → `posix_spawn()` returns.
2. **`Driver Ready Latency`**: Fault detected → new `can_rx_drv` opens `/dev/serusb1` and registers ready with `/dev/can_guard`.
3. **`End-to-End RX Recovery`**: Fault detected → new `can_rx_drv` delivers the next valid CAN frame to `can_guard_resmgr` (also logs any frames missed on the bus during restart).

- **State Preservation Claim**: During driver restarts, `can_guard_resmgr` retains all accumulated frame counts, alert totals, audit history, and safety policy state without reset.
- **Hang Detection (executed on Raspberry Pi 4B QNX 8.0)**:
  - `can_rx_drv` reports a progress heartbeat every `200 ms` to `ha_supervisor`; timeout at `600 ms` triggers forced termination and respawn.
  - Crash test (QNX): `sudo slay -9 can_rx_drv` (10–20 runs → report `Min / Median / Max` + failure count).
  - Hang test (QNX): `sudo slay -s STOP can_rx_drv` (report detection time + respawn recovery time).
