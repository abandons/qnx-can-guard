#!/bin/sh
set -e

DIR="$(cd "$(dirname "$0")" && pwd)"
SER_DEV="${1:-/dev/serusb1}"

if [ ! -e "$SER_DEV" ]; then
    if [ -x "$DIR/devc-serusb" ]; then
        echo "[INFO] $SER_DEV not found; launching user-space devc-serusb for MKS CANable (16d0:117e)..."
        sudo "$DIR/devc-serusb" -d vid=0x16d0,did=0x117e,module=cdcm -e -F -S
        sleep 1
    fi
fi

if [ ! -e "$SER_DEV" ]; then
    echo "[ERROR] $SER_DEV not found. Ensure MKS CANable is plugged in and devc-serusb is copied to $DIR/."
    exit 1
fi

echo "[INFO] Starting can_guard_resmgr (v2.0)..."
sudo "$DIR/can_guard_resmgr" &
RESMGR_PID=$!
sleep 0.5

echo "[INFO] Starting ha_supervisor (v2.0) -> $DIR/can_rx_drv ($SER_DEV)..."
sudo "$DIR/ha_supervisor" "$DIR/can_rx_drv" "$SER_DEV" &
SUP_PID=$!

echo "[INFO] System up! (resmgr pid=$RESMGR_PID, supervisor pid=$SUP_PID)"
echo "[INFO] In another terminal, run: $DIR/guard_cli"
echo "[INFO] Crash test : sudo slay -9 can_rx_drv"
echo "[INFO] Hang test  : sudo slay -s STOP can_rx_drv"
wait
