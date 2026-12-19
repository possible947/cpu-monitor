/*
 * main.c — entry point (spec Section 3.7, plan Phase 7).
 *
 * Parses --interval N (before GTK initialization so GTK does not reject the
 * unknown option), creates the log dir, initializes the logger, runs
 * Stages 1–3 once, builds the GtkApplication, and hands off to
 * main_window.
 */
#include "utils/logger.h"
#include "logic/cpu_monitor.h"
#include "ui/main_window.h"
#include "cpu_monitor_types.h"

#include <gtk/gtk.h>
#include <getopt.h>
#include <string.h>

static double parse_interval(int argc, char **argv, int *out_optind) {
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
                g_warning("main: invalid interval '%s', defaulting to 1.0", optarg);
                interval = 1.0;
            }
        }
    }
    *out_optind = optind;
    return interval;
}

static void on_activate(GtkApplication *app, gpointer user_data) {
    CpuMonitor *monitor = (CpuMonitor *)user_data;
    main_window_create(app, monitor);
}

int main(int argc, char **argv) {
    int optind = 0;
    double interval = parse_interval(argc, argv, &optind);

    logger_init("logs");

    g_info("main: CPU-Monitor starting (interval %.2f s)", interval);

    /* Stages 1-3: topology + baseline + access check */
    CpuMonitor *monitor = cpu_monitor_new(interval);
    if (!monitor) {
        g_critical("main: failed to initialize cpu_monitor");
        logger_shutdown();
        return 1;
    }

    CpuTopology_t *topo = cpu_monitor_topology(monitor);
    g_info("main: topology: %d CPUs, %d sockets, %d NUMA nodes, "
           "MSR=%s, PCM=%s",
           topo->num_cpus, topo->num_sockets, topo->num_numa_nodes,
           topo->msr_available ? "available" : "unavailable",
           topo->pcm_available ? "available" : "unavailable");

    /* Strip parsed options so GTK does not reject them. */
    int j = 1;
    for (int i = optind; i < argc; i++) argv[j++] = argv[i];
    argc = j;

    /* Suppress xdg-desktop-portal GDBus warnings when running without a
     * portal implementation (e.g. bare X11/Wayland). */
    g_setenv("GDK_DEBUG", "no-portals", TRUE);

    GtkApplication *app = gtk_application_new("org.cpu-monitor",
                                              G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), monitor);

    int status = g_application_run(G_APPLICATION(app), argc, argv);

    g_object_unref(app);
    cpu_monitor_free(monitor);
    logger_shutdown();
    return status;
}
