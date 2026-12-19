/*
 * main_cli.c — entry point for the CLI pseudo-graphical interface
 * (`make cli` target, spec §1.1). Mirrors main.c's startup sequence but
 * hands off to cli_run() instead of GTK.
 */
#include "utils/logger.h"
#include "logic/cpu_monitor.h"
#include "ui_cli/cli_main.h"
#include "cpu_monitor_types.h"

#include <glib.h>
#include <getopt.h>
#include <string.h>
#include <stdio.h>

static double parse_interval(int argc, char **argv) {
    static struct option long_opts[] = {
        {"interval", required_argument, NULL, 'i'},
        {0, 0, 0, 0},
    };
    double interval = 1.0;
    int c;
    while ((c = getopt_long(argc, argv, "", long_opts, NULL)) != -1) {
        if (c == 'i') {
            interval = g_ascii_strtod(optarg, NULL);
            if (interval <= 0.0) {
                g_warning("main_cli: invalid interval '%s', defaulting to 1.0", optarg);
                interval = 1.0;
            }
        }
    }
    return interval;
}

int main(int argc, char **argv) {
    double interval = parse_interval(argc, argv);

    logger_init("logs");

    g_info("main_cli: CPU-Monitor (CLI) starting (interval %.2f s)", interval);

    CpuMonitor *monitor = cpu_monitor_new(interval);
    if (!monitor) {
        g_critical("main_cli: failed to initialize cpu_monitor");
        logger_shutdown();
        return 1;
    }

    CpuTopology_t *topo = cpu_monitor_topology(monitor);
    g_info("main_cli: topology: %d CPUs, %d sockets, %d NUMA nodes, MSR=%s, PCM=%s",
           topo->num_cpus, topo->num_sockets, topo->num_numa_nodes,
           topo->msr_available ? "available" : "unavailable",
           topo->pcm_available ? "available" : "unavailable");

    const char *banner = cpu_monitor_error_banner(monitor);
    if (banner) fprintf(stderr, "%s\n", banner);

    int status = cli_run(monitor);

    cpu_monitor_free(monitor);
    logger_shutdown();
    return status;
}
