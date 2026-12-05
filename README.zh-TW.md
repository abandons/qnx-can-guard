# QNX-CAN-Guard（繁體中文版）

> [English](README.md) | [繁體中文](README.zh-TW.md)

**跑在 Raspberry Pi 4B ＋ QNX OS 8.0 ＋ 實體 CAN Bus 上的自癒型車用 CAN 安全守門員**

本專案為參加 **QNX Global Hackathon 2026** 所設計與實作，透過真實 500 kbps 實體 CAN Bus 硬體，完整展現 **QNX 8.0 微核心（Microkernel）** 在車用安全領域的核心優勢：使用者空間行程隔離、原生 `MsgSend`/`MsgReply` IPC、POSIX Resource Manager（`/dev/can_guard`），以及驅動崩潰後 **~1.1 毫秒自動自癒復原**。

![實體 CAN Bus 硬體接線實拍](docs/assets/hardware-setup-pcan-canable-rpi4.jpg)

---

## 專案文件（中英雙語對照）

- **完整實戰教學（Codelab）**：[English](docs/CODELAB_RPI4_QNX8.md) | [繁體中文](docs/CODELAB_RPI4_QNX8.zh-TW.md)
- **3 分鐘 Demo 影片腳本與講稿**：[English](docs/DEMO_SCRIPT.md) | [繁體中文](docs/DEMO_SCRIPT.zh-TW.md)
- **Devpost 投稿文案草稿**：[English](docs/DEVPOST_SUBMISSION.md) | [繁體中文](docs/DEVPOST_SUBMISSION.zh-TW.md)
- **v2.0 CAN 協定與安全政策規格書**：[English](docs/PROTOCOL_SPEC_V2.md) | [繁體中文](docs/PROTOCOL_SPEC_V2.zh-TW.md)

---

## 系統架構

```mermaid
flowchart LR
    subgraph Host["Linux 主機（模擬車輛 ECU）"]
        SIM["host/pc_ecu_sim.py\n正常行駛與異常攻擊注入"]
        PCAN["PCAN-USB FD\n(SocketCAN can0)"]
        SIM --> PCAN
    end

    PCAN -->|"實體 CAN_H / CAN_L / GND\n500 kbps + 兩端 120Ω"| CANABLE

    subgraph RPi4["Raspberry Pi 4B (QNX OS 8.0)"]
        CANABLE["MKS CANable V2.0 Pro S\n(SLCAN /dev/serusb1)"]
        RX["can_rx_drv\n使用者空間 SLCAN 驅動"]
        GUARD["can_guard_resmgr\nResource Manager\n/dev/can_guard"]
        SUP["ha_supervisor\n高即時優先權\n~1 ms 自癒重啟"]
        CLI["guard_cli\n即時 ANSI 儀表板"]

        CANABLE -->|"USB CDC-ACM"| RX
        RX -->|"QNX MsgSend IPC"| GUARD
        SUP -.->|"waitpid / posix_spawn"| RX
        SUP -->|"自癒延遲回報 IPC"| GUARD
        GUARD -->|"POSIX open/read /dev/can_guard"| CLI
    end
```

---

## 核心功能與實機量測結果

| 功能項目 | Raspberry Pi 4B（QNX OS 8.0）實機驗證結果 |
| :--- | :--- |
| **白名單攔截（`UNKNOWN_ID`）** | 即時阻擋非授權 CAN ID（如 `0x666`） |
| **行駛中非法解鎖（`SAFE_LOCK`）** | 非 P 檔或車速 `≥ 5 km/h` 時收到 `0x200` 解鎖立即攔截，維持上鎖 |
| **車速物理突變偵測（`SPOOF_ALERT`）** | 單筆跳變 `> 25 km/h`（如 `58.5 -> 210.0 km/h`）立即拒收，儀表車速不受污染 |
| **匯流排洪泛偵測（`FLOOD_ALERT`）** | 1 秒滑動視窗即時抓出 `> 50 msg/s` 洪泛攻擊，停止 5 秒後自動回復 `NORMAL` |
| **微核心毫秒級自癒** | 現場 `sudo slay -9 can_rx_drv` 實測 **`1.08 ms`**（#1）與 **`1.17 ms`**（#2）復原，4,000+ 封包與狀態零遺失 |

---

## 快速編譯與執行

### 1. 在 Linux 主機交叉編譯（QNX SDP 8.0）

```bash
bash -c 'source /share/develop/dev-tools/qnx800/qnxsdp-env.sh && make -C qnx'
```

### 2. 部署執行檔至 Raspberry Pi 4B（QNX 8.0）

```bash
scp qnx/build/* qnx/run_guard.sh qnxuser@<PI4_IP>:~/qnx-can-guard/bin/
```

### 3. 在 Raspberry Pi 4B 啟動系統

```sh
~/qnx-can-guard/start_all.sh
~/qnx-can-guard/bin/run_guard.sh /dev/serusb1
```

另開一個 Pi 4B 終端機開啟即時儀表板：

```sh
~/qnx-can-guard/bin/guard_cli
```

### 4. 在 Linux 主機啟動車端 ECU 模擬器（PCAN-USB FD）

```bash
sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0
python3 host/pc_ecu_sim.py
```

### 5. 觸發微核心自癒展示

```sh
sudo slay -9 can_rx_drv
```

---

## 授權條款

採用 MIT License — 詳見 [LICENSE](LICENSE)。
