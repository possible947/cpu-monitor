#!/usr/bin/env bash
# setup_msr_access.sh — grant CAP_SYS_RAWIO to the cpu-monitor binary so it
# can read MSRs without running as root (spec Section 1.5).
# Usage: sudo bash scripts/setup_msr_access.sh
set -eu

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN="$SCRIPT_DIR/../cpu-monitor"

if [ "$(id -u)" -ne 0 ]; then
    echo "This script must be run as root (uses setcap)." >&2
    echo "Try: sudo bash $0" >&2
    exit 1
fi

if [ ! -f "$BIN" ]; then
    echo "Binary not found at $BIN — run 'make' first." >&2
    exit 1
fi

echo "Ensuring msr kernel module is loaded..."
modprobe msr 2>/dev/null || true

echo "Setting CAP_SYS_RAWIO on $BIN..."
setcap cap_sys_rawio=ep "$BIN"

echo "Verifying..."
if getcap "$BIN" | grep -q "cap_sys_rawio"; then
    echo "OK: $BIN now has CAP_SYS_RAWIO."
    echo "Note: /dev/cpu/0/msr must exist (msr module loaded)."
    ls -la /dev/cpu/0/msr 2>/dev/null || echo "WARNING: /dev/cpu/0/msr not found"
else
    echo "FAIL: setcap did not take effect." >&2
    exit 1
fi
