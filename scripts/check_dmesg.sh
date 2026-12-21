#!/usr/bin/env bash
set -euo pipefail
sudo dmesg | grep -iE "sbpipe|oops|bug:|warning:|call trace" | tail -n 50 || true
