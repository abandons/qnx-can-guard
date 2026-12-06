#!/usr/bin/env python3
"""
Vehicle ECU CAN Simulator, Actuator Receiver & Attack Injector for QNX-CAN-Guard v2.0
Runs on Linux host with PCAN-USB FD (SocketCAN can0, 500 kbps).
"""

import argparse
import math
import random
import struct
import subprocess
import sys
import threading
import time
import can

CAN_ID_SPEED_GEAR = 0x100
CAN_ID_RPM_BRAKE  = 0x101
CAN_ID_DOOR_CMD   = 0x200
CAN_ID_UWB_AUTH   = 0x210
CAN_ID_DOOR_RSP   = 0x400
CAN_ID_UWB_RSP    = 0x410

GEAR_P = 0
GEAR_R = 1
GEAR_N = 2
GEAR_D = 3

DOOR_CMD_LOCK   = 0x00
DOOR_CMD_UNLOCK = 0x01

UWB_ZONE_DRIVER   = 0x00
UWB_ZONE_TRUNK    = 0x01
UWB_ZONE_APPROACH = 0x02

REASON_NAMES = {
    0x00: "REASON_OK",
    0x01: "REASON_ERR_FORMAT",
    0x02: "REASON_DUP_SEQ",
    0x03: "REASON_TELEMETRY_STALE",
    0x04: "REASON_UNSAFE_VEHICLE_STATE",
    0x05: "REASON_AUTH_MISSING_OR_EXPIRED",
    0x06: "REASON_UWB_DIST_EXCEEDED",
    0x07: "REASON_UWB_RSSI_MISMATCH",
    0x08: "REASON_UWB_AUTH_FLAG_INVALID",
    0x09: "REASON_RATE_LIMITED",
}


SLEW_KMH_PER_TICK = 3.0  # 30 km/h/s at the 10 Hz telemetry rate


class VehicleSim:
    def __init__(self, bus: can.BusABC):
        self.bus = bus
        self.lock = threading.Lock()
        self.running = True
        self.telemetry_enabled = True
        # Boot parked (P, 0 km/h, brake ON) so the IVI opens in STANDBY and the
        # first 0x100 frame does not look like a speed jump to the QNX guard.
        self.driving = False
        self.speed_kmh = 0.0
        self.gear = GEAR_P
        self.rpm = 0
        self.brake = 1
        self.out_speed = 0.0  # speed actually transmitted (slew-rate limited)

        # Per-CAN-ID independent sequence counters (0x00..0xFF)
        self.door_seq = 0
        self.uwb_seq = 0
        self.last_door_frame = None

        # Simulated door actuator state (only updated on QNX 0x400 ALLOW matching pending seq)
        self.actuator_door_unlocked = False
        self.pending_door_seq = None
        self.pending_door_expire = 0.0

    def send_frame(self, arb_id: int, data: bytes) -> None:
        msg = can.Message(arbitration_id=arb_id, data=data, is_extended_id=False)
        self.bus.send(msg)

    def next_door_seq(self) -> int:
        with self.lock:
            self.door_seq = (self.door_seq + 1) & 0xFF
            return self.door_seq

    def next_uwb_seq(self) -> int:
        with self.lock:
            self.uwb_seq = (self.uwb_seq + 1) & 0xFF
            return self.uwb_seq

    def _realistic_rpm(self, speed_kmh: float, accel: bool = False) -> int:
        """Simulate a realistic automatic transmission gear-shift RPM curve."""
        if speed_kmh <= 0.5:
            return 780
        # Virtual AT gear ratios: 1st (0-20), 2nd (20-42), 3rd (42-68), 4th (>68)
        if speed_kmh < 20.0:
            rpm = 1150 + (speed_kmh / 20.0) * 1850
        elif speed_kmh < 42.0:
            rpm = 1650 + ((speed_kmh - 20.0) / 22.0) * 1350
        elif speed_kmh < 68.0:
            rpm = 1800 + ((speed_kmh - 42.0) / 26.0) * 950
        else:
            rpm = 2050 + ((speed_kmh - 68.0) / 50.0) * 1200
        if accel:
            rpm += 220
        return max(750, min(7500, int(round(rpm))))

    def tx_loop(self) -> None:
        tick = 0
        while self.running:
            with self.lock:
                enabled = self.telemetry_enabled
                if self.driving:
                    # Smooth natural highway speed wave (54..66 km/h) + synced RPM
                    phase = tick * 0.14
                    wave = math.sin(phase) * 5.0 + math.sin(phase * 0.43) * 2.5
                    target = max(0.0, self.speed_kmh + wave)
                else:
                    target = 0.0

                # Slew-rate limit (<= 30 km/h/s) so legitimate accel/decel stays
                # within the QNX guard's physical plausibility envelope (43 km/h/s).
                step = max(-SLEW_KMH_PER_TICK, min(SLEW_KMH_PER_TICK, target - self.out_speed))
                self.out_speed += step
                speed = self.out_speed

                if self.driving:
                    accel = math.cos(phase) > 0.1
                    rpm = self._realistic_rpm(speed, accel=accel) + int(math.sin(tick * 0.9) * 35)
                    gear = self.gear
                    brake = self.brake
                elif speed > 0.5:
                    # Still decelerating to a stop: keep gear D until stopped
                    rpm = self._realistic_rpm(speed)
                    gear = GEAR_D
                    brake = 1
                else:
                    speed = 0.0
                    rpm = 780 + (15 if (tick % 8) < 4 else -15)
                    gear = GEAR_P
                    brake = 1

            if enabled:
                spd_x10 = int(round(speed * 10))
                d100 = struct.pack(">HB", spd_x10, gear)
                d101 = struct.pack(">HB", rpm, brake)
                try:
                    self.send_frame(CAN_ID_SPEED_GEAR, d100)
                    self.send_frame(CAN_ID_RPM_BRAKE, d101)
                except can.CanError as exc:
                    print(f"\n[WARN] CAN TX error: {exc}")

            tick += 1
            time.sleep(0.1)  # 10 Hz per ID -> 20 msg/s baseline

    def rx_loop(self) -> None:
        while self.running:
            try:
                msg = self.bus.recv(timeout=0.2)
            except can.CanError:
                continue
            if msg is None or msg.is_extended_id or len(msg.data) < 4:
                continue

            seq, subcmd, decision, reason = msg.data[0], msg.data[1], msg.data[2], msg.data[3]
            dec_str = "ALLOW" if decision == 1 else "DENY"
            rsn_str = REASON_NAMES.get(reason, f"0x{reason:02X}")

            if msg.arbitration_id == CAN_ID_DOOR_RSP:
                cmd_str = "UNLOCK" if subcmd == DOOR_CMD_UNLOCK else ("LOCK" if subcmd == DOOR_CMD_LOCK else f"0x{subcmd:02X}")
                now = time.monotonic()
                with self.lock:
                    seq_valid = (
                        self.pending_door_seq is not None
                        and seq == self.pending_door_seq
                        and now <= self.pending_door_expire
                    )
                    if seq_valid:
                        self.pending_door_seq = None
                        if decision == 1:
                            if subcmd == DOOR_CMD_UNLOCK:
                                self.actuator_door_unlocked = True
                            elif subcmd == DOOR_CMD_LOCK:
                                self.actuator_door_unlocked = False
                    expected_seq = self.pending_door_seq
                    act_state = "UNLOCKED" if self.actuator_door_unlocked else "LOCKED"
                if not seq_valid:
                    exp_str = f"0x{expected_seq:02X}" if expected_seq is not None else "None"
                    print(f"\n[WARN] Ignored unsolicited/stale 0x400 seq=0x{seq:02X} (expected={exp_str}) | Actuator={act_state}")
                else:
                    print(f"\n[QNX RSP 0x400] seq=0x{seq:02X} cmd={cmd_str} -> {dec_str} ({rsn_str}) | Actuator={act_state}")
            elif msg.arbitration_id == CAN_ID_UWB_RSP:
                print(f"\n[QNX RSP 0x410] seq=0x{seq:02X} UWB_AUTH -> {dec_str} ({rsn_str})")

    def set_driving(self) -> None:
        with self.lock:
            self.driving = True
            self.speed_kmh = 60.0
            self.gear = GEAR_D
            self.rpm = 2200
            self.brake = 0
        print("[SIM] Normal driving: 60 km/h, Gear D, 2200 RPM")

    def set_parked(self) -> None:
        with self.lock:
            self.driving = False
        print("[SIM] Parked: 0 km/h, Gear P, Brake ON")

    def toggle_telemetry(self) -> None:
        with self.lock:
            self.telemetry_enabled = not self.telemetry_enabled
            state = "ON (20 msg/s)" if self.telemetry_enabled else "OFF (Fail-Safe stale test)"
        print(f"[SIM] Telemetry TX is now {state}")

    def send_uwb_auth(self, dist_cm: int, rssi_dbm: int, auth_flag: int, zone: int = UWB_ZONE_DRIVER) -> None:
        seq = self.next_uwb_seq()
        payload = struct.pack(">BHbBB", seq, dist_cm, rssi_dbm, auth_flag, zone)
        self.send_frame(CAN_ID_UWB_AUTH, payload)
        zone_name = {0: "DRIVER", 1: "TRUNK", 2: "APPROACH"}.get(zone, str(zone))
        print(f"[SIM] Sent 0x210 UWB_AUTH seq=0x{seq:02X} dist={dist_cm/100:.2f}m rssi={rssi_dbm}dBm flag={auth_flag} zone={zone_name}")

    def owner_approach_and_drive(self) -> None:
        """
        Full Digital Key journey:
        15m -> adult walking steps -> <10m welcome -> (optional random trunk visit)
        -> 1.0m driver side -> auto unlock -> start engine & smooth drive to 60 km/h.
        """
        print("\n[JOURNEY] === Owner Approach & Drive Scenario Started ===")
        self.set_parked()
        time.sleep(0.5)

        # 1. Walking from 15.0m down to 4.5m (~1.5m / 2 adult steps per tick)
        welcome_shown = False
        for dist_cm in [1500, 1350, 1200, 1050, 900, 750, 600, 450]:
            rssi = max(-90, min(-52, int(-52 - (dist_cm / 100.0) * 2.3)))
            if dist_cm <= 1000 and not welcome_shown:
                welcome_shown = True
                print("[JOURNEY] >>> Owner within 10m! Welcome zone notification triggered <<<")
            self.send_uwb_auth(dist_cm=dist_cm, rssi_dbm=rssi, auth_flag=1, zone=UWB_ZONE_APPROACH)
            time.sleep(0.45)

        # 2. Randomly visit Trunk first (50%) or go straight to Driver door
        if random.choice([True, False]):
            print("[JOURNEY] Owner walks to TRUNK first to load luggage...")
            for dist_cm, rssi in [(240, -64), (120, -58)]:
                self.send_uwb_auth(dist_cm=dist_cm, rssi_dbm=rssi, auth_flag=1, zone=UWB_ZONE_TRUNK)
                time.sleep(0.55)
            time.sleep(0.8)

        # 3. Arrive at Driver door (1.0m) -> QNX issues 3s token -> Auto UNLOCK
        print("[JOURNEY] Owner arrives at DRIVER door (1.0m) -> requesting UWB auth & UNLOCK...")
        self.send_uwb_auth(dist_cm=100, rssi_dbm=-55, auth_flag=1, zone=UWB_ZONE_DRIVER)
        time.sleep(0.35)
        self.send_door_cmd(DOOR_CMD_UNLOCK)
        time.sleep(1.2)

        # 4. Enter vehicle, auto-lock doors, start engine & smooth AT acceleration
        print("[JOURNEY] Owner enters vehicle -> auto LOCK -> Start Engine & Driving...")
        self.send_door_cmd(DOOR_CMD_LOCK)
        time.sleep(0.4)
        for spd in [8.0, 16.0, 24.0, 34.0, 44.0, 52.0, 60.0]:
            with self.lock:
                self.driving = True
                self.gear = GEAR_D
                self.brake = 0
                self.speed_kmh = spd
                self.rpm = self._realistic_rpm(spd, accel=True)
            time.sleep(0.32)
        print("[JOURNEY] === Now cruising at ~60 km/h (ready for attack / self-healing tests) ===\n")

    def run_deterministic_demo(self, ssh_fault_target: str = "") -> None:
        """
        Fixed-timing (~42s) deterministic demo script aligned with the 2:40 video timeline.
        No random branches; optionally triggers QNX crash recovery via --ssh-fault.
        """
        print("\n=================================================================")
        print("[AUTO-DEMO] QNX-CAN-Guard v2.0 — Deterministic Demo (~42s)")
        print("=================================================================")

        # Stage 1: Parked + Simulated Relay-Risk Denied (~4.5s)
        print("\n>>> [STAGE 1] SIMULATED RELAY-RISK DENIED (Synthetic UWB: 1.0m, -95dBm) <<<")
        self.set_parked()
        time.sleep(1.0)
        self.send_uwb_auth(dist_cm=100, rssi_dbm=-95, auth_flag=1, zone=UWB_ZONE_DRIVER)
        time.sleep(3.5)

        # Stage 2: Synthetic UWB Approach -> One-Time Token Unlock -> Start & Drive (~12s)
        print("\n>>> [STAGE 2] SYNTHETIC UWB APPROACH -> ONE-TIME TOKEN UNLOCK <<<")
        for dist_cm, rssi in [(1500, -86), (1200, -80), (900, -74), (600, -68), (350, -62)]:
            if dist_cm == 900:
                print("[AUTO-DEMO] Owner entered <10m Welcome Zone (IVI Wake + Welcome Light)")
            self.send_uwb_auth(dist_cm=dist_cm, rssi_dbm=rssi, auth_flag=1, zone=UWB_ZONE_APPROACH)
            time.sleep(0.6)

        print("[AUTO-DEMO] 0x210 (1.0m, -55dBm) -> expect 0x410 ALLOW (3.0s one-time token)")
        self.send_uwb_auth(dist_cm=100, rssi_dbm=-55, auth_flag=1, zone=UWB_ZONE_DRIVER)
        time.sleep(0.6)
        print("[AUTO-DEMO] 0x200 UNLOCK -> expect 0x400 ALLOW -> Actuator UNLOCKED")
        self.send_door_cmd(DOOR_CMD_UNLOCK)
        time.sleep(2.5)

        print("[AUTO-DEMO] Owner inside -> Auto LOCK -> Start Engine & AT Acceleration...")
        self.send_door_cmd(DOOR_CMD_LOCK)
        time.sleep(0.5)
        for spd in [8.0, 16.0, 24.0, 34.0, 44.0, 52.0, 60.0]:
            with self.lock:
                self.driving = True
                self.gear = GEAR_D
                self.brake = 0
                self.speed_kmh = spd
                self.rpm = self._realistic_rpm(spd, accel=True)
            time.sleep(0.32)
        time.sleep(1.5)

        # Stage 3: Driving Protection — Blocked While Driving, Replay & Speed Spoof (~13s)
        print("\n>>> [STAGE 3] BLOCKED WHILE DRIVING (60 km/h, Gear D) <<<")
        self.send_door_cmd(DOOR_CMD_UNLOCK)
        time.sleep(4.0)

        print("\n>>> [STAGE 3b] DUPLICATE / OUT-OF-ORDER SEQ REJECTED (DUP_SEQ) <<<")
        self.replay_last_door_cmd()
        time.sleep(4.0)

        print("\n>>> [STAGE 3c] SPEED SPOOFING REJECTED (210 km/h jump) <<<")
        self.inject_speed_spoof()
        time.sleep(4.5)

        # Stage 4: Driver Crash -> Microkernel Self-Healing
        print("\n=================================================================")
        print(">>> [STAGE 4] DRIVER CRASH -> RECOVERED (Watch Old PID -> New PID) <<<")
        if ssh_fault_target:
            for c in (3, 2, 1):
                print(f"[AUTO-DEMO] Triggering sudo slay -9 can_rx_drv on {ssh_fault_target} in {c}...")
                time.sleep(1.0)
            subprocess.run(["ssh", ssh_fault_target, "sudo slay -9 can_rx_drv"], check=False)
            print("[AUTO-DEMO] Crash injected! Observe QNX Spawn / Ready / E2E RX & preserved state.")
        else:
            print("  Bus steady at ~60 km/h (20 msg/s).")
            print("  >>> NOW RUN IN BOTTOM-RIGHT PI 4B PANE: sudo slay -9 can_rx_drv")
        print("=================================================================\n")

    def send_door_cmd(self, cmd: int) -> None:
        seq = self.next_door_seq()
        payload = bytes([seq, cmd])
        with self.lock:
            self.last_door_frame = payload
            self.pending_door_seq = seq
            self.pending_door_expire = time.monotonic() + 2.0
        self.send_frame(CAN_ID_DOOR_CMD, payload)
        label = "UNLOCK" if cmd == DOOR_CMD_UNLOCK else "LOCK"
        print(f"[SIM] Sent 0x200 DOOR {label} seq=0x{seq:02X}")

    def replay_last_door_cmd(self) -> None:
        if not self.last_door_frame:
            print("[SIM] No previous 0x200 command to replay. Send [4] or [5] first.")
            return
        self.send_frame(CAN_ID_DOOR_CMD, self.last_door_frame)
        print(f"[ATTACK] Replayed 0x200 seq=0x{self.last_door_frame[0]:02X} (expect DENY REASON_DUP_SEQ)")

    def inject_speed_spoof(self) -> None:
        d100 = struct.pack(">HB", 2100, GEAR_D)
        self.send_frame(CAN_ID_SPEED_GEAR, d100)
        print("[ATTACK] Injected SPEED SPOOF: 210.0 km/h sudden jump!")

    def inject_unknown_id(self) -> None:
        self.send_frame(0x666, bytes([0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04]))
        print("[ATTACK] Injected UNKNOWN ID: 0x666 (expect silent drop, no 0x4xx)")

    def inject_flood(self) -> None:
        print("[ATTACK] Injecting Per-ID Flood (40x 0x101 + 15x 0x200)...")
        d101 = struct.pack(">HB", 3000, 0)
        for _ in range(40):
            self.send_frame(CAN_ID_RPM_BRAKE, d101)
            time.sleep(0.002)
        for _ in range(15):
            seq = self.next_door_seq()
            self.send_frame(CAN_ID_DOOR_CMD, bytes([seq, DOOR_CMD_LOCK]))
            time.sleep(0.005)
        print("[ATTACK] Flood burst complete.")


def print_menu() -> None:
    print("\n================ HOST SIMULATOR (QNX-CAN-Guard v2.0) ================")
    print("  [d] AUTO DEMO (Fixed ~42s timeline for 2:40 video recording)")
    print("  [a] Owner Approach (15m -> <10m Welcome -> [Trunk] -> 1m Unlock -> Drive)")
    print("  [1] Normal Driving (~60 km/h, Gear D)")
    print("  [2] Park Vehicle   (0 km/h, Gear P)")
    print("  [3] Synthetic UWB Auth    (0x210: 1.0m, -55dBm, flag=1 -> 3s token)")
    print("  [4] Send Door UNLOCK      (0x200 -> needs Park + Fresh + UWB token)")
    print("  [5] Send Door LOCK        (0x200 -> always ALLOW)")
    print("  [6] TEST: Duplicate Seq   (0x200 -> expect DENY REASON_DUP_SEQ)")
    print("  [7] TEST: Sim Relay-Risk  (0x210: 1.0m, -95dBm -> RSSI_MISMATCH)")
    print("  [8] TEST: Speed Spoof     (210.0 km/h sudden jump)")
    print("  [9] TEST: Unknown ID      (0x666 -> silent drop)")
    print("  [0] TEST: Per-ID Flood    (0x101 >25/s + 0x200 >10/s)")
    print("  [t] Toggle Telemetry TX   (test 1s TELEMETRY_STALE Fail-Safe)")
    print("  [q] Quit")
    print("=====================================================================")


def main() -> int:
    parser = argparse.ArgumentParser(description="QNX-CAN-Guard v2.0 ECU Simulator")
    parser.add_argument("-c", "--channel", default="can0", help="SocketCAN channel (default: can0)")
    parser.add_argument("--auto-demo", action="store_true", help="Run fixed ~42s demo immediately")
    parser.add_argument("--ssh-fault", default="", help="Optional SSH target (e.g. qnxuser@<PI4_IP>) to trigger slay -9 automatically")
    args = parser.parse_args()

    try:
        bus = can.interface.Bus(interface="socketcan", channel=args.channel)
    except Exception as exc:
        print(f"[ERROR] Failed to open SocketCAN {args.channel}: {exc}")
        print("Hint: sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0")
        return 1

    sim = VehicleSim(bus)
    tx_t = threading.Thread(target=sim.tx_loop, daemon=True)
    rx_t = threading.Thread(target=sim.rx_loop, daemon=True)
    tx_t.start()
    rx_t.start()

    if args.auto_demo:
        sim.run_deterministic_demo(ssh_fault_target=args.ssh_fault)

    print_menu()
    try:
        while True:
            cmd = input("Select action > ").strip().lower()
            if cmd == "d":
                sim.run_deterministic_demo(ssh_fault_target=args.ssh_fault)
            elif cmd == "a":
                sim.owner_approach_and_drive()
            elif cmd == "1":
                sim.set_driving()
            elif cmd == "2":
                sim.set_parked()
            elif cmd == "3":
                sim.send_uwb_auth(dist_cm=100, rssi_dbm=-55, auth_flag=1)
            elif cmd == "4":
                sim.send_door_cmd(DOOR_CMD_UNLOCK)
            elif cmd == "5":
                sim.send_door_cmd(DOOR_CMD_LOCK)
            elif cmd == "6":
                sim.replay_last_door_cmd()
            elif cmd == "7":
                sim.send_uwb_auth(dist_cm=100, rssi_dbm=-95, auth_flag=1)
            elif cmd == "8":
                sim.inject_speed_spoof()
            elif cmd == "9":
                sim.inject_unknown_id()
            elif cmd == "0":
                sim.inject_flood()
            elif cmd == "t":
                sim.toggle_telemetry()
            elif cmd == "q":
                break
            else:
                print_menu()
    except (KeyboardInterrupt, EOFError):
        pass
    finally:
        sim.running = False
        tx_t.join(timeout=1.0)
        rx_t.join(timeout=1.0)
        bus.shutdown()
        print("\n[SIM] Stopped.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
