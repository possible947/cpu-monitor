/*
 * cpu_info.c — Stage 1: system configuration detection (topology).
 *
 * Reads lscpu (popen) for model name / frequency hints, then builds the
 * authoritative CPU-to-socket and CPU-to-NUMA-node maps from sysfs
 * (physical_package_id and node N cpulists), which is always available
 * without shelling out and does not depend on lscpu's text format.
 *
 * Testability: sysfs/procfs root can be overridden via the
 * CPU_MONITOR_SYSFS_ROOT environment variable so tests can use a temp
 * directory with fabricated files.
 */
#define _GNU_SOURCE

#include "data/cpu_info.h"

#include <errno.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysinfo.h>
#include <unistd.h>

#define LSCPU_MODEL_KEY "Model name:"
#define LSCPU_MAXMHZ_KEY "CPU max MHz:"
#define LSCPU_MINMHZ_KEY "CPU min MHz:"

typedef struct {
    char model[CPU_MONITOR_MODEL_LEN];
    double max_mhz;
    double min_mhz;
    gboolean valid;
} LscpuInfo;

/* ---- sysfs root override helper ---- */

static char *sysfs_build_path(const char *rel) {
    const char *root = g_getenv("CPU_MONITOR_SYSFS_ROOT");
    if (root && *root)
        return g_strdup_printf("%s%s", root, rel);
    return g_strdup(rel);
}

static gboolean sysfs_fexists(const char *rel) {
    char *full = sysfs_build_path(rel);
    gboolean ok = (access(full, R_OK) == 0);
    g_free(full);
    return ok;
}

static FILE *sysfs_fopen(const char *rel, const char *mode) {
    char *full = sysfs_build_path(rel);
    FILE *fp = fopen(full, mode);
    if (!fp) {
        if (errno == EACCES)
            g_warning("cpu_info: permission denied: %s", full);
        else if (errno != ENOENT)
            g_warning("cpu_info: open %s: %s", full, g_strerror(errno));
    }
    g_free(full);
    return fp;
}

static DIR *sysfs_opendir(const char *rel) {
    char *full = sysfs_build_path(rel);
    DIR *d = opendir(full);
    if (!d && errno != ENOENT)
        g_info("cpu_info: opendir %s: %s", full, g_strerror(errno));
    g_free(full);
    return d;
}

/* ---- helpers ---- */

static void trim(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' ||
                       s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    char *start = s;
    while (*start == ' ' || *start == '\t') start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
}

static gboolean run_lscpu(LscpuInfo *out) {
    memset(out, 0, sizeof(*out));
    out->max_mhz = -1.0;
    out->min_mhz = -1.0;

    FILE *fp = popen("lscpu 2>/dev/null", "r");
    if (!fp) {
        g_warning("cpu_info: popen(lscpu) failed: %s", g_strerror(errno));
        return FALSE;
    }

    char line[512];
    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, LSCPU_MODEL_KEY, strlen(LSCPU_MODEL_KEY)) == 0) {
            char *val = line + strlen(LSCPU_MODEL_KEY);
            trim(val);
            g_strlcpy(out->model, val, sizeof(out->model));
        } else if (strncmp(line, LSCPU_MAXMHZ_KEY, strlen(LSCPU_MAXMHZ_KEY)) == 0) {
            char *val = line + strlen(LSCPU_MAXMHZ_KEY);
            trim(val);
            out->max_mhz = g_ascii_strtod(val, NULL);
        } else if (strncmp(line, LSCPU_MINMHZ_KEY, strlen(LSCPU_MINMHZ_KEY)) == 0) {
            char *val = line + strlen(LSCPU_MINMHZ_KEY);
            trim(val);
            out->min_mhz = g_ascii_strtod(val, NULL);
        }
    }

    int status = pclose(fp);
    if (status != 0)
        g_debug("cpu_info: lscpu exited with status %d", status);

    out->valid = (out->model[0] != '\0');
    return out->valid;
}

static gboolean read_cpuinfo_fallback(LscpuInfo *out) {
    memset(out, 0, sizeof(*out));
    out->max_mhz = -1.0;
    out->min_mhz = -1.0;

    FILE *fp = sysfs_fopen("/proc/cpuinfo", "r");
    if (!fp) return FALSE;

    char line[512];
    gboolean got_model = FALSE, got_mhz = FALSE;
    while (fgets(line, sizeof(line), fp) != NULL && (!got_model || !got_mhz)) {
        if (!got_model && strncmp(line, "model name", 10) == 0) {
            char *colon = strchr(line, ':');
            if (colon) {
                char *val = colon + 1;
                trim(val);
                g_strlcpy(out->model, val, sizeof(out->model));
                got_model = TRUE;
            }
        } else if (!got_mhz && strncmp(line, "cpu MHz", 7) == 0) {
            char *colon = strchr(line, ':');
            if (colon) {
                char *val = colon + 1;
                trim(val);
                out->max_mhz = g_ascii_strtod(val, NULL);
                out->min_mhz = out->max_mhz;
                got_mhz = TRUE;
            }
        }
    }
    fclose(fp);

    out->valid = got_model;
    return out->valid;
}

/* Parses a Linux cpulist string ("0-15,32-47") into an array of ints. */
static int *parse_cpulist(const char *cpulist, guint *out_count) {
    GArray *arr = g_array_new(FALSE, FALSE, sizeof(int));
    char *copy = g_strdup(cpulist);
    trim(copy);

    char **ranges = g_strsplit(copy, ",", -1);
    for (int i = 0; ranges[i] != NULL; i++) {
        if (ranges[i][0] == '\0') continue;
        char *dash = strchr(ranges[i], '-');
        if (dash) {
            *dash = '\0';
            int lo = atoi(ranges[i]);
            int hi = atoi(dash + 1);
            for (int c = lo; c <= hi; c++)
                g_array_append_val(arr, c);
        } else {
            int v = atoi(ranges[i]);
            g_array_append_val(arr, v);
        }
    }
    g_strfreev(ranges);
    g_free(copy);

    *out_count = arr->len;
    return (int *)g_array_free(arr, FALSE);
}

/* Count logical CPUs by scanning sysfs cpuN/topology dirs. */
static int count_sysfs_cpus(void) {
    DIR *d = sysfs_opendir("/sys/devices/system/cpu");
    if (!d) return -1;
    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        int cpu;
        if (sscanf(ent->d_name, "cpu%d", &cpu) == 1 && cpu >= 0) {
            char path[256];
            g_snprintf(path, sizeof(path),
                       "/sys/devices/system/cpu/cpu%d/topology/physical_package_id", cpu);
            if (sysfs_fexists(path)) count++;
        }
    }
    closedir(d);
    return count > 0 ? count : -1;
}

/* Builds cpu_to_socket[] from sysfs physical_package_id. */
static int detect_sockets(CpuTopology_t *topo) {
    topo->cpu_to_socket = g_new(int, topo->num_cpus);
    GHashTable *seen = g_hash_table_new(NULL, NULL);

    for (int cpu = 0; cpu < topo->num_cpus; cpu++) {
        char rel[256];
        g_snprintf(rel, sizeof(rel),
                   "/sys/devices/system/cpu/cpu%d/topology/physical_package_id", cpu);
        int pkg = 0;
        FILE *fp = sysfs_fopen(rel, "r");
        if (fp) {
            if (fscanf(fp, "%d", &pkg) != 1) {
                pkg = 0;
                g_warning("cpu_info: failed to parse %s", rel);
            }
            fclose(fp);
        } else {
            g_info("cpu_info: cannot read %s, assuming socket 0 for cpu%d", rel, cpu);
        }
        topo->cpu_to_socket[cpu] = pkg;
        g_hash_table_insert(seen, GINT_TO_POINTER(pkg), GINT_TO_POINTER(1));
    }

    int num_sockets = (int)g_hash_table_size(seen);
    g_hash_table_destroy(seen);
    return num_sockets > 0 ? num_sockets : 1;
}

/* Builds numa_nodes[] and cpu_to_numa[] from /sys/devices/system/node/node*. */
static void detect_numa(CpuTopology_t *topo) {
    topo->cpu_to_numa = g_new(int, topo->num_cpus);
    for (int i = 0; i < topo->num_cpus; i++) topo->cpu_to_numa[i] = 0;

    DIR *d = sysfs_opendir("/sys/devices/system/node");
    GArray *nodes = g_array_new(FALSE, FALSE, sizeof(NumaNode_t));

    if (d) {
        struct dirent *ent;
        GArray *node_ids = g_array_new(FALSE, FALSE, sizeof(int));
        while ((ent = readdir(d)) != NULL) {
            int nid;
            if (sscanf(ent->d_name, "node%d", &nid) == 1)
                g_array_append_val(node_ids, nid);
        }
        closedir(d);

        /* sort so node order in the UI is deterministic */
        int *ids = (int *)node_ids->data;
        guint n = node_ids->len;
        for (guint i = 0; i < n; i++)
            for (guint j = i + 1; j < n; j++)
                if (ids[j] < ids[i]) { int t = ids[i]; ids[i] = ids[j]; ids[j] = t; }

        for (guint i = 0; i < n; i++) {
            int nid = ids[i];
            char rel[256];
            g_snprintf(rel, sizeof(rel), "/sys/devices/system/node/node%d/cpulist", nid);
            FILE *fp = sysfs_fopen(rel, "r");
            if (!fp) continue;
            char buf[1024] = {0};
            if (!fgets(buf, sizeof(buf), fp)) buf[0] = '\0';
            fclose(fp);

            NumaNode_t node;
            node.node_id = nid;
            node.thread_ids = parse_cpulist(buf, &node.thread_count);
            for (guint t = 0; t < node.thread_count; t++) {
                int cpu = node.thread_ids[t];
                if (cpu >= 0 && cpu < topo->num_cpus) topo->cpu_to_numa[cpu] = nid;
            }
            g_array_append_val(nodes, node);
        }
        g_array_free(node_ids, TRUE);
    } else {
        g_info("cpu_info: /sys/devices/system/node unavailable, single NUMA node");
        NumaNode_t node;
        node.node_id = 0;
        node.thread_count = (guint)topo->num_cpus;
        node.thread_ids = g_new(int, topo->num_cpus);
        for (int i = 0; i < topo->num_cpus; i++) node.thread_ids[i] = i;
        g_array_append_val(nodes, node);
    }

    topo->num_numa_nodes = (int)nodes->len;
    topo->numa_nodes = (NumaNode_t *)g_array_free(nodes, FALSE);
}

static int detect_core_id(int cpu) {
    char rel[256];
    g_snprintf(rel, sizeof(rel), "/sys/devices/system/cpu/cpu%d/topology/core_id", cpu);
    FILE *fp = sysfs_fopen(rel, "r");
    if (!fp) return -1;
    int core_id = -1;
    if (fscanf(fp, "%d", &core_id) != 1) core_id = -1;
    fclose(fp);
    return core_id;
}

/* ---- public API ---- */

CpuTopology_t *cpu_info_detect(void) {
    CpuTopology_t *topo = g_new0(CpuTopology_t, 1);

    topo->num_cpus = count_sysfs_cpus();
    if (topo->num_cpus <= 0) {
        int n = get_nprocs();
        if (n <= 0) n = 1;
        topo->num_cpus = n;
    }

    LscpuInfo lscpu_info;
    if (!run_lscpu(&lscpu_info)) {
        g_warning("cpu_info: lscpu unavailable, falling back to /proc/cpuinfo");
        read_cpuinfo_fallback(&lscpu_info);
    }
    if (!lscpu_info.valid) {
        g_warning("cpu_info: could not determine CPU model name");
        g_strlcpy(lscpu_info.model, "Unknown CPU", sizeof(lscpu_info.model));
    }

    topo->num_sockets = detect_sockets(topo);
    detect_numa(topo);

    /* Build per-socket info: representative CPU + model + fallback freqs.
     * Real base/max frequency and P1/P2/TjMax are filled in later by
     * msr_params.c when MSR/CPUID access is available. */
    topo->sockets = g_new0(SocketInfo_t, topo->num_sockets);
    GHashTable *socket_index = g_hash_table_new(NULL, NULL);
    int next_index = 0;
    int *cores_seen_count = g_new0(int, topo->num_sockets);
    GHashTable **core_ids_per_socket = g_new0(GHashTable *, topo->num_sockets);
    for (int i = 0; i < topo->num_sockets; i++) {
        core_ids_per_socket[i] = g_hash_table_new(NULL, NULL);
    }

    for (int cpu = 0; cpu < topo->num_cpus; cpu++) {
        int pkg = topo->cpu_to_socket[cpu];
        gpointer existing = g_hash_table_lookup(socket_index, GINT_TO_POINTER(pkg));
        int idx;
        if (existing == NULL) {
            idx = next_index++;
            g_hash_table_insert(socket_index, GINT_TO_POINTER(pkg), GINT_TO_POINTER(idx + 1));
            topo->sockets[idx].id = pkg;
            topo->sockets[idx].representative_cpu = cpu;
            g_strlcpy(topo->sockets[idx].model, lscpu_info.model, sizeof(topo->sockets[idx].model));
            topo->sockets[idx].base_mhz = lscpu_info.min_mhz;
            topo->sockets[idx].max_mhz = lscpu_info.max_mhz;
            topo->sockets[idx].p1_watts = -1.0;
            topo->sockets[idx].p2_watts = -1.0;
            topo->sockets[idx].tjmax_c = -1.0;
        } else {
            idx = GPOINTER_TO_INT(existing) - 1;
        }

        int core_id = detect_core_id(cpu);
        if (core_id >= 0 && !g_hash_table_contains(core_ids_per_socket[idx], GINT_TO_POINTER(core_id))) {
            g_hash_table_insert(core_ids_per_socket[idx], GINT_TO_POINTER(core_id), GINT_TO_POINTER(1));
            cores_seen_count[idx]++;
        }
    }

    /* cores_per_socket / threads_per_core: use the first socket (spec
     * assumes symmetric sockets). */
    topo->cores_per_socket = cores_seen_count[0] > 0 ? cores_seen_count[0] : 1;
    int threads_in_socket0 = 0;
    for (int cpu = 0; cpu < topo->num_cpus; cpu++) {
        if (topo->cpu_to_socket[cpu] == topo->sockets[0].id) threads_in_socket0++;
    }
    topo->threads_per_core = (topo->cores_per_socket > 0)
        ? (threads_in_socket0 / topo->cores_per_socket) : 1;
    if (topo->threads_per_core <= 0) topo->threads_per_core = 1;

    for (int i = 0; i < topo->num_sockets; i++)
        g_hash_table_destroy(core_ids_per_socket[i]);
    g_free(core_ids_per_socket);
    g_free(cores_seen_count);
    g_hash_table_destroy(socket_index);

    topo->msr_available = FALSE;
    topo->pcm_available = FALSE;

    g_info("cpu_info: detected %d logical CPUs, %d sockets, %d NUMA nodes, "
           "%d cores/socket, %d threads/core, model=\"%s\"",
           topo->num_cpus, topo->num_sockets, topo->num_numa_nodes,
           topo->cores_per_socket, topo->threads_per_core, lscpu_info.model);

    return topo;
}

void cpu_info_free(CpuTopology_t *topo) {
    if (!topo) return;
    g_free(topo->sockets);
    if (topo->numa_nodes) {
        for (int i = 0; i < topo->num_numa_nodes; i++)
            g_free(topo->numa_nodes[i].thread_ids);
        g_free(topo->numa_nodes);
    }
    g_free(topo->cpu_to_socket);
    g_free(topo->cpu_to_numa);
    g_free(topo);
}
