/*
 * cpu_monitor.c — business_logic layer (spec Assignment.2 stage layout).
 *
 * Owns the startup sequence (Stages 1–3) and the per-interval update
 * callback. Provides pure interpretation rules (load category, freq mode,
 * temp status, power-with-wraparound) used by both the collector and UI.
 */
#include "logic/cpu_monitor.h"
#include "data/cpu_info.h"
#include "data/msr_params.h"
#include "data/pcm_wrapper.h"

#include <string.h>

extern bool pcm_available(void);
extern int  pcm_socket_count(void);

struct CpuMonitor {
    CpuTopology_t    *topo;
    MetricsCollector *collector;
    MetricsSnapshot_t *snapshot;
    double            interval_seconds;
    char              *error_banner;
    LayoutParams_t    layout;
};

/* ---- pure interpretation rules (testable) ---- */

LoadCategory load_category_from_percent(double load_percent) {
    if (load_percent < 0.0) return LOAD_IDLE;
    if (load_percent <= 25.0) return LOAD_IDLE;
    if (load_percent <= 60.0) return LOAD_MODERATE;
    if (load_percent <= 85.0) return LOAD_HIGH;
    return LOAD_CRITICAL;
}

FreqMode freq_mode_from_freq_with_threshold(double freq_mhz, double max_mhz,
                                            double turbo_threshold) {
    if (freq_mhz < 0.0 || max_mhz <= 0.0) return FREQ_MODE_UNKNOWN;
    double ratio = freq_mhz / max_mhz;
    double lfm_threshold = 0.50;
    if (ratio < lfm_threshold) return FREQ_MODE_LFM;
    if (ratio > turbo_threshold) return FREQ_MODE_TURBO; /* spec: strictly > 95% */
    return FREQ_MODE_NOMINAL;
}

FreqMode freq_mode_from_freq(double freq_mhz, double max_mhz) {
    return freq_mode_from_freq_with_threshold(freq_mhz, max_mhz, 0.95); /* default 95% */
}

TempStatus temp_status_from_temp(double temp_c) {
    if (temp_c < 0.0) return TEMP_STATUS_NA;
    if (temp_c < 60.0) return TEMP_STATUS_NORMAL;
    if (temp_c <= 75.0) return TEMP_STATUS_WARNING;
    if (temp_c <= 85.0) return TEMP_STATUS_HOT;
    return TEMP_STATUS_CRITICAL;
}

double power_watts_from_energy_uj(guint64 energy_a_uj, guint64 energy_b_uj,
                                    guint64 max_range_uj, double delta_seconds) {
    if (delta_seconds <= 0.0) return -1.0;
    guint64 delta_uj;
    if (energy_b_uj >= energy_a_uj) {
        delta_uj = energy_b_uj - energy_a_uj;
    } else if (max_range_uj > 0) {
        /* wrap-around: counter rolled over */
        delta_uj = (max_range_uj - energy_a_uj) + energy_b_uj;
    } else {
        return -1.0; /* cannot determine direction without max_range */
    }
    double joules = (double)delta_uj / 1000000.0;
    return joules / delta_seconds;
}

/* ---- monitor lifecycle ---- */

static void build_error_banner(CpuMonitor *m) {
    /* Per spec §1.5 / plan Phase 9: build a non-blocking hint string if
     * MSR access is unavailable. */
    if (m->topo && !m->topo->msr_available) {
        m->error_banner = g_strdup(
            "MSR access unavailable — package/DRAM power, temperature and "
            "P1/P2/TjMax are shown as N/A.\n"
            "Fix: 'sudo setcap cap_sys_rawio=ep ./cpu-monitor' (or run as root) "
            "and ensure 'modprobe msr' is loaded.");
    }
}

CpuMonitor *cpu_monitor_new(double interval_seconds) {
    CpuMonitor *m = g_new0(CpuMonitor, 1);
    m->interval_seconds = interval_seconds;

    /* Stage 1: topology detection */
    m->topo = cpu_info_detect();

    /* Stage 2: CPUID/MSR baseline parameters */
    msr_read_socket_params(m->topo);

    /* Stage 3: runtime access check */
    m->topo->msr_available = msr_check_access();
    m->topo->pcm_available = pcm_available() && (pcm_socket_count() > 0);

    build_error_banner(m);

    /* §7: compute shared layout parameters once, from final topology. */
    m->layout = layout_compute(m->topo, 0);

    /* Stage 4 prep: metrics collector + snapshot */
    m->collector = metrics_collector_new(m->topo);
    m->snapshot = g_new0(MetricsSnapshot_t, 1);
    g_mutex_init(&m->snapshot->mutex);
    m->snapshot->num_threads = m->topo->num_cpus;
    m->snapshot->num_sockets = m->topo->num_sockets;
    m->snapshot->threads = g_new0(ThreadMetric_t, m->topo->num_cpus);
    m->snapshot->sockets = g_new0(SocketMetric_t, m->topo->num_sockets);
    for (int i = 0; i < m->topo->num_cpus; i++) {
        m->snapshot->threads[i].thread_id = i;
        m->snapshot->threads[i].load_percent = -1.0;
        m->snapshot->threads[i].freq_mhz = -1.0;
        m->snapshot->threads[i].freq_mode = FREQ_MODE_UNKNOWN;
    }
    for (int i = 0; i < m->topo->num_sockets; i++) {
        m->snapshot->sockets[i].socket_id = m->topo->sockets[i].id;
        m->snapshot->sockets[i].temp_c = -1.0;
        m->snapshot->sockets[i].package_watts = -1.0;
        m->snapshot->sockets[i].dram_watts = -1.0;
        m->snapshot->sockets[i].temp_status = TEMP_STATUS_NA;
    }

    /* First sample so the UI has data immediately (no gap). */
    metrics_collector_sample(m->collector, m->snapshot, m->interval_seconds);

    return m;
}

void cpu_monitor_free(CpuMonitor *m) {
    if (!m) return;
    if (m->collector) metrics_collector_free(m->collector);
    if (m->snapshot) {
        g_mutex_clear(&m->snapshot->mutex);
        g_free(m->snapshot->threads);
        g_free(m->snapshot->sockets);
        g_free(m->snapshot);
    }
    cpu_info_free(m->topo);
    g_free(m->error_banner);
    g_free(m);
}

gboolean cpu_monitor_tick(gpointer user_data) {
    CpuMonitor *m = (CpuMonitor *)user_data;
    metrics_collector_sample(m->collector, m->snapshot, m->interval_seconds);
    return G_SOURCE_CONTINUE;
}

CpuTopology_t *cpu_monitor_topology(CpuMonitor *m) { return m ? m->topo : NULL; }
MetricsSnapshot_t *cpu_monitor_snapshot(CpuMonitor *m) { return m ? m->snapshot : NULL; }
MetricsCollector *cpu_monitor_collector(CpuMonitor *m) { return m ? m->collector : NULL; }
double cpu_monitor_interval(CpuMonitor *m) { return m ? m->interval_seconds : 1.0; }
const char *cpu_monitor_error_banner(CpuMonitor *m) { return m ? m->error_banner : NULL; }
const LayoutParams_t *cpu_monitor_layout(CpuMonitor *m) { return m ? &m->layout : NULL; }

void cpu_monitor_set_interval(CpuMonitor *m, double interval_seconds) {
    if (!m) return;
    if (interval_seconds <= 0.0) return;
    m->interval_seconds = interval_seconds;
}
