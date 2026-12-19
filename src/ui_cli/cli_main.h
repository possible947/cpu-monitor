/*
 * cli_main.h — CLI pseudo-graphical interface (Interface Specification
 * §1.1, §2, §3, §4.2, §5, §6). Renders the same NUMA-column / thread-line
 * / monitoring-well structure as the GTK4 interface, using ANSI escape
 * codes for the colored progress-bar background.
 *
 * Dependency-free with respect to GTK — only glib basic types plus the
 * logic layer, so `make cli` never needs to link against GTK4.
 */
#pragma once

#include "logic/cpu_monitor.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Runs the CLI event loop (render + tick + hotkeys) until 'q' is pressed
 * or the terminal is closed. Returns a process exit status. */
int cli_run(CpuMonitor *monitor);

#ifdef __cplusplus
}
#endif
