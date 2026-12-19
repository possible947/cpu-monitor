/*
 * cpu_monitor.h — business_logic layer (spec Assignment.2 stage layout).
 *
 * Owns the startup sequence (Stages 1–3 once), owns the update callback
 * registered by the UI, and provides the pure interpretation rules:
 * load category, frequency mode, temperature status, power derivative with
 * wrap-around handling, and the rolling load buffer per thread.
 */
#pragma once

#include "cpu_monitor_types.h"
#include "data/metrics_collector.h"
#include "layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CpuMonitor CpuMonitor;

/* Stages 1–3 at construction: detect topology, read CPUID/MSR baseline
 * params, perform the MSR access self-check. */
CpuMonitor *cpu_monitor_new(double interval_seconds);
void        cpu_monitor_free(CpuMonitor *m);

/* The single timer callback. Call from g_timeout_add_seconds(). Returns
 * G_SOURCE_CONTINUE to keep the timer running. Updates the shared
 * snapshot and (if set) the UI refresh callback. */
gboolean    cpu_monitor_tick(gpointer user_data);

/* Accessors consumed by the UI layer. */
CpuTopology_t   *cpu_monitor_topology(CpuMonitor *m);
MetricsSnapshot_t *cpu_monitor_snapshot(CpuMonitor *m);
MetricsCollector  *cpu_monitor_collector(CpuMonitor *m);
double             cpu_monitor_interval(CpuMonitor *m);
const char       *cpu_monitor_error_banner(CpuMonitor *m);

/* Global layout parameters, computed once at startup (spec §7) and shared
 * by both the CLI and GTK4 interfaces. */
const LayoutParams_t *cpu_monitor_layout(CpuMonitor *m);

/* Change the sampling interval at runtime (hotkey 'i', spec §6). Clamped
 * to a strictly positive value. */
void cpu_monitor_set_interval(CpuMonitor *m, double interval_seconds);

/* Interpretation rules (pure functions, safe for unit testing). */

/* Load category from a percentage (0–100). */
LoadCategory  load_category_from_percent(double load_percent);

/* Frequency mode from current Hz vs per-socket max, at the configurable
 * turbo threshold (default 95% of max). */
FreqMode      freq_mode_from_freq(double freq_mhz, double max_mhz);
FreqMode      freq_mode_from_freq_with_threshold(double freq_mhz, double max_mhz,
                                                 double turbo_threshold);

/* Temperature status from a Celsius reading. */
TempStatus    temp_status_from_temp(double temp_c);

/* Power derivative with wrap-around handling (spec §2.4).
 * `energy_a_uj` / `energy_b_uj` are cumulative energy counters; returns
 * power in watts, or -1.0 if unavailable. */
double        power_watts_from_energy_uj(guint64 energy_a_uj, guint64 energy_b_uj,
                                         guint64 max_range_uj, double delta_seconds);

#ifdef __cplusplus
}
#endif
