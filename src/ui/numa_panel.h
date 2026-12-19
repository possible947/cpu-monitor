/*
 * numa_panel.h — UI main block mirroring the CLI frame: NUMA columns with
 * header, thread lines, temp/power and the status row (spec 2.2, 5).
 */
#pragma once
#include <gtk/gtk.h>
#include "logic/cpu_monitor.h"
#include "layout.h"
#ifdef __cplusplus
extern "C" {
#endif
GtkWidget *numa_panel_new(CpuTopology_t *topo, const LayoutParams_t *layout);
void numa_panel_set_status(GtkWidget *widget, const char *text);
void numa_panel_refresh(GtkWidget *widget, CpuTopology_t *topo, MetricsSnapshot_t *snap);
#ifdef __cplusplus
}
#endif
