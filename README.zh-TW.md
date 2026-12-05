# QNX-CAN-Guard（繁體中文版）

[![CI](https://github.com/abandons/qnx-can-guard/actions/workflows/ci.yml/badge.svg)](https://github.com/abandons/qnx-can-guard/actions/workflows/ci.yml)

> [English](README.md) | [繁體中文](README.zh-TW.md)

**跑在 Raspberry Pi 4B ＋ QNX OS 8.0 ＋ 實體 CAN Bus 上的自癒型車用 CAN 安全政策仲裁原型**

本專案為參加 **QNX Global Hackathon 2026** 所設計與實作，透過真實 500 kbps 實體 CAN Bus 硬體，完整展現 **QNX 8.0 微核心（Microkernel）** 在車用安全領域的核心優勢：使用者空間行程隔離、原生同步 `MsgSend`/`MsgReply` IPC、POSIX Resource Manager（`/dev/can_guard`）、雙向 CAN 安全政策仲裁（`0x2xx` → `0x4xx`），以及驅動崩潰與卡死時的**毫秒級自動自癒復原**（Crash ＋ 600 ms Hang 偵測）。

![實體 CAN Bus 硬體接線實拍](docs/assets/hardware-setup-pcan-canable-rpi4.jpg)

---

## 專案文件（中英雙語對照）

- **完整實戰教學（Codelab）**：[English](docs/CODELAB_RPI4_QNX8.md) | [繁體中文](docs/CODELAB_RPI4_QNX8.zh-TW.md)
- **3 分鐘 Demo 影片腳本與字幕**：[English](docs/DEMO_SCRIPT.md) | [繁體中文](docs/DEMO_SCRIPT.zh-TW.md) | [英文字幕檔 (.srt)](docs/demo_subtitles.en.srt)
- **Devpost 投稿文案草稿**：[English](docs/DEVPOST_SUBMISSION.md) | [繁體中文](docs/DEVPOST_SUBMISSION.zh-TW.md)
- **v2.0 CAN 協定與安全政策規格書**：[English](docs/PROTOCOL_SPEC_V2.md) | [繁體中文](docs/PROTOCOL_SPEC_V2.zh-TW.md)

---

## 系統架構（v2.0 雙向仲裁 ＋ Hang 監控）

![QNX-CAN-Guard v2.0 系統架構圖](docs/assets/architecture-v2.svg)

### 車機 IVI 三態展示（Standby 待機 → UWB 靠近雷達 → 數位汽車儀表板）

![Qt IVI 三態畫面展示](docs/assets/ivi-three-modes.png)

```mermaid
flowchart LR
    subgraph Host["Linux 主機（模擬車輛 ECU 與車門執行器）"]
        SIM["host/pc_ecu_sim.py\n遙測、UWB 授權、攻擊注入與執行器回讀"]
        PCAN["PCAN-USB FD\n(SocketCAN can0)"]
        SIM <--> PCAN
    end

    PCAN <-->|"實體 CAN_H / CAN_L / GND\n500 kbps + 兩端 120Ω\n指令 0x1xx/0x2xx <-> 仲裁 0x4xx"| CANABLE

    subgraph RPi4["Raspberry Pi 4B (QNX OS 8.0)"]
        CANABLE["MKS CANable V2.0 Pro S\n(SLCAN /dev/serusb1)"]
        RX["can_rx_drv\n使用者空間 SLCAN 收發\n200ms 進度心跳"]
        GUARD["can_guard_resmgr\nResource Manager\n/dev/can_guard\n安全政策引擎 (v2.0)"]
        SUP["ha_supervisor\n高即時優先權\nCrash + 600ms Hang 自癒"]
        CLI["guard_cli\n即時 ANSI 儀表板"]

        CANABLE <-->|"USB CDC-ACM"| RX
        RX <-->|"QNX MsgSend / MsgReply IPC"| GUARD
        SUP -.->|"SIGCHLD + 心跳管線 / posix_spawn"| RX
        SUP -->|"三段式延遲回報 IPC"| GUARD
        GUARD -->|"POSIX open/read /dev/can_guard"| CLI
    end
```

---

## 核心功能與驗證狀態

| 功能項目 | 規格細節與驗證結果 |
| :--- | :--- |
| **雙向安全政策仲裁（`0x200`/`0x210` → `0x400`/`0x410`）** | 同步回覆 `ALLOW`/`DENY` 與標準 `reason_code`（`0x00–0x09`），支援 Per-ID `seq` 防重放與自然回繞 |
| **兩階段模擬 UWB 授權（`0x210` → `0x200`）** | 驗證距離（`≤ 300 cm`）、近距 RSSI 交叉檢查（`≤ 150 cm & ≥ -85 dBm`）與 `auth_flag == 1`；核發**一次性 3.0 秒 TTL 憑證**，解鎖後立即消費 |
| **遙測新鮮度 Fail-Safe（`0x100`）** | `0x100` 尚未收到或逾 `1,000 ms` 未更新時，一律拒絕 `0x200 UNLOCK`（`REASON_TELEMETRY_STALE`）；`LOCK` 維持無條件放行 |
| **物理合理性與白名單（`SPOOF_ALERT`、`UNKNOWN_ID`）** | 拒收 `> 220 km/h`、非法檔位或 2 秒內跳變 `> 25 km/h`；未知 ID 靜默丟棄不回覆 `0x4xx`（防反射放大） |
| **Per-CAN-ID 流量限流（`FLOOD_ALERT`）** | 1 秒滑動視窗分 ID 計數（遙測 `> 25/s`、指令／未知 `> 10/s`），超限 DENY 回覆限流 `≤ 2/s`，靜默 5 秒自動回復 `NORMAL` |
| **微核心自癒（Crash ＋ Hang）** | v1.0 實機驗證 `slay -9` 復原 **`1.08 ms`** / **`1.17 ms`**（4,000+ 封包零狀態遺失）；v2.0 新增 **600 ms Hang 偵測**（`slay -s STOP`）與三段式延遲量測（`Spawn` / `Ready` / `E2E RX`） |
| **本機單元測試（`make -C qnx test`）** | 6 大測試群組以 `-std=c99 -Wall -Wextra -Werror` 全數通過，涵蓋所有 v2.0 規則、TTL、序號回繞、限流與自癒狀態保留 |

---

## 快速編譯、測試與執行

### 1. 執行本機單元測試（macOS / Linux）

```bash
make -C qnx test
```

### 2. 在 Linux 主機交叉編譯（QNX SDP 8.0）

```bash
bash -c 'source /share/develop/dev-tools/qnx800/qnxsdp-env.sh && make -C qnx'
```

### 3. 部署執行檔至 Raspberry Pi 4B（QNX 8.0）

```bash
scp qnx/build/can_guard_resmgr qnx/build/can_rx_drv qnx/build/ha_supervisor qnx/build/guard_cli \
    qnx/run_guard.sh qnx/bench_self_heal.sh qnxuser@<PI4_IP>:~/qnx-can-guard/bin/
```

### 4. 在 Raspberry Pi 4B 啟動系統

```sh
~/qnx-can-guard/start_all.sh
~/qnx-can-guard/bin/run_guard.sh /dev/serusb1
```

另開一個 Pi 4B 終端機開啟即時儀表板：

```sh
~/qnx-can-guard/bin/guard_cli
```

### 5. 在 Linux 主機啟動車端 ECU 模擬器與 Qt IVI 車機畫面（PCAN-USB FD）

```bash
sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0
python3 host/pc_ecu_sim.py              # 按 [d] 執行固定 ~55 秒自動 Demo
python3 host/ivi_dashboard.py           # 選配 Qt IVI（停車靠近雷達 -> 開車自動切儀表板）
```

### 6. 觸發自癒測試與自動化基準壓測（QNX Pi 4B）

```sh
# 單次 Crash 測試
sudo slay -9 can_rx_drv

# 單次 Hang（凍結）測試
sudo slay -s STOP can_rx_drv

# 自動化 10 次 Crash + 3 次 Hang Min/Median/Max 基準測試
~/qnx-can-guard/bin/bench_self_heal.sh 10 3
```

---

## 授權條款

採用 MIT License — 詳見 [LICENSE](LICENSE)。
