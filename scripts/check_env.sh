#!/usr/bin/env bash
# check_env.sh — prints GCC/G++ version, GTK4 presence, lscpu/sensors output,
# sysfs read checks, and MSR module/device accessibility (spec spec 3.7).
set -eu

echo "=== Compiler ==="
gcc --version | head -1
g++ --version | head -1

echo ""
echo "=== CMake ==="
cmake --version | head -1

echo ""
echo "=== GUI libraries (pkg-config) ==="
pkg-config --modversion gtk4 2>/dev/null || echo "gtk4: NOT FOUND"
pkg-config --modversion glib-2.0 2>/dev/null || echo "glib-2.0: NOT FOUND"
pkg-config --exists libadwaita-1 2>/dev/null && echo "libadwaita-1: $(pkg-config --modversion libadwaita-1)" || echo "libadwaita-1: not installed (optional)"

echo ""
echo "=== System info (lscpu) ==="
lscpu 2>/dev/null || echo "lscpu: command not found"

echo ""
echo "=== Sensors ==="
if command -v sensors >/dev/null 2>&1; then
    sensors 2>/dev/null || true
else
    echo "lm-sensors not installed"
fi

echo ""
echo "=== Sysfs read checks ==="
for f in \
    /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq \
    /sys/devices/system/cpu/cpu0/topology/physical_package_id \
    /sys/devices/system/node/node0/cpulist \
    /proc/stat; do
    if [ -r "$f" ]; then
        echo "OK   $f"
    else
        echo "FAIL $f"
    fi
done

echo ""
echo "=== MSR module & device ==="
if lsmod | grep -q '^msr '; then
    echo "msr module: loaded"
else
    echo "msr module: NOT loaded (run: sudo modprobe msr)"
fi

if [ -r /dev/cpu/0/msr ]; then
    echo "/dev/cpu/0/msr: readable"
else
    echo "/dev/cpu/0/msr: NOT readable (need setcap cap_sys_rawio=ep or root)"
fi

echo ""
echo "=== Capabilities ==="
if command -v capsh >/dev/null 2>&1; then
    capsh --print 2>/dev/null | grep -i "cap_sys_rawio" || echo "cap_sys_rawio: not held"
else
    echo "capsh not available"
fi

echo ""
echo "=== Done ==="
