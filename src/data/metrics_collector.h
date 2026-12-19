/*
 * metrics_collector.h — Stage 4 runtime orchestration.
 *
 * Called once per update interval (from the g_timeout callback) to gather
 * all runtime metrics — per-thread load% + frequency, per-socket power +
 * temperature — and write them into the shared MetricsSnapshot_t under
 * its GMutex. Uses PCM when available; otherwise falls back to sysfs
 * (powercap RAPL + coretemp hwmon).
 */
#pragma once

#include "cpu_monitor_types.h"
#include "data/sysfs_reader.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MetricsCollector MetricsCollector;

/* Creates a collector bound to a topology snapshot (topology is NOT owned
 * by the collector and must outlive it). */
MetricsCollector *metrics_collector_new(CpuTopology_t *topo);
void metrics_collector_free(MetricsCollector *c);

/* Collect one sample. `delta_seconds` is the actual elapsed time since the
 * previous call. Writes results into `snapshot` under its mutex. The
 * snapshot must contain pre-allocated arrays sized to the topology. */
void metrics_collector_sample(MetricsCollector *c, MetricsSnapshot_t *snapshot,
                              double delta_seconds);

/* Returns the sysfs_reader internal to this collector (for testability). */
SysfsReader *metrics_collector_sysfs(MetricsCollector *c);

#ifdef __cplusplus
}
#endif
