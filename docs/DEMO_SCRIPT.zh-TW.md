# 3 分鐘 Demo 影片分鏡與中英雙語講稿 — QNX-CAN-Guard

> [English](DEMO_SCRIPT.md) | [繁體中文對照版](DEMO_SCRIPT.zh-TW.md)
>
> **目標片長**：`2 分 35 秒 ～ 2 分 50 秒`（嚴格控制在 Devpost 3 分鐘上限內）
> **錄影畫面配置**：
> - **左側上視窗**：`venus`（Linux Host）執行 `pc_ecu_sim.py`（送出正常與攻擊 CAN 封包）
> - **左側下視窗**：Pi 4B（QNX 8.0）備用 SSH，預先打好 `sudo slay -9 can_rx_drv`（先別按 Enter）
> - **右側大視窗**：Pi 4B（QNX 8.0）執行 `guard_cli` 即時彩色儀表板
> - **開場／穿插**：硬體實體接線實拍照（或手機橫拍 5 秒短片）

---

## 錄影前 1 分鐘檢查清單

1. `venus` 確認 `can0` 已啟動 500 kbps：
   `sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0`
2. Pi 4B 確認 `/dev/serusb1` 已啟動：`~/qnx-can-guard/start_all.sh`
3. Pi 4B 背景啟動系統：`~/qnx-can-guard/bin/run_guard.sh /dev/serusb1`
4. 右側大視窗啟動儀表板：`~/qnx-can-guard/bin/guard_cli`（確認上方為綠燈 `NORMAL` 且已顯示真實 `Active PID`）
5. 左上視窗啟動模擬器：`python3 ~/develop/code/qnx-can-guard/host/pc_ecu_sim.py`
6. 左下視窗先打好：`sudo slay -9 can_rx_drv`（備妥待按）

---

## 逐幕時間軸、操作步驟與中英講稿

### 第 1 幕：開場吸睛與實體硬體展示（`0:00 – 0:25`）
- **畫面**：顯示硬體接線實拍（`venus` PCAN-USB FD → 雙絞線＋兩端 120Ω → MKS CANable V2.0 Pro → Raspberry Pi 4B 跑 QNX 8.0），接著切到架構圖。
- **中文重點**：點出車用 CAN Bus 安全風險，介紹 **QNX-CAN-Guard** 是跑在真實硬體與 **QNX OS 8.0** 上的自癒型車用 CAN 安全守門員。
- **英文講稿（可唸或做字幕）**：
  > "Modern vehicles rely on CAN bus for critical control, yet a single compromised ECU or crashed driver can jeopardize safety. Hi, I'm Jeffrey, and this is **QNX-CAN-Guard** — a self-healing vehicle CAN safety monitor running on **QNX OS 8.0** on a Raspberry Pi 4B with real physical CAN bus hardware."

### 第 2 幕：QNX 微核心隔離架構（`0:25 – 0:50`）
- **畫面**：架構圖特寫 3 個獨立 user-space 行程：`can_rx_drv` →（`MsgSend` IPC）→ `can_guard_resmgr`（`/dev/can_guard`）← `ha_supervisor`（高即時優先權）。
- **中文重點**：強調與單一巨核心不同，驅動、安全決策核心、容錯監控完全拆開在獨立行程，用 QNX 原生 `MsgSend` 與 POSIX Resource Manager 串聯。
- **英文講稿**：
  > "Instead of putting everything into a monolithic kernel, QNX-CAN-Guard splits the system into isolated user-space processes: `can_rx_drv` parses SLCAN frames from `/dev/serusb1` and forwards them via native QNX `MsgSend` IPC to `can_guard_resmgr` — a POSIX Resource Manager mounted at `/dev/can_guard`. Meanwhile, a high-priority `ha_supervisor` watches the driver for faults."

### 第 3 幕：正常行車基線監控（`0:50 – 1:10`）
- **畫面**：左右分割終端機。`pc_ecu_sim.py` 穩定以 20 msg/s 送出 500 kbps 真實封包；右側 `guard_cli` 顯示綠燈 **`NORMAL`**、`60 km/h`、`Gear D`、`2200 RPM`、`Door: LOCKED` 與初始 `Active PID`。
- **中文重點**：展示 500 kbps 實體 CAN 收發穩定運作，`guard_cli` 只需標準 POSIX `open/read` 讀取 `/dev/can_guard`。
- **英文講稿**：
  > "Here is the live system over a 500 kbps physical CAN bus. Our Linux host simulates normal highway driving at 60 km/h in Drive. On the right, `guard_cli` simply opens and reads `/dev/can_guard` via standard POSIX calls, showing a steady 20 messages per second and green `NORMAL` status."

### 第 4 幕：4 大車用攻擊即時攔截（`1:10 – 1:55`）
- **操作順序**（每次按鍵間隔約 3～4 秒，讓觀眾看清楚紅燈與事件紀錄）：
  1. 左上按 **`3`**（送出解鎖 `0x200`）→ 右側跳紅燈 **`SAFE_LOCK`**，車門維持 `LOCKED`。
  2. 左上按 **`5`**（車速偽造 210 km/h）→ 右側跳 **`SPOOF_ALERT`**，車速表仍穩守 `~60 km/h`。
  3. 左上按 **`6`**（未授權 ID `0x666`）→ 右側跳 **`UNKNOWN_ID`**。
  4. 左上按 **`7`**（80 筆 Flood DoS）→ 右側跳 **`FLOOD_ALERT`**（速率衝破 50 msg/s）；等 5 秒無攻擊後，狀態燈自動回復綠燈 **`NORMAL`**，累計攔截數完整保留。
- **英文講稿**：
  > "Now let's inject four real-world CAN attacks. First, sending a door-unlock command while driving at 60 km/h — instantly blocked as `SAFE_LOCK`. Second, a speed spoofing jump to 210 km/h — rejected by our plausibility check without corrupting the dashboard. Third, an unauthorized CAN ID `0x666` — blocked by the whitelist. Fourth, a CAN flood burst — caught immediately above 50 messages per second, and once the bus calms down, the status banner cleanly returns to `NORMAL` while preserving full audit counts."

### 第 5 幕：壓軸亮點 — 微核心 1 毫秒自癒（`1:55 – 2:30`）
- **操作**：在左下 Pi 4B 視窗按下 Enter 執行 **`sudo slay -9 can_rx_drv`**（可間隔 3 秒連殺 2 次，證明每次都穩在 ~1 ms！）。
- **畫面重點**：把注意力引導到右側 `[Microkernel Self-Healing]` 區塊：
  - `Driver Restarts`：`0 -> 1 -> 2`
  - `Active PID` 瞬間換成新 PID
  - `Last Recovery`：**`1.08 ms` / `1.17 ms`**
  - `Total Frames` 完全沒歸零、`Rate` 維持 `20 msg/s`、`/dev/can_guard` 毫髮無傷！
- **英文講稿**：
  > "Now for the true power of the QNX microkernel. What happens if our CAN driver crashes catastrophically? Let's forcibly kill it with `sudo slay -9 can_rx_drv`. Watch the right panel: `ha_supervisor` detects the fault and respawns a fresh driver PID in **just 1.1 milliseconds**! Notice that `/dev/can_guard` never went down, zero safety state or frame counters were lost, and 20 messages per second resumed seamlessly."

### 第 6 幕：結語與 Codelab 推薦（`2:30 – 2:45`）
- **畫面**：快速帶過 GitHub Repo 結構與 `docs/CODELAB_RPI4_QNX8.md` 教學文件。
- **英文講稿**：
  > "All source code, Makefile, and a complete step-by-step Raspberry Pi 4B QNX 8.0 Codelab — including how we loaded `devc-serusb` in user space without rebuilding the kernel — are open-source in our GitHub repository. Thanks for watching!"
