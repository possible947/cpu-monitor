/*
 * cpu_monitor_types.h — shared plain-data types used across the data,
 * logic and ui layers. Kept dependency-free (only GLib basic types) to
 * avoid cross-layer header coupling.
 */
#pragma once

#include <glib.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CPU_MONITOR_MODEL_LEN 128
#define CPU_MONITOR_LOAD_HISTORY 60

/* Frequency operating mode, relative to per-socket max frequency. */
typedef enum {
    FREQ_MODE_UNKNOWN = 0,
    FREQ_MODE_LFM,      /* < 50% of max: power-saving */
    FREQ_MODE_NOMINAL,  /* 50-95% of max: normal */
    FREQ_MODE_TURBO     /* > 95% of max: boost */
} FreqMode;

/* CPU load category, spec Section 2.1. */
typedef enum {
    LOAD_IDLE = 0,      /* 0-25% */
    LOAD_MODERATE,      /* 26-60% */
    LOAD_HIGH,          /* 61-85% */
    LOAD_CRITICAL       /* 86-100% */
} LoadCategory;

/* Temperature status, spec Section 2.3. */
typedef enum {
    TEMP_STATUS_NA = 0,
    TEMP_STATUS_NORMAL,   /* < 60C */
    TEMP_STATUS_WARNING,  /* 60-75C */
    TEMP_STATUS_HOT,      /* 76-85C */
    TEMP_STATUS_CRITICAL  /* > 85C */
} TempStatus;

/* Per-socket baseline parameters (Stage 2, CPUID + MSR or fallback). */
typedef struct {
    int id;                          /* physical_package_id */
    char model[CPU_MONITOR_MODEL_LEN];
    double base_mhz;                 /* -1.0 if unknown */
    double max_mhz;                  /* -1.0 if unknown */
    double p1_watts;                 /* -1.0 if unknown ("N/A") */
    double p2_watts;                 /* -1.0 if unknown ("N/A") */
    double tjmax_c;                  /* -1.0 if unknown ("N/A") */
    int representative_cpu;          /* logical CPU used for MSR reads */
} SocketInfo_t;

/* One NUMA node and its member logical CPUs. */
typedef struct {
    int node_id;
    int *thread_ids;   /* g_new array, length thread_count */
    guint thread_count;
} NumaNode_t;

/* Full system topology, gathered once at startup (Stage 1). */
typedef struct {
    int num_cpus;              /* total logical threads */
    int num_sockets;
    int num_numa_nodes;
    int cores_per_socket;
    int threads_per_core;

    SocketInfo_t *sockets;     /* g_new array, length num_sockets */
    NumaNode_t *numa_nodes;    /* g_new array, length num_numa_nodes */

    int *cpu_to_socket;        /* g_new array, length num_cpus */
    int *cpu_to_numa;          /* g_new array, length num_cpus */

    gboolean msr_available;
    gboolean pcm_available;
} CpuTopology_t;

/* Per-thread runtime metric. */
typedef struct {
    int thread_id;
    double load_percent;   /* -1.0 if invalid */
    double freq_mhz;       /* -1.0 if invalid */
    FreqMode freq_mode;
} ThreadMetric_t;

/* Per-socket runtime metric. */
typedef struct {
    int socket_id;
    double temp_c;          /* -1.0 if "N/A" */
    double package_watts;   /* -1.0 if "N/A" */
    double dram_watts;      /* -1.0 if "N/A" */
    TempStatus temp_status;
} SocketMetric_t;

/* Shared snapshot updated by the timer callback and read by the UI.
 * Protected by `mutex`. */
typedef struct {
    GMutex mutex;

    ThreadMetric_t *threads;   /* g_new array, length num_cpus */
    int num_threads;

    SocketMetric_t *sockets;   /* g_new array, length num_sockets */
    int num_sockets;

    gint64 last_update_usec;   /* g_get_monotonic_time() at last tick */
    double delta_seconds;      /* actual elapsed time since previous tick */

    gboolean msr_available;
    gboolean pcm_available;
} MetricsSnapshot_t;

#ifdef __cplusplus
}
#endif
