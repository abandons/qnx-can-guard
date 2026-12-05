#!/usr/bin/env python3
"""
Vehicle ECU CAN Simulator & Attack Injector for QNX-CAN-Guard
Runs on Linux host with PCAN-USB FD (SocketCAN can0, 500 kbps).
"""

import argparse
import sys
import threading
import time
import can

CAN_ID_SPEED_GEAR = 0x100
CAN_ID_RPM_BRAKE  = 0x101
CAN_ID_DOOR_CMD   = 0x200

GEAR_P = 0
GEAR_R = 1
GEAR_N = 2
GEAR_D = 3


class VehicleSim:
    def __init__(self, bus: can.BusABC):
        self.bus = bus
        self.lock = threading.Lock()
        self.running = True
        self.driving = True
        self.speed_kmh = 60.0
        self.gear = GEAR_D
        self.rpm = 2200
        self.brake = 0

    def send_frame(self, arb_id: int, data: bytes) -> None:
        msg = can.Message(arbitration_id=arb_id, data=data, is_extended_id=False)
        self.bus.send(msg)

    def tx_loop(self) -> None:
        tick = 0
        while self.running:
            with self.lock:
                if self.driving:
                    # Gentle realistic speed & RPM fluctuation
                    speed = self.speed_kmh + (1.5 if (tick % 10) < 5 else -1.5)
                    speed = max(0.0, speed)
                    rpm = self.rpm + (40 if (tick % 6) < 3 else -40)
                    gear = self.gear
                    brake = self.brake
                else:
                    speed = 0.0
                    rpm = 800
                    gear = GEAR_P
                    brake = 1

            spd_x10 = int(round(speed * 10))
            d100 = bytes([(spd_x10 >> 8) & 0xFF, spd_x10 & 0xFF, gear, 0, 0, 0, 0, 0])
            d101 = bytes([(rpm >> 8) & 0xFF, rpm & 0xFF, brake, 0, 0, 0, 0, 0])

            try:
                self.send_frame(CAN_ID_SPEED_GEAR, d100)
                self.send_frame(CAN_ID_RPM_BRAKE, d101)
            except can.CanError as exc:
                print(f"\n[WARN] CAN TX error: {exc}")

            tick += 1
            time.sleep(0.1)  # 10 Hz per ID -> 20 msg/s normal baseline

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

    def send_door_unlock(self) -> None:
        self.send_frame(CAN_ID_DOOR_CMD, bytes([1, 0, 0, 0, 0, 0, 0, 0]))
        print("[SIM] Sent 0x200 DOOR UNLOCK command")

    def send_door_lock(self) -> None:
        self.send_frame(CAN_ID_DOOR_CMD, bytes([0, 0, 0, 0, 0, 0, 0, 0]))
        print("[SIM] Sent 0x200 DOOR LOCK command")

    def inject_speed_spoof(self) -> None:
        # Sudden jump to 210.0 km/h
        spd_x10 = 2100
        d100 = bytes([(spd_x10 >> 8) & 0xFF, spd_x10 & 0xFF, GEAR_D, 0, 0, 0, 0, 0])
        self.send_frame(CAN_ID_SPEED_GEAR, d100)
        print("[ATTACK] Injected SPEED SPOOF: 210.0 km/h sudden jump!")

    def inject_unknown_id(self) -> None:
        self.send_frame(0x666, bytes([0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04]))
        print("[ATTACK] Injected UNKNOWN ID: 0x666 (DE AD BE EF)")

    def inject_flood(self) -> None:
        print("[ATTACK] Injecting CAN Flood / DoS (80 frames burst)...")
        payload = bytes([0xAA, 0x55, 0x00, 0xFF, 0x11, 0x22, 0x33, 0x44])
        for _ in range(80):
            self.send_frame(0x101, payload)
            time.sleep(0.002)
        print("[ATTACK] Flood burst complete.")


def print_menu() -> None:
    print("\n================ PCAN Vehicle ECU Simulator ================")
    print("  [1] Normal Driving (60 km/h, Gear D)")
    print("  [2] Park Vehicle   (0 km/h, Gear P)")
    print("  [3] Send Door UNLOCK (0x200) -> Allowed in P, BLOCKED in D")
    print("  [4] Send Door LOCK   (0x200)")
    print("  [5] ATTACK: Speed Spoofing   (sudden jump to 210 km/h)")
    print("  [6] ATTACK: Unknown CAN ID   (0x666)")
    print("  [7] ATTACK: CAN Flood / DoS  (80 frames burst)")
    print("  [q] Quit")
    print("============================================================")


def main() -> int:
    parser = argparse.ArgumentParser(description="QNX-CAN-Guard ECU Simulator")
    parser.add_argument("-c", "--channel", default="can0", help="SocketCAN channel (default: can0)")
    args = parser.parse_args()

    try:
        bus = can.interface.Bus(interface="socketcan", channel=args.channel)
    except Exception as exc:
        print(f"[ERROR] Failed to open SocketCAN {args.channel}: {exc}")
        print("Hint: sudo ip link set can0 type can bitrate 500000 && sudo ip link set up can0")
        return 1

    sim = VehicleSim(bus)
    t = threading.Thread(target=sim.tx_loop, daemon=True)
    t.start()

    print_menu()
    try:
        while True:
            cmd = input("Select action > ").strip().lower()
            if cmd == "1":
                sim.set_driving()
            elif cmd == "2":
                sim.set_parked()
            elif cmd == "3":
                sim.send_door_unlock()
            elif cmd == "4":
                sim.send_door_lock()
            elif cmd == "5":
                sim.inject_speed_spoof()
            elif cmd == "6":
                sim.inject_unknown_id()
            elif cmd == "7":
                sim.inject_flood()
            elif cmd == "q":
                break
            else:
                print_menu()
    except (KeyboardInterrupt, EOFError):
        pass
    finally:
        sim.running = False
        t.join(timeout=1.0)
        bus.shutdown()
        print("\n[SIM] Stopped.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
