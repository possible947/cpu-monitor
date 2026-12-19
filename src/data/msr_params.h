/*
 * msr_params.h — Stage 2/1.3: baseline parameters via CPUID and MSR.
 *
 * Reads CPUID leaf 0x16 for base/max frequency, and MSR registers for
 * P1/P2 power limits, TjMax, and turbo ratios. Also performs the Stage 3
 * runtime access check (CAP_SYS_RAWIO plus /dev/cpu/0/msr readability) and
 * exposes the result via msr_is_available().
 *
 * If MSR access is unavailable, the topology's fallback frequencies from
 * lscpu/sysfs are used, and P1/P2/TjMax remain -1.0 ("N/A").
 */
#pragma once

#include "cpu_monitor_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Performs the Stage 3 runtime access check once at startup.
 * Returns TRUE if MSR access is available (CAP_SYS_RAWIO + /dev/cpu/0/msr
 * readable), FALSE otherwise. Logs hints (sudo/setcap/modprobe) on failure.
 * The result is cached and returned by msr_is_available(). */
gboolean msr_check_access(void);

/* Returns the cached result of msr_check_access(). */
gboolean msr_is_available(void);

/* Fills in per-socket baseline parameters (P1/P2/TjMax) via CPUID + MSR.
 * Called once at startup after msr_check_access(). If MSR is unavailable,
 * leaves the fields at -1.0 (already set by cpu_info_detect()). */
void msr_read_socket_params(CpuTopology_t *topo);

#ifdef __cplusplus
}
#endif
