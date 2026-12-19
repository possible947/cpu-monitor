/*
 * main_window.h — GTK4 main window (spec Section 2).
 *
 * Owns the GtkApplicationWindow, the 4-block layout (top, NUMA panel, CPU
 * params, status line), the CSS provider, the key controller (q to quit),
 * and the g_timeout callback that drives the metrics update loop.
 */
#pragma once

#include <gtk/gtk.h>
#include "logic/cpu_monitor.h"

#ifdef __cplusplus
extern "C" {
#endif

void main_window_create(GtkApplication *app, CpuMonitor *monitor);

#ifdef __cplusplus
}
#endif
