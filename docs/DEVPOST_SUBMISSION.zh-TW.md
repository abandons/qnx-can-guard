# Devpost 投稿文案草稿（繁體中文對照版）— QNX-CAN-Guard

> [English](DEVPOST_SUBMISSION.md) | [繁體中文對照版](DEVPOST_SUBMISSION.zh-TW.md)
>
> 本檔案為 **QNX Global Hackathon 2026** Devpost 投稿欄位的繁體中文對照稿；待 v2.0 實測與 3 分鐘影片完成後，補上最終 Benchmark 數據與 YouTube 連結即可直接複製英文版貼上投稿。

---

## 專案名稱（Project Name）
**QNX-CAN-Guard**

## 一句話簡介（Tagline）
跑在 Raspberry Pi 4B ＋ QNX OS 8.0 ＋ 實體 CAN Bus 上的自癒型車用 CAN 安全政策仲裁與監控原型，具備微核心行程隔離、`/dev/can_guard` Resource Manager 與 ~1.1 毫秒驅動自癒能力。

## 主報類別與鎖定特別獎
- **主報類別**：Automotive and Mobility（車用與移動科技）
- **鎖定特別獎**：Best Use of QNX-specific Technologies ＋ Best Codelab or Tutorial

---

## 1. 開發動機（Inspiration）
現代車輛仰賴 CAN Bus 傳遞關鍵遙測與控制指令，但傳統 CAN 缺乏原生驗證機制，容易受到偽造指令、異常車速注入與匯流排洪泛影響。同樣關鍵的是**軟體故障隔離**：當底層 CAN 驅動因異常封包發生崩潰或卡死時，單一巨核心架構容易連帶影響整個安全監控管線。

因此我們打造了 **QNX-CAN-Guard**，在真實實體 CAN 硬體上示範 **QNX OS 8.0** 如何同時解決這兩個問題：將不可信的匯流排 I/O 隔離在使用者空間驅動行程、將確定性安全政策引擎封裝為 POSIX Resource Manager（`/dev/can_guard`），並透過高優先權守護行程實現毫秒級自動復原。

## 2. 系統功能（What It Does）
在隔離的 500 kbps 實體 CAN 測試平台（**Linux 主機＋PCAN-USB FD** ↔ **雙絞線＋兩端 120 Ω 終端電阻** ↔ **Raspberry Pi 4B QNX OS 8.0＋MKS CANable V2.0 Pro S**）上，QNX-CAN-Guard 作為 **CAN 安全政策仲裁與異常監控原型**運作：

1. **即時車況遙測與安全政策檢查**：
   - **白名單檢查（`UNKNOWN_ID`）**：即時丟棄非授權 CAN ID（如 `0x666`）。
   - **行駛中非法解鎖防護（`SAFE_LOCK`）**：非 P 檔或車速 `≥ 5.0 km/h` 時拒絕解鎖請求（`0x200`）。
   - **車速物理合理性檢查（`SPOOF_ALERT`）**：拒收物理上不合理的單筆車速跳變（`> 25.0 km/h`，如 `58.5 -> 210.0 km/h`），保護儀表數據不受污染。
   - **匯流排流量異常偵測（`FLOOD_ALERT`）**：1 秒滑動視窗即時抓出異常洪泛（v1.0 `> 50 msg/s`，v2.0 細分為 Per-CAN-ID 門檻），停止異常 5 秒後狀態燈自動回復 `NORMAL` 並保留累計統計。
2. **POSIX Resource Manager 介面（`/dev/can_guard`）**：
   - 任何外部監控工具（`guard_cli` 或直接 `cat /dev/can_guard`）皆可透過標準 POSIX `open()`/`read()` 存取即時車況、安全事件與自癒指標。
3. **微核心毫秒級自癒（`ha_supervisor`）**：
   - 以提升後的即時優先權監控 `can_rx_drv`。現場強制終止驅動（`sudo slay -9 can_rx_drv`）時，`ha_supervisor` 於 **~1.1 毫秒**內建立新驅動行程（v1.0 以 `CLOCK_MONOTONIC` 實測 `1.08 ms` 與 `1.17 ms`）；重啟期間 `/dev/can_guard` 毫髮無傷，累計幀數、警報計數與事件紀錄完全未重置。

## 3. 建置方式（How We Built It）
- **交叉編譯**：於 x86_64 Linux Mint 主機使用 QNX SDP 8.0（`qcc -Vgcc_ntoaarch64le`），目標平台為官方 Raspberry Pi 4B QNX 8.0 Quick Start Image。
- **使用者空間 USB 驅動動態載入**：不重編 Kernel，直接將 SDP 8.0 內建的 `aarch64le/sbin/devc-serusb` 複製上板並指定 `vid=0x16d0,did=0x117e,module=cdcm` 啟動，立刻取得 `/dev/serusb1`。
- **隔離多行程架構**：`can_rx_drv`（SLCAN 解析＋原生 `MsgSend`）→ `can_guard_resmgr`（`resmgr_attach`＋`message_attach` 掛載 `/dev/can_guard`）← `ha_supervisor`（高即時優先權監控與 `posix_spawn` 復原），搭配 `guard_cli`（5 Hz ANSI 儀表板）與 Linux 端 `pc_ecu_sim.py`（SocketCAN 模擬器）。

## 4. 遇到的挑戰與解法（Challenges We Ran Into）
1. **Quick Start Image 預設未內建 `devc-serusb`**：直接從 SDP 8.0 target 目錄複製 user-space 執行檔動態啟動，反成為展示 QNX 微核心彈性的最佳案例。
2. **QNX 8.0 RPi 4 Wi-Fi 設定檔路徑**：透過 `sudo pidin ar` 查出 `wpa_supplicant` 實際讀取 `/data/var/etc/settings/wpa_supplicant.conf`（非 `/boot/`）。
3. **Resource Manager `io_read()` 細節**：正確將 `RESMGR_OCB_T *` 轉型為 `iofunc_ocb_t *`，並以 `MsgReply()`＋`_RESMGR_NOREPLY` 回覆，避免 `SETIOV` 指向 stack 區域變數。
4. **Shell 相容性**：`qnxsdp-env.sh` 需於 Bash（非 `zsh`）中載入，已完整收錄於 Codelab 協助其他開發者避坑。

## 5. 最引以為傲的成果（Accomplishments）
- **100% 真實實體 CAN Bus 驗證**：PCAN-USB FD 與 Pi 4B QNX 8.0 透過實體雙絞線以 500 kbps 穩定收發 4,000+ 筆封包（`20 msg/s`）。
- **~1.1 毫秒驅動自癒**：實機 `sudo slay -9 can_rx_drv` 兩次復原分別為 `1.08 ms`、`1.17 ms`，且 `/dev/can_guard` 服務不中斷、累計狀態未重置。
- **中英雙語實戰 Codelab**：完整整理每一個實機踩坑與解法（`docs/CODELAB_RPI4_QNX8.md`）。

## 6. 學習心得與下一步（What We Learned & What's Next）
- 深刻體會 QNX 微核心如何優雅分離驅動、IPC 與 POSIX 裝置介面，並堅持嚴謹的工程邊界（明確區分單匯流排仲裁原型與雙網段硬體閘道器、透明拆解自癒延遲定義）。
- **v2.0 演進方向**：導入 `0x2xx → 0x4xx` 雙向仲裁協定（含 `seq` 與完整 `reason_code`）、Synthetic UWB 測距政策模擬（3 秒一次性 TTL 授權）、`sudo slay -s STOP` Hang 凍結偵測與 10+ 次 `Min/Median/Max` Benchmark，未來可加裝第二張 CAN 介面升級為雙網段實體 Security Gateway。
