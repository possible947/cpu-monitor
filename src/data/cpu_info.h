/*
 * cpu_info.h — Stage 1: system configuration detection (topology).
 *
 * Detects total logical CPU count, NUMA topology, socket topology and a
 * human-readable CPU model string. Primary source: `lscpu` + sysfs;
 * fallback: /proc/cpuinfo. Results are cached once at startup in a
 * CpuTopology_t.
 */
#pragma once

#include "cpu_monitor_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Detects the full system topology. Never returns NULL: on total failure
 * it returns a best-effort single-socket/single-node topology built from
 * get_nprocs(). Caller owns the returned pointer and must free it with
 * cpu_info_free(). */
CpuTopology_t *cpu_info_detect(void);

void cpu_info_free(CpuTopology_t *topo);

#ifdef __cplusplus
}
#endif
