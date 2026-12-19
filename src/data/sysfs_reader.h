/*
 * sysfs_reader.h — generic sysfs/procfs access helpers (fallback data
 * paths per spec 1.2/1.5/3.3).
 *
 * All read functions return -1.0 (double) or FALSE on missing/unreadable
 * data; callers render this as "N/A". Frequently-read files use cached
 * state to avoid repeated open/close cycles.
 *
 * Testability: the sysfs/procfs root can be overridden via the
 * CPU_MONITOR_SYSFS_ROOT environment variable so unit tests can point at
 * a temp directory with fabricated files instead of the real /sys,/proc.
 */
#pragma once

#include <glib.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SysfsReader SysfsReader;

/* Creates a reader for `num_cpus` logical CPUs and `num_sockets` sockets.
 * Performs one-time discovery of hwmon coretemp sensors and powercap RAPL
 * domains (best-effort; missing domains degrade to "N/A" at read time). */
SysfsReader *sysfs_reader_new(int num_cpus, int num_sockets);
void sysfs_reader_free(SysfsReader *r);

/* access(path, R_OK) == 0, honoring CPU_MONITOR_SYSFS_ROOT. */
gboolean sysfs_check_access(const char *path);

/* Current frequency in MHz for a logical CPU (scaling_cur_freq / 1000).
 * -1.0 if unreadable. */
double sysfs_reader_cpu_freq_mhz(SysfsReader *r, int cpu);

/* Sysfs fallback base/max frequency in MHz (cpuinfo_min_freq /
 * cpuinfo_max_freq). -1.0 if unreadable. */
double sysfs_reader_cpu_min_freq_mhz(int cpu);
double sysfs_reader_cpu_max_freq_mhz(int cpu);

/* Computes per-CPU load percentage from /proc/stat deltas since the
 * previous call. `out_loads` must have room for num_cpus doubles (as
 * passed to sysfs_reader_new). Returns FALSE on the first call (no prior
 * sample to delta against) or on read failure; out_loads is set to -1.0
 * in that case. */
gboolean sysfs_reader_read_proc_stat_loads(SysfsReader *r, double *out_loads);

/* Per-socket package temperature in Celsius via hwmon coretemp
 * ("Package id N" sensor label). -1.0 if unavailable. */
double sysfs_reader_hwmon_temp_c(SysfsReader *r, int socket_index);

/* Per-socket power in Watts via powercap intel-rapl energy_uj delta over
 * `delta_seconds`. Handles counter wrap-around. -1.0 if unavailable. */
double sysfs_reader_powercap_package_watts(SysfsReader *r, int socket_index, double delta_seconds);
double sysfs_reader_powercap_dram_watts(SysfsReader *r, int socket_index, double delta_seconds);

#ifdef __cplusplus
}
#endif
