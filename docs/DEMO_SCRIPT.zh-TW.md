# 3 分鐘 Demo 影片分鏡與中英雙語講稿 — QNX-CAN-Guard v2.0

> [English](DEMO_SCRIPT.md) | [繁體中文對照版](DEMO_SCRIPT.zh-TW.md)
>
> **目標片長**：`2 分 35 秒 ～ 2 分 50 秒`（嚴格控制在 Devpost 3 分鐘上限內）
> **錄影畫面配置**：
> - **左側上視窗**：`venus`（Linux Host）執行 `pc_ecu_sim.py`（送出遙測／UWB／攻擊，並即時印出 QNX 回傳的 `0x400/0x410` 與執行器狀態）
> - **左側下視窗**：Pi 4B（QNX 8.0）備用 SSH，依序執行 `sudo slay -9 can_rx_drv` 與 `sudo slay -s STOP can_rx_drv`
> - **右側大視窗**：Pi 4B（QNX 8.0）執行 `guard_cli` 即時彩色儀表板
> - **開場／穿插**：硬體實體接線實拍照（或手機橫拍 5 秒短片）

---

## 錄影前 1 分鐘檢查清單

1. `venus` 確認 `can0` 已啟動 500 kbps：`sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0`
2. Pi 4B 確認 `/dev/serusb1` 已啟動：`~/qnx-can-guard/start_all.sh`
3. Pi 4B 背景啟動系統：`~/qnx-can-guard/bin/run_guard.sh /dev/serusb1`
4. 右側大視窗啟動儀表板：`~/qnx-can-guard/bin/guard_cli`（確認綠燈 `NORMAL`、`Telemetry: FRESH` 與初始 `Active PID`）
5. 左上視窗啟動模擬器：`python3 ~/develop/code/qnx-can-guard/host/pc_ecu_sim.py`
6. 左下視窗預先打好：`sudo slay -9 can_rx_drv`（先別按 Enter）

---

## 逐幕時間軸、操作步驟與講稿

### 第 1 幕：開場吸睛與實體硬體展示（`0:00 – 0:22`）
- **畫面**：實體接線實拍（`venus` PCAN-USB FD ↔ 雙絞線＋雙端 120 Ω ↔ MKS CANable V2.0 Pro S ↔ Pi 4B QNX 8.0），切到 v2.0 雙向仲裁架構圖。
- **中文重點**：點出車用 CAN 缺乏驗證且驅動崩潰／卡死會危及安全，介紹 **QNX-CAN-Guard** 跑在真實實體 CAN 硬體與 **QNX OS 8.0** 上。

### 第 2 幕：QNX 微核心隔離與雙向 IPC 架構（`0:22 – 0:48`）
- **畫面**：特寫三行程隔離：`can_rx_drv` ↔（原生 `MsgSend`/`MsgReply`）↔ `can_guard_resmgr`（`/dev/can_guard`）← `ha_supervisor`（`SIGCHLD` ＋ 600 ms 心跳 Hang 偵測）。
- **中文重點**：強調不需巨核心，仲裁結果（`0x400`/`0x410`）經同步 `MsgReply` 直接回傳實體 CAN Bus。

### 第 3 幕：正常行車基線與行駛中鎖門（`0:48 – 1:12`）
- **操作**：左上按 **`4`**（60 km/h D 檔強行解鎖）。
- **畫面**：左上立刻印出 `[QNX RSP 0x400] DENY (REASON_UNSAFE_VEHICLE_STATE) | Actuator=LOCKED`，右側跳紅燈 `SAFE_LOCK`。

### 第 4 幕：兩階段模擬 UWB 授權、防重放與異常攔截（`1:12 – 1:55`）
- **操作順序**（每步停頓約 3 秒）：
  1. 按 **`2`**（停車 `0 km/h, P 檔`），再按 **`7`**（模擬中繼攻擊 `120 cm, -95 dBm`）→ `0x410 DENY (REASON_UWB_RSSI_MISMATCH)`。
  2. 按 **`3`**（合法 UWB 授權 `120 cm, -55 dBm, flag=1`）→ `0x410 ALLOW`，右側顯示 `UWB Token: VALID(3.0s)`。
  3. 按 **`4`**（解鎖車門）→ `0x400 ALLOW | Actuator=UNLOCKED`，一次性憑證立即消費歸零。
  4. 按 **`6`**（重放上一筆 `0x200`）→ `0x400 DENY (REASON_DUP_SEQ)`。
  5. 按 **`8`**（車速偽造 210 km/h）與 **`0`**（Per-ID Flood）→ 觸發 `SPOOF_ALERT` 與 `FLOOD_ALERT`，靜默 5 秒後自動回復綠燈 `NORMAL`。

### 第 5 幕：壓軸亮點 — 微核心 Crash ＋ Hang 雙重自癒（`1:55 – 2:32`）
- **操作（左下 Pi 4B 視窗）**：
  1. 執行 **`sudo slay -9 can_rx_drv`**（Crash 注入）→ 右側 `[Microkernel Self-Healing]` 顯示 `Crash:1`、新 `Active PID`、`Spawn ~1.1 ms`、`Ready` 與 `E2E_RX` 延遲，累計幀數與狀態零遺失。
  2. 執行 **`sudo slay -s STOP can_rx_drv`**（Hang 凍結注入）→ 逾時 600 ms 心跳未回報後，`ha_supervisor` 自動偵測並 `SIGKILL` 重啟（`Hang:1`、`Detect ~600 ms`、`Spawn ~1.2 ms`），`/dev/can_guard` 全程不中斷。

### 第 6 幕：結語、單元測試與 Codelab（`2:32 – 2:48`）
- **畫面**：快速展示 GitHub Repo、`make -C qnx test` 全數 PASS 畫面與 `docs/CODELAB_RPI4_QNX8.md`。
- **中文重點**：所有原始碼、本機單元測試、自動化壓測腳本與中英雙語 RPi 4B QNX 8.0 實戰 Codelab 皆已開源。
