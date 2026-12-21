#!/usr/bin/env bash
set -euo pipefail
CAP="${1:-4096}"
sudo insmod src/sbpipe.ko capacity="$CAP"
ls -l /dev/sbpipe0 /dev/sbpipel
grep sbpipe /proc/devices || true
ls -la /sys/class/sbpipe 2>/dev/null || true
