# Devpost 投稿文案草稿（繁體中文對照版）— QNX-CAN-Guard v2.0

> [English](DEVPOST_SUBMISSION.md) | [繁體中文對照版](DEVPOST_SUBMISSION.zh-TW.md)
>
> 本檔案為 **QNX Global Hackathon 2026** Devpost 投稿欄位的繁體中文對照稿；待在 Pi 4B 跑完 `bench_self_heal.sh 10 3` 與錄製 3 分鐘影片後，補上 `[TODO]` 基準數據與 YouTube 連結即可直接貼上英文版投稿。

---

## 專案名稱（Project Name）
**QNX-CAN-Guard**

## 一句話簡介（Tagline）
跑在 Raspberry Pi 4B ＋ QNX OS 8.0 ＋ 實體 CAN Bus 上的自癒型車用 CAN 安全政策雙向仲裁原型，具備 `/dev/can_guard` Resource Manager、兩階段模擬 UWB 憑證與 Crash ＋ 600 ms Hang 自動復原能力。

## 主報類別與鎖定特別獎
- **主報類別**：Automotive and Mobility（車用與移動科技）
- **鎖定特別獎**：Best Use of QNX-specific Technologies ＋ Best Codelab or Tutorial

---

## 1. 開發動機（Inspiration）
現代車輛仰賴 CAN Bus 傳遞關鍵遙測與控制指令，但傳統 CAN 缺乏原生驗證，容易受到偽造指令、重放攻擊、異常車速注入與匯流排洪泛影響。同樣關鍵的是**軟體故障隔離**：當底層 CAN 驅動因異常封包崩潰或靜默卡死時，單一巨核心架構容易連帶癱瘓整個安全監控管線。

我們打造 **QNX-CAN-Guard**，在真實實體 CAN 硬體上示範 **QNX OS 8.0** 如何同時解決這兩個問題：將不可信的匯流排 I/O 隔離於使用者空間驅動、將確定性安全政策與仲裁引擎封裝為 POSIX Resource Manager（`/dev/can_guard`），並由高優先權守護行程同時處理 Crash 與 Hang 自癒。

## 2. 系統功能（What It Does）
在隔離的 500 kbps 實體 CAN 測試平台（**Linux 主機＋PCAN-USB FD** ↔ **雙絞線＋兩端 120 Ω 終端電阻** ↔ **Raspberry Pi 4B QNX OS 8.0＋MKS CANable V2.0 Pro S**）上運作：

1. **雙向 CAN 安全政策仲裁（`0x200`/`0x210` → `0x400`/`0x410`）**：
   - 同步評估指令並將 `ALLOW`/`DENY` 與標準 `reason_code`（`0x00–0x09`）回傳實體 CAN Bus；Host 模擬車門執行器僅在收到 `0x400 ALLOW` 時解鎖。
   - Per-CAN-ID 交易序號 `seq`（支援 `0xFF → 0x00` 自然回繞）防重放（`REASON_DUP_SEQ`）。
2. **兩階段模擬 UWB 授權與遙測 Fail-Safe**：
   - `0x210` 驗證模擬距離（`≤ 300 cm`）、近距 RSSI 一致性（`≤ 150 cm & ≥ -85 dBm`）與 `auth_flag == 1`，核發**一次性 3.0 秒 TTL 憑證**，於 `0x200 UNLOCK` 核准後立即消費。
   - **1,000 ms 遙測新鮮度 Fail-Safe**：`0x100` 缺漏或逾時一律拒絕解鎖（`REASON_TELEMETRY_STALE`），但 `LOCK` 無條件放行。
3. **物理合理性、白名單與 Per-ID 限流**：
   - 拒收超速（`> 220 km/h`）、非法檔位或 2 秒內跳變 `> 25 km/h`（`SPOOF_ALERT`）。
   - 未知 ID 靜默丟棄（不回 `0x4xx` 防反射放大）；Per-ID 1 秒滑動視窗限流（`> 25/s` 遙測、`> 10/s` 指令／未知）搭配 `≤ 2/s` DENY 回覆節流，靜默 5 秒自動回復 `NORMAL`。
4. **微核心 Crash ＋ Hang 雙重自癒（`ha_supervisor`）**：
   - 結合 `SIGCHLD` self-pipe（維持 ~1 ms Crash 復原）與 `200 ms` 心跳管線（`600 ms` Hang 偵測，可由 `sudo slay -s STOP can_rx_drv` 實測）。
   - 以 `CLOCK_MONOTONIC` 量測三段式延遲（`Spawn`、`Driver Ready`、`E2E RX`），重啟期間 `/dev/can_guard` 全程在線且累計狀態零遺失。

## 3. 建置方式（How We Built It）
- **交叉編譯與本機單元測試**：使用 QNX SDP 8.0（`qcc -Vgcc_ntoaarch64le`）編譯，並將純 C99 政策引擎抽離至 `qnx/common/guard_policy.c`，透過 `make -C qnx test`（`-Wall -Wextra -Werror`）於本機完整驗證 6 大測試群組。
- **使用者空間 USB 驅動動態載入**：直接自 SDP 8.0 複製 `aarch64le/sbin/devc-serusb` 上板啟動（`vid=0x16d0,did=0x117e,module=cdcm`），免重編 Kernel 即掛出 `/dev/serusb1`。
- **隔離多行程架構**：`can_rx_drv`（`poll()` 驅動＋`200 ms` 心跳＋雙向 `MsgSend`/`MsgReply`）↔ `can_guard_resmgr`（`/dev/can_guard`）← `ha_supervisor`（Crash/Hang 監控與 `bench_self_heal.sh` 壓測），搭配 `guard_cli` 與 `host/pc_ecu_sim.py`。

## 4. 遇到的挑戰與解法（Challenges We Ran Into）
1. **Quick Start Image 預設未內建 `devc-serusb`**：直接複製 SDP 8.0 user-space 執行檔動態啟動，反成為展示 QNX 微核心彈性的最佳案例。
2. **QNX 8.0 RPi 4 Wi-Fi 設定路徑**：透過 `sudo pidin ar` 查出實際讀取 `/data/var/etc/settings/wpa_supplicant.conf`。
3. **Resource Manager `io_read()` 細節**：正確轉型 `RESMGR_OCB_T *` 並採 `MsgReply()`＋`_RESMGR_NOREPLY`。
4. **同時兼顧 ~1 ms Crash 與 600 ms Hang 偵測**：以非阻塞 `SIGCHLD` self-pipe 與心跳管線共用 `poll()`，不增加輪詢延遲即可同時精準攔截兩種故障。

## 5. 最引以為傲的成果（Accomplishments）
- **100% 真實實體 CAN Bus 驗證**：PCAN-USB FD 與 Pi 4B QNX 8.0 以 500 kbps 穩定收發 4,000+ 筆封包（`20 msg/s`）。
- **可重現自癒基準數據**：
  - v1.0 `sudo slay -9 can_rx_drv`：`1.08 ms`、`1.17 ms` 復原且零狀態重置。
  - v2.0 `bench_self_heal.sh 10 3`（Pi 4B QNX 8.0）：`[TODO：實機跑完填入 Crash 與 Hang 的 Min/Median/Max]`。
- **完整中英雙語工程文件**：含 6 組本機單元測試、v2.0 正式協定規格書與中英雙語 RPi 4B QNX 8.0 實戰 Codelab。

## 6. 學習心得與下一步（What We Learned & What's Next）
- 深刻體會 QNX 微核心如何優雅分離驅動、同步 IPC 與 POSIX 裝置介面，並堅持透明的工程邊界與三段式延遲定義。
- **後續演進**：擴充第二張實體 CAN 介面升級為雙隔離網段硬體 Security Gateway、導入 AUTOSAR SecOC（AES-CMAC），以及介接真實 IEEE 802.15.4z UWB 測距模組（如 NXP NCJ29D6）。
