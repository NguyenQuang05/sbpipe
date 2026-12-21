#!/usr/bin/env bash
set -euo pipefail
SECS="${1:-60}"
exec ./tests/run_tests.sh "$SECS"
