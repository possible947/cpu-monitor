/*
 * metrics_collector.c — Stage 4 runtime orchestration.
 *
 * Collects per-thread load% + freq from /proc/stat and sysfs, and
 * per-socket power + temp from PCM (primary) or sysfs/powercap+coretemp
 * fallback. Writes into the shared MetricsSnapshot_t under its GMutex.
 */
#include "data/metrics_collector.h"
#include "logic/cpu_monitor.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

extern bool pcm_available(void);
extern int  pcm_socket_count(void);
extern bool pcm_sample(void);
extern double pcm_socket_package_watts(int socket);
extern double pcm_socket_dram_watts(int socket);
extern double pcm_socket_temperature_c(int socket);
extern void pcm_set_tjmax(int socket, double tjmax_c);
extern void pcm_set_interval_seconds(double secs);

struct MetricsCollector {
    CpuTopology_t *topo;
    SysfsReader   *sysfs;
};

MetricsCollector *metrics_collector_new(CpuTopology_t *topo) {
    MetricsCollector *c = g_new0(MetricsCollector, 1);
    c->topo = topo;
    c->sysfs = sysfs_reader_new(topo->num_cpus, topo->num_sockets);

    /* Feed TjMax into the PCM wrapper so it can compute temperatures. */
    if (pcm_available()) {
        for (int i = 0; i < topo->num_sockets; i++) {
            if (topo->sockets[i].tjmax_c > 0.0) {
                pcm_set_tjmax(i, topo->sockets[i].tjmax_c);
            }
        }
    }
    return c;
}

void metrics_collector_free(MetricsCollector *c) {
    if (!c) return;
    sysfs_reader_free(c->sysfs);
    g_free(c);
}

SysfsReader *metrics_collector_sysfs(MetricsCollector *c) {
    return c ? c->sysfs : NULL;
}

static void collect_thread_metrics(MetricsCollector *c, MetricsSnapshot_t *snap) {
    double *loads = g_new(double, c->topo->num_cpus);
    gboolean got_loads = sysfs_reader_read_proc_stat_loads(c->sysfs, loads);

    g_mutex_lock(&snap->mutex);
    for (int i = 0; i < snap->num_threads; i++) {
        ThreadMetric_t *tm = &snap->threads[i];
        tm->thread_id = i;

        if (got_loads && loads[i] >= 0.0) {
            tm->load_percent = loads[i];
        } else {
            tm->load_percent = -1.0;
        }

        double freq = sysfs_reader_cpu_freq_mhz(c->sysfs, i);
        tm->freq_mhz = freq;

        tm->freq_mode = (c->topo->sockets[0].max_mhz > 0.0)
            ? freq_mode_from_freq(freq, c->topo->sockets[0].max_mhz)
            : FREQ_MODE_UNKNOWN;
    }
    g_mutex_unlock(&snap->mutex);
    g_free(loads);
}

void metrics_collector_sample(MetricsCollector *c, MetricsSnapshot_t *snap,
                              double delta_seconds) {
    if (!c || !snap || !c->topo) return;

    pcm_set_interval_seconds(delta_seconds);

    collect_thread_metrics(c, snap);

    gboolean use_pcm = pcm_available() && pcm_sample();

    if (use_pcm) {
        int pcm_sockets = pcm_socket_count();
        int count = MIN(pcm_sockets, snap->num_sockets);
        g_mutex_lock(&snap->mutex);
        for (int i = 0; i < count; i++) {
            SocketMetric_t *sm = &snap->sockets[i];
            sm->socket_id = c->topo->sockets[i].id;

            double temp = pcm_socket_temperature_c(i);
            sm->temp_c = temp;
            sm->temp_status = temp_status_from_temp(temp);

            double pkg_w = pcm_socket_package_watts(i);
            sm->package_watts = pkg_w;

            double dram_w = pcm_socket_dram_watts(i);
            sm->dram_watts = dram_w;
        }
        g_mutex_unlock(&snap->mutex);
    } else {
        /* Fallback: sysfs coretemp (temp) + powercap RAPL (watts). */
        g_mutex_lock(&snap->mutex);
        for (int i = 0; i < snap->num_sockets; i++) {
            SocketMetric_t *sm = &snap->sockets[i];
            sm->socket_id = c->topo->sockets[i].id;

            double temp = sysfs_reader_hwmon_temp_c(c->sysfs, i);
            sm->temp_c = temp;
            sm->temp_status = temp_status_from_temp(temp);

            sm->package_watts = sysfs_reader_powercap_package_watts(c->sysfs, i, delta_seconds);
            sm->dram_watts = sysfs_reader_powercap_dram_watts(c->sysfs, i, delta_seconds);
        }
        g_mutex_unlock(&snap->mutex);
    }

    g_mutex_lock(&snap->mutex);
    snap->last_update_usec = g_get_monotonic_time();
    snap->delta_seconds = delta_seconds;
    snap->msr_available = c->topo->msr_available;
    snap->pcm_available = pcm_available();
    g_mutex_unlock(&snap->mutex);
}
