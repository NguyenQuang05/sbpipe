#!/usr/bin/env bash
set -euo pipefail

STRESS_SECS="${1:-60}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN_DIR="$ROOT/tests/bin"
LOG_DIR="$ROOT/logs"
mkdir -p "$BIN_DIR" "$LOG_DIR"

RUN_LOG="$LOG_DIR/last_run.log"
DMESG_LOG="$LOG_DIR/last_dmesg.log"

{
    echo "=== sbpipe test run: $(date -Is) ==="
    echo "Kernel: $(uname -r), CPUs: $(nproc)"

    cd "$ROOT"
    make clean >/dev/null
    make

    gcc -O2 -Wall -Wextra -pthread "$ROOT/tests/sbpipe_test.c" -o "$BIN_DIR/sbpipe_test"

    rmmod sbpipe 2>/dev/null || true
    dmesg -C
    insmod "$ROOT/src/sbpipe.ko"
    sleep 0.2

    sudo sh -c 'exec 3<>/dev/sbpipe0; sleep 2' &
    HOLD_PID=$!
    sleep 0.3
    if rmmod sbpipe 2>/dev/null; then
        echo "[FAIL] TC10: rmmod succeeded while device is open"
        kill "$HOLD_PID" 2>/dev/null || true
        wait "$HOLD_PID" 2>/dev/null || true
        exit 1
    else
        echo "[PASS] TC10: rmmod refused while device is open"
    fi
    wait "$HOLD_PID" 2>/dev/null || true

    "$BIN_DIR/sbpipe_test" "$STRESS_SECS"

    rmmod sbpipe
    echo "[PASS] TC11: rmmod succeeded after closing all fds"

    dmesg > "$DMESG_LOG"
    if grep -Eqi "oops|BUG:|WARNING:|Call Trace:" "$DMESG_LOG"; then
        echo "[FAIL] dmesg contains kernel error/warning!"
        cat "$DMESG_LOG"
        exit 1
    else
        echo "[PASS] dmesg clean (no Oops/BUG/WARNING)"
    fi

    echo "=== ALL TESTS PASSED ==="
} | tee "$RUN_LOG"
