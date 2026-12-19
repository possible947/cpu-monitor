/*
 * msr_params.c — Stage 2/1.3: CPUID and MSR baseline parameter collection
 * and Stage 3 runtime access check.
 *
 * Shares its capability probe result (msr_is_available) with the PCM
 * wrapper so the two modules do not probe twice.
 */
#define _GNU_SOURCE

#include "data/msr_params.h"

#include <cpuid.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/capability.h>

static gboolean g_msr_checked = FALSE;
static gboolean g_msr_available = FALSE;

static gboolean probe_has_cap_sys_rawio(void) {
    cap_t caps = cap_get_proc();
    if (!caps) {
        g_info("msr_params: cap_get_proc() failed (%s); MSRs may be inaccessible",
               g_strerror(errno));
        return FALSE;
    }

    cap_flag_value_t value = 0;
    int ret = cap_get_flag(caps, CAP_SYS_RAWIO, CAP_EFFECTIVE, &value);
    cap_free(&caps);

    if (ret != 0) {
        g_info("msr_params: cap_get_flag() failed (%s)", g_strerror(errno));
        return FALSE;
    }
    return value == 1;
}

static gboolean probe_msr_device(void) {
    const char *path = "/dev/cpu/0/msr";
    if (access(path, R_OK) == 0) return TRUE;

    /* Fallback: try any online CPU directory. */
    DIR *d = opendir("/dev/cpu");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            unsigned int cpu;
            if (sscanf(ent->d_name, "%u", &cpu) == 1) {
                char devpath[64];
                snprintf(devpath, sizeof(devpath), "/dev/cpu/%u/msr", cpu);
                if (access(devpath, R_OK) == 0) {
                    closedir(d);
                    return TRUE;
                }
            }
        }
        closedir(d);
    }
    return FALSE;
}

gboolean msr_check_access(void) {
    if (g_msr_checked) return g_msr_available;
    g_msr_checked = TRUE;

    gboolean has_cap = probe_has_cap_sys_rawio();
    gboolean has_device = probe_msr_device();
    g_msr_available = has_cap && has_device;

    if (!g_msr_available) {
        g_warning("msr_params: MSR access unavailable "
                  "(CAP_SYS_RAWIO=%s, /dev/cpu/0/msr=%s). "
                  "Hint: 'sudo setcap cap_sys_rawio=ep ./cpu-monitor' (or run as root) "
                  "and ensure 'modprobe msr' is loaded.",
                  has_cap ? "set" : "unset",
                  has_device ? "readable" : "unreadable");
    } else {
        g_debug("msr_params: MSR access OK (CAP_SYS_RAWIO set, msr device readable)");
    }
    return g_msr_available;
}

gboolean msr_is_available(void) {
    if (!g_msr_checked) msr_check_access();
    return g_msr_available;
}

/* pread() on /dev/cpu/<cpu>/msr. MSR register address is passed as the
 * pread offset (the kernel interprets the lseek/pread offset as the MSR). */
static gboolean msr_read64(int cpu, uint64_t reg, uint64_t *out_val) {
    char path[64];
    snprintf(path, sizeof(path), "/dev/cpu/%d/msr", cpu);
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        g_info("msr_params: open(%s) failed: %s", path, g_strerror(errno));
        return FALSE;
    }
    uint64_t val = 0;
    ssize_t n = pread(fd, &val, sizeof(val), (off_t)reg);
    close(fd);
    if (n != sizeof(val)) {
        g_info("msr_params: pread MSR 0x%lx on cpu%d failed: %s",
               (unsigned long)reg, cpu, g_strerror(errno));
        return FALSE;
    }
    *out_val = val;
    return TRUE;
}

/* CPUID leaf 0x16: EAX=base freq (MHz), EBX=max freq (MHz), ECX=bus freq. */
static gboolean cpuid_get_freq_mhz(uint32_t *base_mhz, uint32_t *max_mhz) {
    unsigned int eax, ebx, ecx, edx;
    unsigned int level = __get_cpuid_max(0, 0);
    if (level < 0x16) return FALSE;
    __cpuid_count(0x16, 0, eax, ebx, ecx, edx);
    if (eax == 0 && ebx == 0) return FALSE;
    *base_mhz = eax;
    *max_mhz = ebx;
    return TRUE;
}

#define MSR_RAPL_POWER_UNIT   0x606
#define MSR_PKG_POWER_LIMIT   0x610
#define MSR_IA32_TEMPERATURE  0x1A2
#define MSR_TURBO_RATIO_LIMIT 0x1A4

static double decode_tjmax(uint64_t therm_target) {
    /* bits 16-23 of IA32_TEMPERATURE_TARGET (MSR 0x1A2): TjMax in °C */
    uint64_t tjmax_field = (therm_target >> 16) & 0xFF;
    if (tjmax_field == 0) return -1.0;
    return (double)tjmax_field;
}

static gboolean decode_power_limits(uint64_t unit_val, uint64_t limit_val,
                                    double *p1_w, double *p2_w) {
    uint64_t units_field = unit_val & 0xF;
    if (units_field == 0) return FALSE;
    double watts_per_unit = 1.0 / (double)(1ULL << units_field);

    uint64_t p1_field = limit_val & 0x7FFF;
    uint64_t p2_field = (limit_val >> 32) & 0x7FFF;

    *p1_w = (double)p1_field * watts_per_unit;
    *p2_w = (double)p2_field * watts_per_unit;
    return TRUE;
}

void msr_read_socket_params(CpuTopology_t *topo) {
    if (!topo || !topo->sockets) return;
    if (!msr_is_available()) {
        g_info("msr_params: MSR not available, skipping CPUID/MSR baseline params");
        return;
    }

    uint32_t cpuid_base = 0, cpuid_max = 0;
    gboolean have_cpuid_freq = cpuid_get_freq_mhz(&cpuid_base, &cpuid_max);
    if (have_cpuid_freq) {
        g_info("msr_params: CPUID leaf 0x16 -> base=%u MHz, max=%u MHz",
               cpuid_base, cpuid_max);
    }

    for (int i = 0; i < topo->num_sockets; i++) {
        SocketInfo_t *s = &topo->sockets[i];
        int cpu = s->representative_cpu;

        if (have_cpuid_freq) {
            if (cpuid_base > 0) s->base_mhz = (double)cpuid_base;
            if (cpuid_max > 0)  s->max_mhz  = (double)cpuid_max;
        }

        uint64_t unit_val = 0, limit_val = 0, therm_val = 0;
        gboolean got_units = msr_read64(cpu, MSR_RAPL_POWER_UNIT, &unit_val);
        gboolean got_limit = msr_read64(cpu, MSR_PKG_POWER_LIMIT, &limit_val);
        gboolean got_therm = msr_read64(cpu, MSR_IA32_TEMPERATURE, &therm_val);

        if (got_units && got_limit) {
            double p1 = -1.0, p2 = -1.0;
            if (decode_power_limits(unit_val, limit_val, &p1, &p2)) {
                if (p1 > 0) s->p1_watts = p1;
                if (p2 > 0) s->p2_watts = p2;
                g_debug("msr_params: socket %d P1=%.2fW P2=%.2fW", s->id, p1, p2);
            }
        } else {
            g_info("msr_params: socket %d: MSR 0x610 or 0x606 read failed", s->id);
        }

        if (got_therm) {
            double tjmax = decode_tjmax(therm_val);
            if (tjmax > 0) s->tjmax_c = tjmax;
            g_debug("msr_params: socket %d TjMax=%.0f C", s->id, tjmax);
        } else {
            g_info("msr_params: socket %d: MSR 0x1A2 read failed", s->id);
        }

        uint64_t turbo_val = 0;
        if (msr_read64(cpu, MSR_TURBO_RATIO_LIMIT, &turbo_val)) {
            g_debug("msr_params: socket %d TURBO_RATIO_LIMIT=0x%016lx", s->id,
                    (unsigned long)turbo_val);
        }
    }
}
