#!/usr/bin/env python3
"""
QNX-CAN-Guard v2.0 — Automotive IVI & Digital Cockpit GUI (Python Qt)

Passively listens on SocketCAN (can0) alongside pc_ecu_sim.py (zero bus conflict)
and automatically switches between:
  1. Digital Key Approach View (Parked): 15m -> <10m Welcome Light -> 1m Unlock radar & car top-down view
  2. Digital Instrument Cluster (Driving): Speedometer, Tachometer, Gear, Door & QNX Security Banner

Supports PySide6, PyQt6, or PyQt5 automatically.
Run with --mock to preview the full animation offline without CAN hardware.
"""

import argparse
import math
import struct
import sys
import threading
import time

# Auto-detect Qt binding (PySide6 -> PyQt6 -> PyQt5)
QT_LIB = None
try:
    from PySide6 import QtCore, QtGui, QtWidgets
    QT_LIB = "PySide6"
except ImportError:
    try:
        from PyQt6 import QtCore, QtGui, QtWidgets
        QT_LIB = "PyQt6"
    except ImportError:
        try:
            from PyQt5 import QtCore, QtGui, QtWidgets
            QT_LIB = "PyQt5"
        except ImportError:
            print("[ERROR] No Qt binding found. Install one of:")
            print("  Ubuntu/Mint: sudo apt install python3-pyqt5")
            print("  pip        : pip install PySide6")
            sys.exit(1)

try:
    import can
except ImportError:
    can = None

CAN_ID_SPEED_GEAR = 0x100
CAN_ID_RPM_BRAKE  = 0x101
CAN_ID_DOOR_CMD   = 0x200
CAN_ID_UWB_AUTH   = 0x210
CAN_ID_DOOR_RSP   = 0x400
CAN_ID_UWB_RSP    = 0x410
CAN_ID_GUARD_NTF  = 0x600

ALERT_NAMES = {
    1: "UNKNOWN_ID",
    2: "SAFE_LOCK",
    3: "SPOOF_ALERT",
    4: "FLOOD_ALERT",
    5: "POLICY_DENY",
}

NTF_REASON_NAMES = {
    0x00: "UNKNOWN_ID",
    0x01: "RESPONSE_SPOOF",
    0x02: "SPEED_JUMP",
    0x03: "INVALID_FORMAT",
    0x04: "BUS_FLOOD",
}

GEAR_NAMES = {0: "P", 1: "R", 2: "N", 3: "D"}
ZONE_NAMES = {0: "DRIVER", 1: "TRUNK", 2: "APPROACH"}

REASON_NAMES = {
    0x00: "OK",
    0x01: "ERR_FORMAT",
    0x02: "DUP_SEQ (Duplicate/Out-of-Order Seq)",
    0x03: "TELEMETRY_STALE (Fail-Safe)",
    0x04: "UNSAFE_VEHICLE_STATE (Blocked While Driving)",
    0x05: "AUTH_MISSING_OR_EXPIRED",
    0x06: "UWB_DIST_EXCEEDED (>3.0m)",
    0x07: "SIMULATED RELAY-RISK DENIED (RSSI_MISMATCH)",
    0x08: "UWB_AUTH_FLAG_INVALID",
    0x09: "RATE_LIMITED (Bus Flood)",
}


def qt_align_center():
    if QT_LIB == "PyQt5":
        return QtCore.Qt.AlignCenter
    return QtCore.Qt.AlignmentFlag.AlignCenter


def qt_antialias():
    if QT_LIB == "PyQt5":
        return QtGui.QPainter.Antialiasing
    return QtGui.QPainter.RenderHint.Antialiasing


def qt_no_pen():
    if QT_LIB == "PyQt5":
        return QtCore.Qt.NoPen
    return QtCore.Qt.PenStyle.NoPen


def qt_dash_line():
    if QT_LIB == "PyQt5":
        return QtCore.Qt.DashLine
    return QtCore.Qt.PenStyle.DashLine


def qt_round_cap():
    if QT_LIB == "PyQt5":
        return QtCore.Qt.RoundCap
    return QtCore.Qt.PenCapStyle.RoundCap


class VehicleState:
    def __init__(self):
        self.lock = threading.Lock()
        self.speed_kmh = 0.0
        self.gear = 0
        self.rpm = 0
        self.brake = 1
        self.door_unlocked = False
        self.pending_door_seq = None
        self.pending_door_expire = 0.0

        # UWB ranging state
        self.has_uwb = False
        self.uwb_dist_m = 15.0
        self.uwb_rssi = -88
        self.uwb_zone = 2  # APPROACH
        self.welcome_light = False
        self.uwb_token_expire = 0.0
        self.last_uwb_ts = 0.0

        # QNX Arbitration banner
        self.banner_level = "OK"  # OK, INFO, WARN, DANGER
        self.banner_text = "QNX-CAN-GUARD v2.0 — SYSTEM PROTECTED (STANDBY)"
        self.banner_expire = 0.0
        self.last_rx_ts = 0.0

    def set_banner(self, level: str, text: str, hold_s: float = 4.5) -> None:
        self.banner_level = level
        self.banner_text = text
        self.banner_expire = time.monotonic() + hold_s

    def process_can(self, arb_id: int, data: bytes) -> None:
        now = time.monotonic()
        with self.lock:
            self.last_rx_ts = now
            if arb_id == CAN_ID_SPEED_GEAR and len(data) >= 3:
                spd_x10, gear = struct.unpack(">HB", data[:3])
                # Ignore upward spoofed jumps (>25 km/h) on IVI display just like QNX does
                if spd_x10 <= 2200 and gear <= 3:
                    new_spd = spd_x10 / 10.0
                    is_park_reset = (gear == 0 and new_spd == 0.0)
                    if is_park_reset or (new_spd - self.speed_kmh) <= 25.0:
                        self.speed_kmh = new_spd
                        self.gear = gear
            elif arb_id == CAN_ID_RPM_BRAKE and len(data) >= 3:
                rpm, brake = struct.unpack(">HB", data[:3])
                if rpm <= 8000:
                    self.rpm = rpm
                    self.brake = 1 if brake else 0
            elif arb_id == CAN_ID_UWB_AUTH and len(data) >= 6:
                _seq, dist_cm, rssi, _flag, zone = struct.unpack(">BHbBB", data[:6])
                dist_m = dist_cm / 100.0
                self.uwb_dist_m = dist_m
                self.uwb_rssi = rssi
                self.uwb_zone = zone
                self.welcome_light = dist_m <= 10.0
                self.has_uwb = dist_m <= 10.0
                if self.has_uwb:
                    self.last_uwb_ts = now
                if 3.0 < dist_m <= 10.0:
                    self.set_banner("INFO", f"WELCOME ZONE (<10m): Owner approaching at {dist_m:.2f} m", 2.5)
            elif arb_id == CAN_ID_UWB_RSP and len(data) >= 4:
                seq, _sub, dec, rsn = data[0], data[1], data[2], data[3]
                rsn_str = REASON_NAMES.get(rsn, f"0x{rsn:02X}")
                if dec == 1:
                    self.uwb_token_expire = now + 3.0
                    self.set_banner("OK", f"QNX 0x410 ALLOW: UWB Auth Verified (3.0s Token Issued)", 3.5)
                elif rsn == 0x07:
                    self.set_banner("DANGER", f"QNX 0x410 DENY: {rsn_str}", 5.0)
                elif rsn != 0x06:  # Don't flash red while owner is just walking >3m
                    self.set_banner("WARN", f"QNX 0x410 DENY (seq=0x{seq:02X}): {rsn_str}", 4.0)
            elif arb_id == CAN_ID_DOOR_CMD and len(data) >= 2:
                self.pending_door_seq = data[0]
                self.pending_door_expire = now + 2.0
            elif arb_id == CAN_ID_DOOR_RSP and len(data) >= 4:
                seq, sub, dec, rsn = data[0], data[1], data[2], data[3]
                rsn_str = REASON_NAMES.get(rsn, f"0x{rsn:02X}")
                seq_valid = (
                    self.pending_door_seq is not None
                    and seq == self.pending_door_seq
                    and now <= self.pending_door_expire
                )
                if not seq_valid:
                    self.set_banner("WARN", f"Ignored unsolicited/stale 0x400 (seq=0x{seq:02X})", 3.5)
                else:
                    self.pending_door_seq = None
                    if dec == 1:
                        if sub == 1:
                            self.door_unlocked = True
                            self.uwb_token_expire = 0.0
                            self.set_banner("OK", "QNX 0x400 ALLOW: Door UNLOCKED (One-Time Token Consumed)", 4.0)
                        elif sub == 0:
                            self.door_unlocked = False
                            self.set_banner("INFO", "QNX 0x400 ALLOW: Door LOCKED", 3.0)
                    else:
                        self.set_banner("DANGER", f"QNX 0x400 DENY (seq=0x{seq:02X}): {rsn_str}", 5.0)
            elif arb_id == CAN_ID_GUARD_NTF and len(data) >= 4:
                alert_type, id_hi, id_lo, sub_rsn = data[0], data[1], data[2], data[3]
                src_id = (id_hi << 8) | id_lo
                alert_str = ALERT_NAMES.get(alert_type, f"ALERT_{alert_type}")
                sub_str = NTF_REASON_NAMES.get(sub_rsn, f"0x{sub_rsn:02X}")
                self.set_banner("DANGER", f"QNX 0x600 {alert_str}: 0x{src_id:03X} ({sub_str})", 4.5)


def ui_font(size: int, bold: bool = False) -> QtGui.QFont:
    f = QtGui.QFont()
    f.setPointSize(size)
    if bold:
        f.setBold(True)
    return f


class StandbyWidget(QtWidgets.QWidget):
    """Low-power Vehicle IVI Standby / Sleep screen before Digital Key wakes the car."""

    def __init__(self, state: VehicleState, parent=None):
        super().__init__(parent)
        self.state = state
        self.setMinimumHeight(290)

    def paintEvent(self, _event):
        p = QtGui.QPainter(self)
        p.setRenderHint(qt_antialias())
        w, h = self.width(), self.height()
        p.fillRect(0, 0, w, h, QtGui.QColor("#050811"))

        # Subtle breathing standby ring
        pulse = 0.5 + 0.5 * math.sin(time.monotonic() * 2.2)
        cx, cy = w * 0.5, h * 0.44
        r = 56 + pulse * 6
        alpha = int(50 + pulse * 90)
        p.setPen(QtGui.QPen(QtGui.QColor(56, 189, 248, alpha), 2.0))
        p.setBrush(QtGui.QColor(15, 23, 42, 160))
        p.drawEllipse(QtCore.QPointF(cx, cy), r, r)

        # Minimal power / lock emblem text
        p.setPen(QtGui.QColor(56, 189, 248, int(150 + pulse * 90)))
        p.setFont(ui_font(15, bold=True))
        p.drawText(QtCore.QRectF(cx - 80, cy - 16, 160, 32), qt_align_center(), "STANDBY")

        p.setPen(QtGui.QColor("#E2E8F0"))
        p.setFont(ui_font(14, bold=True))
        p.drawText(QtCore.QRectF(0, cy + 72, w, 28), qt_align_center(), "VEHICLE IVI STANDBY — DOOR LOCKED")

        p.setPen(QtGui.QColor("#64748B"))
        p.setFont(ui_font(11))
        p.drawText(
            QtCore.QRectF(0, cy + 102, w, 24),
            qt_align_center(),
            "QNX-CAN-Guard Monitoring Bus · Waiting for Owner UWB Digital Key...",
        )
        p.end()


class ApproachRadarWidget(QtWidgets.QWidget):
    """Top-down vehicle + 15m/10m/3m UWB proximity radar view (Parked mode)."""

    def __init__(self, state: VehicleState, parent=None):
        super().__init__(parent)
        self.state = state
        self.setMinimumHeight(290)

    def paintEvent(self, _event):
        p = QtGui.QPainter(self)
        p.setRenderHint(qt_antialias())
        w, h = self.width(), self.height()

        # Background
        p.fillRect(0, 0, w, h, QtGui.QColor("#0B101B"))

        with self.state.lock:
            dist_m = self.state.uwb_dist_m
            rssi = self.state.uwb_rssi
            zone = self.state.uwb_zone
            has_uwb = self.state.has_uwb
            welcome = self.state.welcome_light
            unlocked = self.state.door_unlocked
            token_rem = max(0.0, self.state.uwb_token_expire - time.monotonic())

        cx, cy = w * 0.42, h * 0.52
        max_r = min(w * 0.36, h * 0.44)

        # Concentric distance rings: 15m, 10m (Welcome), 3m (Unlock)
        rings = [
            (1.00, "15m", QtGui.QColor("#24344D"), False),
            (0.67, "10m Welcome", QtGui.QColor("#00D4FF") if welcome else QtGui.QColor("#2A4B63"), True),
            (0.26, "3m Auth", QtGui.QColor("#22C55E") if dist_m <= 3.0 and has_uwb else QtGui.QColor("#26523E"), False),
        ]
        for ratio, label, color, dashed in rings:
            r = max_r * ratio
            pen = QtGui.QPen(color, 1.8)
            if dashed:
                pen.setStyle(qt_dash_line())
            p.setPen(pen)
            p.setBrush(QtGui.QColor(color.red(), color.green(), color.blue(), 18))
            p.drawEllipse(QtCore.QPointF(cx, cy), r, r)
            p.setPen(QtGui.QColor("#8AA4C2"))
            p.setFont(ui_font(9))
            p.drawText(int(cx + r * 0.62), int(cy - r * 0.68), label)

        # Welcome headlight glow (<10m)
        if welcome:
            grad = QtGui.QRadialGradient(cx, cy - 34, 48)
            grad.setColorAt(0.0, QtGui.QColor(0, 229, 255, 160))
            grad.setColorAt(1.0, QtGui.QColor(0, 229, 255, 0))
            p.setPen(qt_no_pen())
            p.setBrush(grad)
            p.drawEllipse(QtCore.QPointF(cx, cy - 34), 46, 30)

        # Stylized top-down car silhouette
        car_w, car_h = 34, 68
        car_rect = QtCore.QRectF(cx - car_w / 2, cy - car_h / 2, car_w, car_h)
        p.setPen(QtGui.QPen(QtGui.QColor("#22C55E") if unlocked else QtGui.QColor("#60A5FA"), 2.2))
        p.setBrush(QtGui.QColor("#1B283E"))
        p.drawRoundedRect(car_rect, 10, 14)

        # Windshield & rear glass
        p.setPen(qt_no_pen())
        p.setBrush(QtGui.QColor(56, 189, 248, 90))
        p.drawRoundedRect(QtCore.QRectF(cx - 12, cy - 18, 24, 12), 4, 4)
        p.drawRoundedRect(QtCore.QRectF(cx - 11, cy + 12, 22, 9), 3, 3)

        # Owner dot position mapped from dist_m (0..15m) & zone
        if has_uwb:
            clamped = min(15.0, max(0.8, dist_m))
            norm = (clamped / 15.0) * max_r
            if zone == 1:  # TRUNK (rear)
                ox, oy = cx, cy + max(42, norm)
            elif zone == 0:  # DRIVER (left door)
                ox, oy = cx - max(28, norm), cy - 4
            else:  # APPROACH (front-left diagonal)
                ox, oy = cx - norm * 0.78, cy - norm * 0.58

            dot_col = QtGui.QColor("#22C55E") if dist_m <= 3.0 else (
                QtGui.QColor("#00E5FF") if dist_m <= 10.0 else QtGui.QColor("#FACC15")
            )
            p.setPen(QtGui.QPen(dot_col, 1.5, qt_dash_line()))
            p.drawLine(QtCore.QPointF(cx, cy), QtCore.QPointF(ox, oy))

            p.setPen(qt_no_pen())
            p.setBrush(QtGui.QColor(dot_col.red(), dot_col.green(), dot_col.blue(), 60))
            p.drawEllipse(QtCore.QPointF(ox, oy), 14, 14)
            p.setBrush(dot_col)
            p.drawEllipse(QtCore.QPointF(ox, oy), 6.5, 6.5)

            p.setPen(QtGui.QColor("#F8FAFC"))
            p.setFont(ui_font(10, bold=True))
            p.drawText(int(ox - 28), int(oy - 14), f"OWNER {dist_m:.1f}m")

        # Right-side status cards
        rx = int(w * 0.74)
        p.setPen(QtGui.QColor("#94A3B8"))
        p.setFont(ui_font(10))
        p.drawText(rx, 46, "SYNTHETIC UWB / KEY STATUS")

        door_txt = "UNLOCKED" if unlocked else "LOCKED"
        door_col = QtGui.QColor("#22C55E") if unlocked else QtGui.QColor("#F87171")
        p.setPen(door_col)
        p.setFont(ui_font(18, bold=True))
        p.drawText(rx, 76, f"DOOR: {door_txt}")

        p.setPen(QtGui.QColor("#E2E8F0"))
        p.setFont(ui_font(12))
        zone_str = ZONE_NAMES.get(zone, "APPROACH") if has_uwb else "NO KEY"
        p.drawText(rx, 114, f"Range : {dist_m:.2f} m" if has_uwb else "Range : --")
        p.drawText(rx, 140, f"RSSI  : {rssi} dBm" if has_uwb else "RSSI  : --")
        p.drawText(rx, 166, f"Zone  : {zone_str}")

        wl_col = QtGui.QColor("#00E5FF") if welcome else QtGui.QColor("#475569")
        p.setPen(wl_col)
        p.drawText(rx, 198, f"Welcome Light : {'ON (<10m)' if welcome else 'OFF'}")

        tok_col = QtGui.QColor("#22C55E") if token_rem > 0 else QtGui.QColor("#64748B")
        p.setPen(tok_col)
        p.drawText(rx, 226, f"UWB Token : {token_rem:.1f}s" if token_rem > 0 else "UWB Token : NONE")
        p.end()


class DrivingClusterWidget(QtWidgets.QWidget):
    """Digital Instrument Cluster (Speedometer + Tachometer + Gear) when engine is driving."""

    def __init__(self, state: VehicleState, parent=None):
        super().__init__(parent)
        self.state = state
        self.setMinimumHeight(290)

    def _draw_gauge(self, p, cx, cy, r, val, max_val, unit, title, accent):
        rect = QtCore.QRectF(cx - r, cy - r, r * 2, r * 2)
        # Track arc (225 deg to -45 deg -> span 270 deg)
        p.setPen(QtGui.QPen(QtGui.QColor("#1E293B"), 14, QtCore.Qt.PenStyle.SolidLine if QT_LIB != "PyQt5" else QtCore.Qt.SolidLine, qt_round_cap()))
        p.drawArc(rect, 225 * 16, -270 * 16)

        ratio = max(0.0, min(1.0, val / max_val))
        span = int(-270 * ratio * 16)
        p.setPen(QtGui.QPen(accent, 14, QtCore.Qt.PenStyle.SolidLine if QT_LIB != "PyQt5" else QtCore.Qt.SolidLine, qt_round_cap()))
        p.drawArc(rect, 225 * 16, span)

        # Center value
        p.setPen(QtGui.QColor("#F8FAFC"))
        p.setFont(ui_font(28, bold=True))
        p.drawText(QtCore.QRectF(cx - r, cy - 26, r * 2, 44), qt_align_center(), f"{int(round(val))}")

        p.setPen(QtGui.QColor("#94A3B8"))
        p.setFont(ui_font(11))
        p.drawText(QtCore.QRectF(cx - r, cy + 20, r * 2, 22), qt_align_center(), unit)
        p.drawText(QtCore.QRectF(cx - r, cy + r - 18, r * 2, 22), qt_align_center(), title)

    def paintEvent(self, _event):
        p = QtGui.QPainter(self)
        p.setRenderHint(qt_antialias())
        w, h = self.width(), self.height()
        p.fillRect(0, 0, w, h, QtGui.QColor("#0B101B"))

        with self.state.lock:
            spd = self.state.speed_kmh
            rpm = self.state.rpm
            gear = self.state.gear
            brake = self.state.brake
            unlocked = self.state.door_unlocked

        r = min(w * 0.21, h * 0.37)
        cy = h * 0.52
        self._draw_gauge(p, w * 0.26, cy, r, spd, 220.0, "km/h", "SPEED", QtGui.QColor("#38BDF8"))
        self._draw_gauge(p, w * 0.74, cy, r, rpm, 8000.0, "RPM", "ENGINE", QtGui.QColor("#22C55E"))

        # Center Gear & Safety Status Column
        cx = w * 0.50
        p.setPen(QtGui.QColor("#94A3B8"))
        p.setFont(ui_font(10))
        p.drawText(QtCore.QRectF(cx - 50, cy - 78, 100, 20), qt_align_center(), "GEAR")

        p.setPen(QtGui.QColor("#00E5FF"))
        p.setFont(ui_font(34, bold=True))
        p.drawText(QtCore.QRectF(cx - 50, cy - 55, 100, 56), qt_align_center(), GEAR_NAMES.get(gear, "?"))

        door_txt = "DOOR: UNLOCKED" if unlocked else "DOOR: SAFE-LOCK"
        p.setPen(QtGui.QColor("#FACC15") if unlocked else QtGui.QColor("#22C55E"))
        p.setFont(ui_font(11, bold=True))
        p.drawText(QtCore.QRectF(cx - 75, cy + 20, 150, 24), qt_align_center(), door_txt)

        brk_txt = "BRAKE: ON" if brake else "BRAKE: OFF"
        p.setPen(QtGui.QColor("#F87171") if brake else QtGui.QColor("#64748B"))
        p.drawText(QtCore.QRectF(cx - 75, cy + 48, 150, 24), qt_align_center(), brk_txt)
        p.end()


class IviWindow(QtWidgets.QMainWindow):
    def __init__(self, state: VehicleState, channel: str, mock: bool):
        super().__init__()
        self.state = state
        self.setWindowTitle(f"QNX-CAN-Guard v2.0 — Vehicle IVI ({'MOCK' if mock else channel})")
        self.resize(820, 420)
        self.setStyleSheet("background-color: #0B101B; color: #F8FAFC;")

        central = QtWidgets.QWidget()
        layout = QtWidgets.QVBoxLayout(central)
        layout.setContentsMargins(12, 10, 12, 10)
        layout.setSpacing(8)

        # Header bar
        hdr = QtWidgets.QHBoxLayout()
        self.mode_lbl = QtWidgets.QLabel("MODE: DIGITAL KEY APPROACH (PARKED)")
        self.mode_lbl.setStyleSheet("font-size: 13px; font-weight: bold; color: #38BDF8;")
        self.src_lbl = QtWidgets.QLabel(f"CAN BUS: {'MOCK SIM' if mock else channel + ' @ 500 kbps'}")
        self.src_lbl.setStyleSheet("font-size: 11px; color: #94A3B8;")
        hdr.addWidget(self.mode_lbl)
        hdr.addStretch()
        hdr.addWidget(self.src_lbl)
        layout.addLayout(hdr)

        # Stacked views: 0 = Standby, 1 = Parked Approach Radar, 2 = Driving Cluster
        self.stack = QtWidgets.QStackedWidget()
        self.standby_view = StandbyWidget(state)
        self.approach_view = ApproachRadarWidget(state)
        self.driving_view = DrivingClusterWidget(state)
        self.stack.addWidget(self.standby_view)
        self.stack.addWidget(self.approach_view)
        self.stack.addWidget(self.driving_view)
        self.stack.setCurrentIndex(0)
        layout.addWidget(self.stack, 1)

        # QNX Arbitration & Safety Alert Banner
        self.banner = QtWidgets.QLabel("QNX-CAN-GUARD v2.0 — SYSTEM PROTECTED")
        self.banner.setAlignment(qt_align_center())
        self.banner.setFixedHeight(42)
        layout.addWidget(self.banner)

        self.setCentralWidget(central)

        self.timer = QtCore.QTimer(self)
        self.timer.timeout.connect(self.refresh_ui)
        self.timer.start(80)  # ~12.5 Hz smooth refresh

    def refresh_ui(self):
        now = time.monotonic()
        with self.state.lock:
            is_driving = (self.state.gear != 0) or (self.state.speed_kmh > 0.5)
            if (not is_driving and self.state.has_uwb and
                    self.state.last_uwb_ts > 0 and (now - self.state.last_uwb_ts) > 6.0):
                self.state.has_uwb = False
                self.state.welcome_light = False
            has_uwb = self.state.has_uwb
            if self.state.banner_expire > 0 and now > self.state.banner_expire:
                self.state.banner_level = "OK"
                self.state.banner_text = "QNX-CAN-GUARD v2.0 — SYSTEM PROTECTED"
                self.state.banner_expire = 0.0
            level = self.state.banner_level
            text = self.state.banner_text

        if is_driving:
            self.stack.setCurrentIndex(2)
            self.mode_lbl.setText("MODE: DIGITAL INSTRUMENT CLUSTER (DRIVING)")
        elif has_uwb:
            self.stack.setCurrentIndex(1)
            self.mode_lbl.setText("MODE: SYNTHETIC UWB APPROACH (AWAKE)")
        else:
            self.stack.setCurrentIndex(0)
            self.mode_lbl.setText("MODE: IVI STANDBY (SLEEP)")

        colors = {
            "OK":     ("#064E3B", "#22C55E", "#ECFDF5"),
            "INFO":   ("#0C4A6E", "#38BDF8", "#F0F9FF"),
            "WARN":   ("#713F12", "#FACC15", "#FEFCE8"),
            "DANGER": ("#7F1D1D", "#EF4444", "#FEF2F2"),
        }
        bg, border, fg = colors.get(level, colors["OK"])
        self.banner.setText(text)
        self.banner.setStyleSheet(
            f"background-color: {bg}; border: 2px solid {border}; border-radius: 6px; "
            f"color: {fg}; font-size: 13px; font-weight: bold; padding: 4px;"
        )
        self.stack.currentWidget().update()


def can_listener_thread(state: VehicleState, channel: str, stop_ev: threading.Event):
    if can is None:
        print("[ERROR] python-can is not installed.")
        return
    try:
        bus = can.interface.Bus(
            interface="socketcan",
            channel=channel,
            receive_own_messages=True,
        )
    except Exception as exc:
        print(f"[ERROR] Failed to open SocketCAN {channel}: {exc}")
        return

    while not stop_ev.is_set():
        try:
            msg = bus.recv(timeout=0.2)
        except Exception:
            continue
        if msg is not None and not msg.is_extended_id:
            state.process_can(msg.arbitration_id, bytes(msg.data))
    bus.shutdown()


def mock_demo_thread(state: VehicleState, stop_ev: threading.Event):
    """Offline visual preview loop matching the exact v2.0 demo story."""
    while not stop_ev.is_set():
        # 0. Standby (Sleep) for 2.5s before any UWB / test starts
        with state.lock:
            state.has_uwb = False
            state.welcome_light = False
            state.door_unlocked = False
            state.uwb_token_expire = 0.0
        state.process_can(CAN_ID_SPEED_GEAR, struct.pack(">HB", 0, 0))
        state.process_can(CAN_ID_RPM_BRAKE, struct.pack(">HB", 0, 1))
        if stop_ev.wait(2.5): break

        # 1. Wake up on Relay Attack -> blocked by QNX
        state.process_can(CAN_ID_UWB_AUTH, struct.pack(">BHbBB", 1, 100, -95, 1, 0))
        state.process_can(CAN_ID_UWB_RSP, bytes([1, 0x10, 0, 0x07]))
        if stop_ev.wait(3.0): break

        # 2. Owner walking 15m -> 1m
        for seq, (d, r) in enumerate([(1500, -86), (1100, -78), (850, -72), (550, -66), (320, -61)], 2):
            state.process_can(CAN_ID_UWB_AUTH, struct.pack(">BHbBB", seq, d, r, 1, 2))
            if stop_ev.wait(0.7): return

        state.process_can(CAN_ID_UWB_AUTH, struct.pack(">BHbBB", 8, 100, -55, 1, 0))
        state.process_can(CAN_ID_UWB_RSP, bytes([8, 0x10, 1, 0x00]))
        if stop_ev.wait(0.8): break
        state.process_can(CAN_ID_DOOR_RSP, bytes([1, 1, 1, 0x00]))
        if stop_ev.wait(2.2): break

        # 3. Lock + Start Engine & Realistic AT Gear-Shift Acceleration (1st -> 2nd -> 3rd)
        state.process_can(CAN_ID_DOOR_RSP, bytes([2, 0, 1, 0x00]))
        def calc_at_rpm(s: float, accel: bool) -> int:
            if s <= 0.5:
                return 780
            if s < 20.0:
                r = 1150 + (s / 20.0) * 1850
            elif s < 42.0:
                r = 1650 + ((s - 20.0) / 22.0) * 1350
            elif s < 68.0:
                r = 1800 + ((s - 42.0) / 26.0) * 950
            else:
                r = 2050 + ((s - 68.0) / 50.0) * 1200
            return int(r + (220 if accel else -80))

        for step in range(1, 22):
            spd_kmh = min(66.0, step * 3.2)
            rpm = calc_at_rpm(spd_kmh, accel=True)
            state.process_can(CAN_ID_SPEED_GEAR, struct.pack(">HB", int(spd_kmh * 10), 3))
            state.process_can(CAN_ID_RPM_BRAKE, struct.pack(">HB", rpm, 0))
            if stop_ev.wait(0.14): return

        # Natural highway cruise (gentle throttle up/down + speed follows) & attacks blocked
        for tick in range(26):
            phase = tick * 0.32
            spd_kmh = 58.0 + math.sin(phase) * 7.5 + math.sin(phase * 0.45) * 3.0
            accel = math.cos(phase) > 0.05
            rpm = calc_at_rpm(spd_kmh, accel=accel) + int(math.sin(tick * 1.1) * 45)
            state.process_can(CAN_ID_SPEED_GEAR, struct.pack(">HB", int(spd_kmh * 10), 3))
            state.process_can(CAN_ID_RPM_BRAKE, struct.pack(">HB", rpm, 0))
            if tick == 6:
                state.process_can(CAN_ID_DOOR_RSP, bytes([3, 1, 0, 0x04]))
            elif tick == 16:
                state.process_can(CAN_ID_SPEED_GEAR, struct.pack(">HB", 2100, 3))
            if stop_ev.wait(0.25): return

        # Smooth coast & brake deceleration back to idle / Park
        for spd_kmh in [52.0, 44.0, 36.0, 27.0, 18.0, 10.0, 4.0, 0.0]:
            gear = 0 if spd_kmh == 0.0 else 3
            rpm = 780 if spd_kmh == 0.0 else calc_at_rpm(spd_kmh, accel=False)
            state.process_can(CAN_ID_SPEED_GEAR, struct.pack(">HB", int(spd_kmh * 10), gear))
            state.process_can(CAN_ID_RPM_BRAKE, struct.pack(">HB", rpm, 1))
            if stop_ev.wait(0.22): return


def main() -> int:
    parser = argparse.ArgumentParser(description="QNX-CAN-Guard v2.0 Qt IVI Dashboard")
    parser.add_argument("-c", "--channel", default="can0", help="SocketCAN channel (default: can0)")
    parser.add_argument("--mock", action="store_true", help="Run offline animated preview without CAN")
    args = parser.parse_args()

    app = QtWidgets.QApplication(sys.argv)
    state = VehicleState()
    stop_ev = threading.Event()

    target = mock_demo_thread if args.mock else can_listener_thread
    t_args = (state, stop_ev) if args.mock else (state, args.channel, stop_ev)
    worker = threading.Thread(target=target, args=t_args, daemon=True)
    worker.start()

    win = IviWindow(state, args.channel, args.mock)
    win.show()

    rc = app.exec() if QT_LIB != "PyQt5" else app.exec_()
    stop_ev.set()
    worker.join(timeout=1.0)
    return rc


if __name__ == "__main__":
    sys.exit(main())
