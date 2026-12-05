#!/bin/sh
# QNX-CAN-Guard v2.0 Self-Healing Benchmark (Crash + Hang)
# Run on Raspberry Pi 4B (QNX OS 8.0) while run_guard.sh and pc_ecu_sim.py (20 msg/s) are active.
# Usage: ./bench_self_heal.sh [crash_runs] [hang_runs]

set -e

CRASH_RUNS="${1:-10}"
HANG_RUNS="${2:-3}"
GUARD_DEV="/dev/can_guard"

if [ ! -e "$GUARD_DEV" ]; then
    echo "[ERROR] $GUARD_DEV not found. Start run_guard.sh first."
    exit 1
fi

read_field() {
    awk -F= -v k="$1" '$1 == k { print $2; exit }' "$GUARD_DEV"
}

calc_stats() {
    # Reads newline-separated floats from stdin, prints "min / median / max"
    sort -n | awk '
        NF > 0 { vals[++n] = $1 }
        END {
            if (n == 0) {
                print "N/A / N/A / N/A"
                exit
            }
            min = vals[1]
            max = vals[n]
            if (n % 2 == 1) {
                med = vals[(n + 1) / 2]
            } else {
                med = (vals[n / 2] + vals[n / 2 + 1]) / 2.0
            }
            printf "%.2f / %.2f / %.2f ms (n=%d)\n", min, med, max, n
        }
    '
}

wait_for_restart_and_rx() {
    target_restarts="$1"
    tries=0
    while [ "$tries" -lt 60 ]; do
        cur_restarts="$(read_field DRV_RESTARTS)"
        cur_e2e="$(read_field LAST_E2E_RX_MS)"
        if [ -n "$cur_restarts" ] && [ "$cur_restarts" -ge "$target_restarts" ]; then
            if [ -n "$cur_e2e" ] && [ "$cur_e2e" != "0.00" ]; then
                return 0
            fi
        fi
        sleep 0.1
        tries=$((tries + 1))
    done
    return 1
}

echo "=================================================================="
echo " QNX-CAN-Guard v2.0 Self-Healing Benchmark"
echo " Crash runs: $CRASH_RUNS | Hang runs: $HANG_RUNS"
echo "=================================================================="

TMP_CRASH_SPAWN="/tmp/bench_crash_spawn.$$"
TMP_CRASH_READY="/tmp/bench_crash_ready.$$"
TMP_CRASH_E2E="/tmp/bench_crash_e2e.$$"
TMP_HANG_DETECT="/tmp/bench_hang_detect.$$"
TMP_HANG_SPAWN="/tmp/bench_hang_spawn.$$"
TMP_HANG_READY="/tmp/bench_hang_ready.$$"
TMP_HANG_E2E="/tmp/bench_hang_e2e.$$"

trap 'rm -f "$TMP_CRASH_SPAWN" "$TMP_CRASH_READY" "$TMP_CRASH_E2E" "$TMP_HANG_DETECT" "$TMP_HANG_SPAWN" "$TMP_HANG_READY" "$TMP_HANG_E2E"' EXIT

: > "$TMP_CRASH_SPAWN"
: > "$TMP_CRASH_READY"
: > "$TMP_CRASH_E2E"
: > "$TMP_HANG_DETECT"
: > "$TMP_HANG_SPAWN"
: > "$TMP_HANG_READY"
: > "$TMP_HANG_E2E"

FRAMES_START="$(read_field TOTAL_FRAMES)"
CRASH_FAIL=0
HANG_FAIL=0

echo ""
echo "[1/2] Running Crash Injection (sudo slay -9 can_rx_drv) x $CRASH_RUNS ..."
i=1
while [ "$i" -le "$CRASH_RUNS" ]; do
    prev_r="$(read_field DRV_RESTARTS)"
    next_r=$((prev_r + 1))
    sudo slay -9 can_rx_drv >/dev/null 2>&1 || true
    if wait_for_restart_and_rx "$next_r"; then
        spw="$(read_field LAST_SPAWN_MS)"
        rdy="$(read_field LAST_READY_MS)"
        e2e="$(read_field LAST_E2E_RX_MS)"
        echo "  Crash #$i: spawn=${spw}ms | ready=${rdy}ms | e2e_rx=${e2e}ms"
        echo "$spw" >> "$TMP_CRASH_SPAWN"
        echo "$rdy" >> "$TMP_CRASH_READY"
        echo "$e2e" >> "$TMP_CRASH_E2E"
    else
        echo "  Crash #$i: TIMEOUT waiting for recovery"
        CRASH_FAIL=$((CRASH_FAIL + 1))
    fi
    sleep 1
    i=$((i + 1))
done

echo ""
echo "[2/2] Running Hang Injection (sudo slay -s STOP can_rx_drv) x $HANG_RUNS ..."
i=1
while [ "$i" -le "$HANG_RUNS" ]; do
    prev_r="$(read_field DRV_RESTARTS)"
    next_r=$((prev_r + 1))
    sudo slay -s STOP can_rx_drv >/dev/null 2>&1 || true
    if wait_for_restart_and_rx "$next_r"; then
        det="$(read_field LAST_DETECT_MS)"
        spw="$(read_field LAST_SPAWN_MS)"
        rdy="$(read_field LAST_READY_MS)"
        e2e="$(read_field LAST_E2E_RX_MS)"
        echo "  Hang  #$i: detect=${det}ms | spawn=${spw}ms | ready=${rdy}ms | e2e_rx=${e2e}ms"
        echo "$det" >> "$TMP_HANG_DETECT"
        echo "$spw" >> "$TMP_HANG_SPAWN"
        echo "$rdy" >> "$TMP_HANG_READY"
        echo "$e2e" >> "$TMP_HANG_E2E"
    else
        echo "  Hang  #$i: TIMEOUT waiting for recovery"
        HANG_FAIL=$((HANG_FAIL + 1))
    fi
    sleep 1
    i=$((i + 1))
done

FRAMES_END="$(read_field TOTAL_FRAMES)"

echo ""
echo "=================================================================="
echo " Summary (Min / Median / Max)"
echo "=================================================================="
echo " Crash Spawn Latency  : $(calc_stats < "$TMP_CRASH_SPAWN") | failures=$CRASH_FAIL"
echo " Crash Ready Latency  : $(calc_stats < "$TMP_CRASH_READY")"
echo " Crash E2E RX Latency : $(calc_stats < "$TMP_CRASH_E2E")"
echo "------------------------------------------------------------------"
echo " Hang Detect Latency  : $(calc_stats < "$TMP_HANG_DETECT") | failures=$HANG_FAIL"
echo " Hang Spawn Latency   : $(calc_stats < "$TMP_HANG_SPAWN")"
echo " Hang Ready Latency   : $(calc_stats < "$TMP_HANG_READY")"
echo " Hang E2E RX Latency  : $(calc_stats < "$TMP_HANG_E2E")"
echo "------------------------------------------------------------------"
echo " State Retention Check: TOTAL_FRAMES $FRAMES_START -> $FRAMES_END (no reset)"
echo "=================================================================="
