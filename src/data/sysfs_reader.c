/*
 * sysfs_reader.c — generic sysfs/procfs access helpers.
 */
#include "data/sysfs_reader.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>

#define ENV_ROOT "CPU_MONITOR_SYSFS_ROOT"

struct SysfsReader {
    int num_cpus;
    int num_sockets;

    /* /proc/stat delta tracking, arrays sized num_cpus */
    guint64 *prev_total;
    guint64 *prev_idle;
    gboolean have_prev;

    /* hwmon coretemp package-temp path per socket ("" if not found) */
    char **hwmon_package_temp_path;

    /* powercap RAPL paths per socket */
    char **rapl_package_energy_path;
    char **rapl_package_max_energy_path;
    char **rapl_dram_energy_path;
    char **rapl_dram_max_energy_path;
    guint64 *prev_package_energy_uj;
    guint64 *prev_dram_energy_uj;
    gboolean *have_prev_package_energy;
    gboolean *have_prev_dram_energy;
};

static void build_path(char *buf, size_t bufsz, const char *rel) {
    const char *root = g_getenv(ENV_ROOT);
    if (root && *root) {
        g_snprintf(buf, bufsz, "%s%s", root, rel);
    } else {
        g_strlcpy(buf, rel, bufsz);
    }
}

gboolean sysfs_check_access(const char *path) {
    char full[1024];
    build_path(full, sizeof(full), path);
    return access(full, R_OK) == 0;
}

static FILE *sysfs_fopen(const char *rel, const char *mode) {
    char full[1024];
    build_path(full, sizeof(full), rel);
    FILE *fp = fopen(full, mode);
    if (!fp) {
        if (errno == EACCES) {
            g_warning("sysfs_reader: permission denied reading %s", full);
        } else if (errno != ENOENT) {
            g_warning("sysfs_reader: failed to open %s: %s", full, g_strerror(errno));
        } else {
            g_debug("sysfs_reader: %s does not exist", full);
        }
    }
    return fp;
}

static gboolean read_first_line_ll(const char *rel, guint64 *out) {
    FILE *fp = sysfs_fopen(rel, "r");
    if (!fp) return FALSE;
    gboolean ok = fscanf(fp, "%" G_GUINT64_FORMAT, out) == 1;
    fclose(fp);
    if (!ok) g_warning("sysfs_reader: failed to parse integer from %s", rel);
    return ok;
}

static void discover_hwmon(SysfsReader *r) {
    r->hwmon_package_temp_path = g_new0(char *, r->num_sockets);
    for (int i = 0; i < r->num_sockets; i++) r->hwmon_package_temp_path[i] = g_strdup("");

    char hwmon_root[1024];
    build_path(hwmon_root, sizeof(hwmon_root), "/sys/class/hwmon");
    DIR *d = opendir(hwmon_root);
    if (!d) {
        g_info("sysfs_reader: /sys/class/hwmon unavailable, temperature fallback disabled");
        return;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "hwmon", 5) != 0) continue;

        char name_rel[512];
        g_snprintf(name_rel, sizeof(name_rel), "/sys/class/hwmon/%s/name", ent->d_name);
        FILE *nf = sysfs_fopen(name_rel, "r");
        if (!nf) continue;
        char name_buf[64] = {0};
        if (!fgets(name_buf, sizeof(name_buf), nf)) name_buf[0] = '\0';
        fclose(nf);
        g_strchomp(name_buf);
        if (strcmp(name_buf, "coretemp") != 0) continue;

        /* scan temp*_label files for "Package id N" */
        for (int idx = 1; idx <= 64; idx++) {
            char label_rel[512];
            g_snprintf(label_rel, sizeof(label_rel), "/sys/class/hwmon/%s/temp%d_label", ent->d_name, idx);
        FILE *lf = sysfs_fopen(label_rel, "r");
        if (!lf) continue;
            char label_buf[64] = {0};
            if (!fgets(label_buf, sizeof(label_buf), lf)) label_buf[0] = '\0';
            fclose(lf);
            g_strchomp(label_buf);

            int pkg_id = -1;
            if (sscanf(label_buf, "Package id %d", &pkg_id) == 1 &&
                pkg_id >= 0 && pkg_id < r->num_sockets) {
                char input_rel[512];
                g_snprintf(input_rel, sizeof(input_rel), "/sys/class/hwmon/%s/temp%d_input", ent->d_name, idx);
                g_free(r->hwmon_package_temp_path[pkg_id]);
                r->hwmon_package_temp_path[pkg_id] = g_strdup(input_rel);
            }
        }
    }
    closedir(d);
}

static void discover_rapl(SysfsReader *r) {
    r->rapl_package_energy_path = g_new0(char *, r->num_sockets);
    r->rapl_package_max_energy_path = g_new0(char *, r->num_sockets);
    r->rapl_dram_energy_path = g_new0(char *, r->num_sockets);
    r->rapl_dram_max_energy_path = g_new0(char *, r->num_sockets);
    for (int i = 0; i < r->num_sockets; i++) {
        r->rapl_package_energy_path[i] = g_strdup("");
        r->rapl_package_max_energy_path[i] = g_strdup("");
        r->rapl_dram_energy_path[i] = g_strdup("");
        r->rapl_dram_max_energy_path[i] = g_strdup("");
    }

    char rapl_root[1024];
    build_path(rapl_root, sizeof(rapl_root), "/sys/class/powercap/intel-rapl");
    DIR *d = opendir(rapl_root);
    if (!d) {
        g_info("sysfs_reader: /sys/class/powercap/intel-rapl unavailable, power fallback disabled");
        return;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "intel-rapl:", 11) != 0) continue;
        if (strchr(ent->d_name + 11, ':') != NULL) continue; /* skip nested subdomain dirs here */

        char name_rel[512];
        g_snprintf(name_rel, sizeof(name_rel), "/sys/class/powercap/intel-rapl/%s/name", ent->d_name);
        FILE *nf = sysfs_fopen(name_rel, "r");
        if (!nf) continue;
        char name_buf[64] = {0};
        if (!fgets(name_buf, sizeof(name_buf), nf)) name_buf[0] = '\0';
        fclose(nf);
        g_strchomp(name_buf);

        int socket_id = -1;
        if (sscanf(name_buf, "package-%d", &socket_id) != 1) continue;
        if (socket_id < 0 || socket_id >= r->num_sockets) continue;

        char energy_rel[512], maxenergy_rel[512];
        g_snprintf(energy_rel, sizeof(energy_rel), "/sys/class/powercap/intel-rapl/%s/energy_uj", ent->d_name);
        g_snprintf(maxenergy_rel, sizeof(maxenergy_rel), "/sys/class/powercap/intel-rapl/%s/max_energy_range_uj", ent->d_name);
        g_free(r->rapl_package_energy_path[socket_id]);
        g_free(r->rapl_package_max_energy_path[socket_id]);
        r->rapl_package_energy_path[socket_id] = g_strdup(energy_rel);
        r->rapl_package_max_energy_path[socket_id] = g_strdup(maxenergy_rel);

        /* nested dram subdomain: intel-rapl:N:M with name "dram" */
        char pkg_root_rel[512];
        g_snprintf(pkg_root_rel, sizeof(pkg_root_rel), "/sys/class/powercap/intel-rapl/%s", ent->d_name);
        char pkg_root_full[1024];
        build_path(pkg_root_full, sizeof(pkg_root_full), pkg_root_rel);
        DIR *pd = opendir(pkg_root_full);
        if (pd) {
            struct dirent *sub;
            while ((sub = readdir(pd)) != NULL) {
                if (strncmp(sub->d_name, ent->d_name, strlen(ent->d_name)) != 0) continue;
                char sub_name_rel[512];
                g_snprintf(sub_name_rel, sizeof(sub_name_rel), "%s/%s/name", pkg_root_rel, sub->d_name);
                FILE *snf = sysfs_fopen(sub_name_rel, "r");
                if (!snf) continue;
                char sub_name_buf[64] = {0};
                if (!fgets(sub_name_buf, sizeof(sub_name_buf), snf)) sub_name_buf[0] = '\0';
                fclose(snf);
                g_strchomp(sub_name_buf);
                if (strcmp(sub_name_buf, "dram") == 0) {
                    char sub_energy_rel[512], sub_maxenergy_rel[512];
                    g_snprintf(sub_energy_rel, sizeof(sub_energy_rel), "%s/%s/energy_uj", pkg_root_rel, sub->d_name);
                    g_snprintf(sub_maxenergy_rel, sizeof(sub_maxenergy_rel), "%s/%s/max_energy_range_uj", pkg_root_rel, sub->d_name);
                    g_free(r->rapl_dram_energy_path[socket_id]);
                    g_free(r->rapl_dram_max_energy_path[socket_id]);
                    r->rapl_dram_energy_path[socket_id] = g_strdup(sub_energy_rel);
                    r->rapl_dram_max_energy_path[socket_id] = g_strdup(sub_maxenergy_rel);
                }
            }
            closedir(pd);
        }
    }
    closedir(d);
}

SysfsReader *sysfs_reader_new(int num_cpus, int num_sockets) {
    SysfsReader *r = g_new0(SysfsReader, 1);
    r->num_cpus = num_cpus;
    r->num_sockets = num_sockets;
    r->prev_total = g_new0(guint64, num_cpus);
    r->prev_idle = g_new0(guint64, num_cpus);
    r->have_prev = FALSE;

    r->prev_package_energy_uj = g_new0(guint64, num_sockets);
    r->prev_dram_energy_uj = g_new0(guint64, num_sockets);
    r->have_prev_package_energy = g_new0(gboolean, num_sockets);
    r->have_prev_dram_energy = g_new0(gboolean, num_sockets);

    discover_hwmon(r);
    discover_rapl(r);
    return r;
}

void sysfs_reader_free(SysfsReader *r) {
    if (!r) return;
    g_free(r->prev_total);
    g_free(r->prev_idle);
    for (int i = 0; i < r->num_sockets; i++) {
        g_free(r->hwmon_package_temp_path[i]);
        g_free(r->rapl_package_energy_path[i]);
        g_free(r->rapl_package_max_energy_path[i]);
        g_free(r->rapl_dram_energy_path[i]);
        g_free(r->rapl_dram_max_energy_path[i]);
    }
    g_free(r->hwmon_package_temp_path);
    g_free(r->rapl_package_energy_path);
    g_free(r->rapl_package_max_energy_path);
    g_free(r->rapl_dram_energy_path);
    g_free(r->rapl_dram_max_energy_path);
    g_free(r->prev_package_energy_uj);
    g_free(r->prev_dram_energy_uj);
    g_free(r->have_prev_package_energy);
    g_free(r->have_prev_dram_energy);
    g_free(r);
}

double sysfs_reader_cpu_freq_mhz(SysfsReader *r, int cpu) {
    (void)r;
    char rel[256];
    g_snprintf(rel, sizeof(rel), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
    guint64 khz;
    if (!read_first_line_ll(rel, &khz)) return -1.0;
    if (khz == 0 || khz >= 10000000ULL) return -1.0; /* sanity, spec 3.4 */
    return (double)khz / 1000.0;
}

double sysfs_reader_cpu_min_freq_mhz(int cpu) {
    char rel[256];
    g_snprintf(rel, sizeof(rel), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_min_freq", cpu);
    guint64 khz;
    if (!read_first_line_ll(rel, &khz)) return -1.0;
    return (double)khz / 1000.0;
}

double sysfs_reader_cpu_max_freq_mhz(int cpu) {
    char rel[256];
    g_snprintf(rel, sizeof(rel), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
    guint64 khz;
    if (!read_first_line_ll(rel, &khz)) return -1.0;
    return (double)khz / 1000.0;
}

gboolean sysfs_reader_read_proc_stat_loads(SysfsReader *r, double *out_loads) {
    for (int i = 0; i < r->num_cpus; i++) out_loads[i] = -1.0;

    FILE *fp = sysfs_fopen("/proc/stat", "r");
    if (!fp) return FALSE;

    char line[512];
    gboolean any_parsed = FALSE;
    gboolean prior_valid = r->have_prev;

    while (fgets(line, sizeof(line), fp) != NULL) {
        int cpu_id;
        guint64 user, nice, system, idle, iowait, irq, softirq, steal;
        if (sscanf(line, "cpu%d %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
                   " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
                   " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT,
                   &cpu_id, &user, &nice, &system, &idle, &iowait, &irq, &softirq, &steal) == 9) {
            if (cpu_id < 0 || cpu_id >= r->num_cpus) continue;
            guint64 idle_all = idle + iowait;
            guint64 total = user + nice + system + idle_all + irq + softirq + steal;

            if (prior_valid) {
                guint64 prev_total = r->prev_total[cpu_id];
                guint64 prev_idle = r->prev_idle[cpu_id];
                if (total > prev_total) {
                    guint64 delta_total = total - prev_total;
                    guint64 delta_idle = (idle_all >= prev_idle) ? (idle_all - prev_idle) : 0;
                    double load = 100.0 * (double)(delta_total - MIN(delta_total, delta_idle)) / (double)delta_total;
                    if (load < 0.0) load = 0.0;
                    if (load > 100.0) load = 100.0;
                    out_loads[cpu_id] = load;
                    any_parsed = TRUE;
                }
            }

            r->prev_total[cpu_id] = total;
            r->prev_idle[cpu_id] = idle_all;
        }
    }
    fclose(fp);

    r->have_prev = TRUE;
    return prior_valid && any_parsed;
}

double sysfs_reader_hwmon_temp_c(SysfsReader *r, int socket_index) {
    if (socket_index < 0 || socket_index >= r->num_sockets) return -1.0;
    const char *path = r->hwmon_package_temp_path[socket_index];
    if (!path || !*path) return -1.0;

    guint64 milli_c;
    if (!read_first_line_ll(path, &milli_c)) return -1.0;
    gint64 signed_milli = (gint64)milli_c;
    if (signed_milli <= -50000 || signed_milli >= 200000) return -1.0; /* spec 3.4 sanity */
    return (double)signed_milli / 1000.0;
}

static double compute_rapl_watts(const char *energy_path, const char *max_energy_path,
                                  guint64 *prev_energy, gboolean *have_prev, double delta_seconds) {
    if (!energy_path || !*energy_path) return -1.0;
    guint64 energy_now;
    if (!read_first_line_ll(energy_path, &energy_now)) return -1.0;

    if (!*have_prev) {
        *prev_energy = energy_now;
        *have_prev = TRUE;
        return -1.0; /* need a second sample to compute a delta */
    }

    guint64 energy_prev = *prev_energy;
    guint64 delta_uj;
    if (energy_now >= energy_prev) {
        delta_uj = energy_now - energy_prev;
    } else {
        /* wrap-around: add max counter range (spec 2.4) */
        guint64 max_range = 0;
        if (max_energy_path && *max_energy_path) {
            read_first_line_ll(max_energy_path, &max_range);
        }
        delta_uj = (max_range > energy_prev) ? (max_range - energy_prev + energy_now) : energy_now;
    }

    *prev_energy = energy_now;

    if (delta_seconds <= 0.0) return -1.0;
    double joules = (double)delta_uj / 1000000.0;
    return joules / delta_seconds;
}

double sysfs_reader_powercap_package_watts(SysfsReader *r, int socket_index, double delta_seconds) {
    if (socket_index < 0 || socket_index >= r->num_sockets) return -1.0;
    return compute_rapl_watts(r->rapl_package_energy_path[socket_index],
                               r->rapl_package_max_energy_path[socket_index],
                               &r->prev_package_energy_uj[socket_index],
                               &r->have_prev_package_energy[socket_index],
                               delta_seconds);
}

double sysfs_reader_powercap_dram_watts(SysfsReader *r, int socket_index, double delta_seconds) {
    if (socket_index < 0 || socket_index >= r->num_sockets) return -1.0;
    return compute_rapl_watts(r->rapl_dram_energy_path[socket_index],
                               r->rapl_dram_max_energy_path[socket_index],
                               &r->prev_dram_energy_uj[socket_index],
                               &r->have_prev_dram_energy[socket_index],
                               delta_seconds);
}
