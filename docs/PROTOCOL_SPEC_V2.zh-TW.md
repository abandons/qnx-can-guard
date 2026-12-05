# QNX-CAN-Guard v2.0 — CAN 仲裁協定與安全政策規格書（繁體中文對照版）

> [English](PROTOCOL_SPEC_V2.md) | [繁體中文對照版](PROTOCOL_SPEC_V2.zh-TW.md)
>
> **狀態**：可直接實作之規格書（目標分支：`feat/v2-policy-arbitration`）
> **系統邊界**：於隔離的 500 kbps 實體 CAN 測試匯流排上作為 **CAN 安全政策仲裁與異常監控原型**運作。在單一匯流排拓樸下，QNX 回傳仲裁結果（`0x4xx`），由 Host 端模擬執行器依 `ALLOW`/`DENY` 決定是否解鎖；若要達成物理層轉送前阻斷，需雙隔離網段硬體架構。
> **設計參考依據（Design Lineage）**：本協定為本開源專案**自定之精簡測試協定**（不含任何車廠私有 DBC 或機密規格），設計邏輯借鏡以下車用標準與 Tier-1 實務慣例：
> - **ISO 11898-1**：標準 11-bit CAN 2.0A、`500 kbps` 與雙端 `120 Ω` 終端電阻。
> - **車用功能分層 CAN ID 慣例**：以 `0x1xx`（遙測）、`0x2xx`（CMD）、`0x4xx`（RSP）、`0x6xx`（NTF）區分功能群組，利於硬體過濾器設定與網路矩陣管理。
> - **AUTOSAR SecOC 與 ISO 26262（概念借鏡）**：以 Per-ID 交易序號 `seq` 與 `1,000 ms` 遙測新鮮度逾時體現防重放與 Fail-Safe（預設維持鎖定）原則（量產 SecOC 另須搭配 AES-CMAC 等密碼學認證碼）。
> - **CCC Digital Key / IEEE 802.15.4z（概念借鏡）**：採「先測距授權（`0x210`）→ 再一次性解鎖（`0x200`）」兩階段流程（實車量產系統則由硬體 STS 安全測距與安全元件 SE 提供真實輸入）。

---

## 1. 封包格式、位元組序與交易序號規則

- **傳輸速率**：標準 11-bit CAN 2.0A、`500 kbps`（兩端各 `120 Ω` 終端電阻）。
- **位元組序**：所有多 byte 數值採 **Big-Endian**。
- **交易序號（`seq`）**：
  - `seq`（`uint8_t`, `0x00–0xFF`）採 **Per-CAN-ID 獨立序號空間**（`0x200` 與 `0x210` 各自記錄最後處理的 `last_seq`）。
  - 若收到 `seq == last_seq` → 視為重複請求，回 `DENY (0x02 REASON_DUP_SEQ)`。
  - 允許自然回繞（`0xFF → 0x00`），只要 `seq != last_seq` 即視為新交易。
- **自我發送過濾**：QNX 明確忽略自身發出的 `0x400`、`0x410`（及選配 `0x600`），避免自我觸發 `UNKNOWN_ID`。
- **未知 CAN ID**：非白名單 ID 一律記錄 `UNKNOWN_ID` 並靜默丟棄，**不回覆 `0x4xx`**（防止反射放大）。

---

## 2. CAN 訊息定義表

| CAN ID | 方向 | DLC | Payload 欄位定義（Big-Endian） | 判定與行為 |
| :---: | :---: | :---: | :--- | :--- |
| **`0x100`** | Host → QNX | 3 | `B0..1`：車速（`uint16`, 0.1 km/h）<br>`B2`：檔位（`0=P, 1=R, 2=N, 3=D`） | 超速 `> 220.0 km/h`、檔位 `> 3` 或 2 秒內單筆跳變 `> 25.0 km/h` → 拒收並記 `SPOOF_ALERT` |
| **`0x101`** | Host → QNX | 3 | `B0..1`：轉速（`uint16`, RPM）<br>`B2`：煞車（`0=放開, 1=踩下`） | 有效範圍 `0–8000 RPM` |
| **`0x200`** | Host → QNX | 2 | `B0`：`seq`（`uint8`）<br>`B1`：車門指令（`0=LOCK, 1=UNLOCK`） | 一律回覆 `0x400`。`LOCK` 無條件 `ALLOW`；`UNLOCK` 須遙測新鮮＋P 檔＋車速 `< 5.0 km/h`＋有效 UWB 憑證 |
| **`0x210`** | Host → QNX | 6 | `B0`：`seq`（`uint8`）<br>`B1..2`：模擬距離（`uint16`, cm）<br>`B3`：模擬 RSSI（`int8`, dBm）<br>`B4`：授權旗標（`0/1`）<br>`B5`：保留（`0x00`） | **Synthetic UWB Ranging Policy Input**（模擬輸入，非實車 UWB 晶片），一律回覆 `0x410` |
| **`0x400`** | **QNX → Host** | 4 | `B0`：`seq`<br>`B1`：回顯子命令（`0x00=LOCK, 0x01=UNLOCK`）<br>`B2`：決策（`0=DENY, 1=ALLOW`）<br>`B3`：`reason_code` | Host 模擬車門執行器僅在收到 `ALLOW` 時解鎖 |
| **`0x410`** | **QNX → Host** | 4 | `B0`：`seq`<br>`B1`：固定 `0x10`<br>`B2`：決策（`0=DENY, 1=ALLOW`）<br>`B3`：`reason_code` | 透過 `seq` 與 `0x210` 一對一對應；`ALLOW` 時核發一次性授權憑證 |

---

## 3. 授權狀態生命週期與遙測 Fail-Safe

1. **一次性 UWB 授權憑證（`0x210` → `0x200`）**：
   - `0x210` 通過驗證後，`can_guard_resmgr` 暫存 `uwb_auth_valid = 1`，**有效期限 TTL = `3,000 ms`**（`CLOCK_MONOTONIC`）。
   - 當 `0x200 (UNLOCK)` 核准 `ALLOW` 時，該憑證**立即消費清零**，防止舊 `AUTH_OK` 被後續解鎖重放。
   - 無憑證、已消費或逾時（`> 3,000 ms`）一律回 `0x400 DENY (0x05)`。
2. **遙測新鮮度 Fail-Safe（`0x100`）**：
   - 最新合法車速／檔位有效期限為 **`1,000 ms`**。
   - 若尚未收到 `0x100` 或超過 `1,000 ms` 未更新，系統採 **Fail-Safe**：拒絕所有 `0x200 (UNLOCK)` 並回 `0x400 DENY (0x03 REASON_TELEMETRY_STALE)`，同時記錄於 Audit UI。

---

## 4. Synthetic UWB 原型政策門檻

> **聲明**：以下數值為模擬輸入之**原型政策參數**，非實車校準安全閾值。

收到 `0x210` 時依序檢查：
1. `dlc < 6` → `0x410 DENY (0x01 REASON_ERR_FORMAT)`
2. `auth_flag != 1` → `0x410 DENY (0x08 REASON_UWB_AUTH_FLAG_INVALID)`
3. `dist_cm > 300`（`> 3.0 m`）→ `0x410 DENY (0x06 REASON_UWB_DIST_EXCEEDED)`
4. `dist_cm <= 150 && rssi_dbm < -85`（模擬近距但輔助 RSSI 過弱矛盾）→ `0x410 DENY (0x07 REASON_UWB_RSSI_MISMATCH)`
5. 全數通過 → `0x410 ALLOW (0x00 REASON_OK)` 並核發 3 秒一次性授權憑證。

---

## 5. 完整 `reason_code` 枚舉表（`0x400` 與 `0x410` 共用）

| Code | Enum 名稱 | 說明 |
| :---: | :--- | :--- |
| `0x00` | `REASON_OK` | 核准（`ALLOW`） |
| `0x01` | `REASON_ERR_FORMAT` | DLC 不足、非法欄位值或未知子命令 |
| `0x02` | `REASON_DUP_SEQ` | 同 CAN ID 重複交易序號 `seq` |
| `0x03` | `REASON_TELEMETRY_STALE` | `0x100` 遙測未收到或超過 `1,000 ms`（Fail-Safe） |
| `0x04` | `REASON_UNSAFE_VEHICLE_STATE` | 非 P 檔或車速 `≥ 5.0 km/h` 時嘗試解鎖 |
| `0x05` | `REASON_AUTH_MISSING_OR_EXPIRED` | 無有效 `0x210` 憑證、已消費或超過 `3,000 ms` TTL |
| `0x06` | `REASON_UWB_DIST_EXCEEDED` | 模擬 UWB 距離 `> 300 cm` |
| `0x07` | `REASON_UWB_RSSI_MISMATCH` | 模擬距離 `≤ 150 cm` 但輔助 RSSI `< -85 dBm` |
| `0x08` | `REASON_UWB_AUTH_FLAG_INVALID` | 模擬授權旗標無效（`!= 1`） |
| `0x09` | `REASON_RATE_LIMITED` | 該 CAN ID 超過匯流排流量異常門檻 |

---

## 6. Per-CAN-ID 匯流排流量異常規則

採 1 秒滑動視窗按 CAN ID 分別計數（定位為匯流排流量異常，不宣稱硬體層可識別攻擊者來源）：
- **`0x100` / `0x101`**（正常 10 Hz）：`> 25 msg/s` → 丟棄超額封包並聚合記錄。
- **`0x200` / `0x210`**（事件型指令）：`> 10 msg/s` → 回覆 `DENY (0x09)`（回覆限流 `≤ 2 msg/s` 避免反向洪泛）。
- **未知 ID（合計）**：`> 10 msg/s` → 聚合記錄。
- **解除條件**：連續 **5 秒**所有 ID 低於門檻，狀態燈自動回復 `NORMAL`，累計統計與 Audit Log 完整保留。

---

## 7. 自癒延遲量測與 Hang 凍結偵測規範

所有時間皆以 `CLOCK_MONOTONIC` 於 `500 kbps / 20 msg/s` 基線負載下量測：
1. **`Spawn Call Latency`**：偵測失效 → `posix_spawn()` 返回。
2. **`Driver Ready Latency`**：偵測失效 → 新 `can_rx_drv` 開妥 `/dev/serusb1` 並向 `/dev/can_guard` 完成就緒回報。
3. **`End-to-End RX Recovery`**：偵測失效 → 新 `can_rx_drv` 收到下一筆合法 CAN 封包並送達 `can_guard_resmgr`（同步記錄期間匯流排漏收筆數）。

- **狀態保留定義**：驅動重啟期間，`can_guard_resmgr` 維護的累計幀數、警報總數、審計紀錄與安全政策狀態均未重置。
- **Hang 偵測（於 Raspberry Pi 4B QNX 8.0 端執行）**：
  - `can_rx_drv` 每 `200 ms` 回報進度心跳給 `ha_supervisor`；逾時 `600 ms` 未更新即判定卡死，強制終止並重啟。
  - Crash 測試（QNX）：`sudo slay -9 can_rx_drv`（10–20 次 → 報告 `Min / Median / Max` 與失敗次數）。
  - Hang 測試（QNX）：`sudo slay -s STOP can_rx_drv`（分別報告偵測時間與復原時間）。
