# 實戰教學（Codelab）：在 Raspberry Pi 4B + QNX OS 8.0 打造自癒型車用 CAN 安全守門員

> [English](CODELAB_RPI4_QNX8.md) | [繁體中文對照版](CODELAB_RPI4_QNX8.zh-TW.md)
>
> **難度**：中階嵌入式／車用系統開發
> **預計耗時**：60–90 分鐘
> **本教學你會學到**：
> 1. 在 Linux 主機安裝 QNX SDP 8.0 並燒錄 Raspberry Pi 4B Quick Start Image。
> 2. **不重編 Kernel**，直接在 QNX 使用者空間動態載入 USB 序列埠驅動 `devc-serusb`。
> 3. 完成 500 kbps 實體 CAN Bus 接線與驗證（`PCAN-USB FD` ↔ `MKS CANable V2.0 Pro S`）。
> 4. 運用 QNX 微核心獨有技術：**Resource Manager（`/dev/can_guard`）**、**原生 `MsgSend()` IPC** 與 **~1 毫秒自動復原**。

---

## 1. 硬體與主機需求

- **Target 開發板**：Raspberry Pi 4 Model B ＋ microSD 卡（≥ 32 GB）＋ 5V/3A 電源
- **Target CAN 介面**：MKS CANable V2.0 Pro S（出廠 SLCAN / USB CDC-ACM 韌體，`VID:PID = 0x16d0:0x117e`）
- **開發主機**：x86_64 Linux（實測環境：Linux Mint 22.3 / Ubuntu 24.04）安裝 `QNX SDP 8.0`
- **Host CAN 介面**：PCAN-USB FD（或任意支援 Linux SocketCAN 的介面卡）
- **實體線材**：`CAN_H`、`CAN_L` 雙絞線 ＋ `GND` ＋ **兩端皆開啟 120 Ω 終端電阻**

![實體 CAN Bus 測試平台接線實拍](assets/hardware-setup-pcan-canable-rpi4.jpg)

| 訊號 | PCAN DB9 腳位 | MKS CANable 端子 |
| :--- | :---: | :---: |
| **CAN_H** | Pin 7 | `CANH` |
| **CAN_L** | Pin 2 | `CANL` |
| **GND** | Pin 3 | `GND` |

---

## 2. 安裝 QNX SDP 8.0 與燒錄 Raspberry Pi 4B

1. 登入 [myQNX](https://www.qnx.com/)，確認 **QNX SDP 8.0 Non-Commercial** 授權已完成 Accept / Deploy。
2. 在 x86_64 Linux 主機安裝 **QNX Software Center (QSC)**，並安裝：
   - `QNX Software Development Platform 8.0`（`com.qnx.qnx800`）
   - `Quick Start Target Image for Raspberry Pi 4`（`com.qnx.qnx800.quickstart.rpi4`）
3. 將解壓出的 `.img` 透過 Raspberry Pi Imager（選 **Use Custom**，**勿**套用 Linux OS 客製化）或 `dd` 燒錄至 microSD 卡。

> **踩坑筆記 #1：`zsh` 載入 `qnxsdp-env.sh` 會失敗**
> QNX 環境腳本依賴 Bash 語法。若你的預設 Shell 是 `zsh`，請統一包在 `bash -c 'source .../qnxsdp-env.sh && ...'` 裡執行。

---

## 3. Pi 4B 開機與網路設定

插入 microSD 卡開機後確認 SSH 連線（`qnxuser@<PI4_IP>`）。

> **踩坑筆記 #2：QNX 8.0 真正讀取 `wpa_supplicant.conf` 的路徑**
> 這版 RPi 4 Quick Start Image 的 `wpa_supplicant` 實際讀取的是 **`/data/var/etc/settings/wpa_supplicant.conf`**（而不是 `/boot/wpa_supplicant.conf`）。
> 可透過 `sudo pidin ar | grep wpa` 確認系統實際載入參數。將 Wi-Fi 設定複製過去並重開機（`sudo shutdown`）後，`ifconfig bcm0` 就會顯示 `status: associated`。

---

## 4. 在使用者空間動態載入 `devc-serusb`（免重編 Kernel！）

將 MKS CANable V2.0 Pro S 插上 Pi 4B USB 後檢查：

```sh
usb | grep -iE "CANable|16d0|117e"
ls -l /dev/ser*
```

> **踩坑筆記 #3：Quick Start Image 預設未內建 `devc-serusb`**
> QNX USB Stack 抓得到 `0x16d0:0x117e`，但 `/dev/` 下沒有 `/dev/serusb1`。
> **QNX 微核心的最大優勢**：不用像 Linux 動輒重編 Kernel 或 Kernel Module，QNX 的驅動程式本身就是一般的 user-space 執行檔！直接從 Linux 主機的 SDP 8.0 target 目錄複製過去執行即可：

在 Linux 主機傳送官方編好的 `aarch64le` 驅動：

```bash
scp /share/develop/dev-tools/qnx800/target/qnx/aarch64le/sbin/devc-serusb qnxuser@<PI4_IP>:~/qnx-can-guard/bin/
```

在 Pi 4B（QNX 8.0）指定 `VID:PID` 與 CDC-ACM 模組啟動：

```sh
sudo ~/qnx-can-guard/bin/devc-serusb -d vid=0x16d0,did=0x117e,module=cdcm -e -F -S
ls -l /dev/serusb*
```

馬上就會看到 `crw-rw-rw- ... /dev/serusb1` 出現！

---

## 5. 驗證 500 kbps 實體 CAN 通訊

1. **在 Pi 4B（QNX 8.0）**：切換 `/dev/serusb1` 為 raw mode、設定 500 kbps（`S6`）並開啟監聽：

```sh
stty +raw -echo < /dev/serusb1 && printf 'C\rS6\rO\r' > /dev/serusb1 && cat /dev/serusb1
```

2. **在 Linux 主機**：啟動 SocketCAN `can0`（500 kbps）並發送測試封包：

```bash
sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0
cansend can0 123#1122334455667788
```

3. **QNX 預期輸出**：

```text
t12381122334455667788
```

確認收到後，在 QNX 端按 `Ctrl+C` 結束監聽。

---

## 6. 單元測試、交叉編譯並部署 QNX-CAN-Guard

### 先執行本機單元測試（選配，macOS / Linux）

```bash
git clone https://github.com/abandons/qnx-can-guard.git
cd qnx-can-guard
make -C qnx test
```

6 組安全政策與 SLCAN 編解碼單元測試以 `-std=c99 -Wall -Wextra -Werror` 編譯執行，驗證雙向仲裁、一次性 UWB 憑證 TTL、遙測 Fail-Safe、Per-ID 限流與三段式自癒狀態保留。

### 在 Linux 主機交叉編譯（QNX SDP 8.0）

```bash
bash -c 'source /share/develop/dev-tools/qnx800/qnxsdp-env.sh && make -C qnx'
```

確認 4 支產物皆為 `ARM aarch64` QNX 執行檔（`interpreter /usr/lib/ldqnx-64.so.2`），連同啟動與壓測腳本傳送至 Pi 4B：

```bash
scp qnx/build/can_guard_resmgr qnx/build/can_rx_drv qnx/build/ha_supervisor qnx/build/guard_cli \
    qnx/run_guard.sh qnx/bench_self_heal.sh qnxuser@<PI4_IP>:~/qnx-can-guard/bin/
```

### QNX 微核心四行程架構總覽（v2.0）

| 行程名稱 | 職責 | 採用的 QNX 核心技術 |
| :--- | :--- | :--- |
| `can_guard_resmgr` | v2.0 安全政策與仲裁引擎（`guard_policy.c`） | **Resource Manager**（`resmgr_attach` 掛載 `/dev/can_guard` ＋ `message_attach`） |
| `can_rx_drv` | `poll()` SLCAN 雙向收發 ＋ 200 ms 心跳 | **原生同步 IPC**（`MsgSend`/`MsgReply` 直接攜帶 `0x400`/`0x410` 回傳封包） |
| `ha_supervisor` | Crash（`SIGCHLD`）＋ 600 ms Hang 自動重啟 | **即時優先權**（`sched_setscheduler`）＋ `posix_spawn` ＋ `CLOCK_MONOTONIC` |
| `guard_cli` | 即時 ANSI 彩色終端儀表板 | 標準 POSIX `open()` / `read()` 讀取 `/dev/can_guard` |

> **踩坑筆記 #4：`io_read()` 中的 `RESMGR_OCB_T` 與 Stack Buffer**
> 在 QNX Resource Manager 中，若未先定義 `RESMGR_OCB_T`，預設為 `void`，記得轉型為 `iofunc_ocb_t *`；且回覆讀取資料時不要把 `SETIOV` 指向函式內的區域 stack 陣列，改用 `MsgReply()` ＋ `return _RESMGR_NOREPLY;` 最安全。

---

## 7. 執行實機政策仲裁與微核心自癒測試

1. **終端 1（Pi 4B QNX）** — 啟動 Resource Manager ＋ Supervisor ＋ 驅動：

```sh
~/qnx-can-guard/bin/run_guard.sh /dev/serusb1
```

2. **終端 2（Pi 4B QNX）** — 開啟即時儀表板：

```sh
~/qnx-can-guard/bin/guard_cli
```

3. **終端 3（Linux 主機）** — 啟動車端 ECU 與車門執行器模擬器：

```bash
python3 host/pc_ecu_sim.py
```

4. **依序測試雙向仲裁與各項安全規則**：
   - 按 **`4`**（60 km/h D 檔強行解鎖）→ 收到 `0x400 DENY (REASON_UNSAFE_VEHICLE_STATE)`，模擬車門維持 `LOCKED`
   - 按 **`2`**（停車 P 檔）→ 按 **`7`**（模擬 UWB 中繼 `120 cm, -95 dBm`）→ `0x410 DENY (REASON_UWB_RSSI_MISMATCH)`
   - 按 **`3`**（合法 UWB 授權 `120 cm, -55 dBm, flag=1`）→ `0x410 ALLOW`（核發 3.0 秒一次性憑證）
   - 按 **`4`**（解鎖車門）→ `0x400 ALLOW`，執行器切為 `UNLOCKED`，憑證立即消費
   - 按 **`6`**（重放上一筆 `0x200`）→ `0x400 DENY (REASON_DUP_SEQ)`
   - 按 **`8`**（車速偽造 210 km/h）、**`9`**（未知 ID `0x666`）、**`0`**（Per-ID Flood）、**`t`**（遙測過期 Fail-Safe）

5. **壓軸測試：微核心 Crash ＋ Hang 自癒與自動化壓測**（終端 4，Pi 4B QNX）：

```sh
# 單次 Crash 測試
sudo slay -9 can_rx_drv

# 單次 Hang（凍結）測試（600 ms 心跳逾時觸發）
sudo slay -s STOP can_rx_drv

# 自動化 10 次 Crash + 3 次 Hang Min/Median/Max 基準測試
~/qnx-can-guard/bin/bench_self_heal.sh 10 3
```

### 實機量測數據（Raspberry Pi 4B + QNX OS 8.0）

| 測試項目 | 實測結果 |
| :--- | :--- |
| 正常 500 kbps CAN 吞吐 | 穩定 `20 msg/s`（連續 4,000+ 筆零遺失） |
| 非法解鎖／車速偽造／未知 ID／Flood 攻擊 | `4 / 4` 即時攔截並記錄事件 |
| 第 1 次 `slay -9 can_rx_drv` 自癒耗時 | **`1.08 ms`**（自動重啟新 PID，安全狀態零遺失） |
| 第 2 次 `slay -9 can_rx_drv` 自癒耗時 | **`1.17 ms`**（穩定確定性毫秒級復原） |

---

## 延伸閱讀

- 完整錄影節奏與中英講稿請見：[3 分鐘 Demo 影片分鏡與講稿](DEMO_SCRIPT.zh-TW.md)
- 可延伸修改 `qnx/can_guard_resmgr/main.c`，加入自訂 DBC 訊號或 GPIO LED 實體警示燈。
