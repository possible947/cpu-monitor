/*
 * layout.h — shared layout computation module (Interface Specification
 * §1.4, §3, §7). Computes, once at startup, the sizing/formatting
 * parameters that both the CLI and GTK4 interfaces must agree on:
 * thread line format widths, column width, header/well heights and
 * overall window dimensions (respecting the 80-char CLI minimum).
 *
 * Kept dependency-free (GLib basic types only) so it can be linked into
 * either UI binary without pulling in GTK.
 */
#pragma once

#include "cpu_monitor_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LAYOUT_CLI_MIN_WIDTH 80

/* Global interface parameters, computed once at startup (spec §7.2) and
 * shared by both interfaces (spec §7.3). */
typedef struct {
    int thread_id_width;   /* digits needed for max thread id, e.g. 2 or 3 */
    int freq_width;        /* digits needed for max frequency (MHz), space-padded */
    int thread_line_len;   /* length in chars of "NNN| FFFF MHz | LL%" */

    int header_lines;      /* number of header lines per NUMA column */
    int well_lines;        /* number of monitoring-well lines per NUMA column */

    int column_width;      /* == thread_line_len, spec §3.4 */
    int rows_per_column;    /* max thread rows in a single NUMA column */

    int num_numa_nodes;

    /* CLI terminal window size (characters), spec §1.4/§1.4.1 */
    int cli_width;
    int cli_height;

    /* GTK4 window size (pixels), spec §1.4 — derived from the same
     * inputs via a simple char-cell-to-pixel heuristic. */
    int gtk_width;
    int gtk_height;
} LayoutParams_t;

/* Compute layout parameters from topology. `rows_per_column` limits how
 * many thread lines are stacked before wrapping to additional rows within
 * a NUMA column (both UIs must use the same value so column heights
 * match); pass 0 to fit all threads of the largest NUMA node in one
 * column. */
LayoutParams_t layout_compute(const CpuTopology_t *topo, int rows_per_column);

/* Format one thread line per spec §3.1-§3.3:
 *   "NNN| FFFF MHz | LL%"
 * `freq_mhz` < 0 renders as "N/A" right-padded to freq_width; `load_percent`
 * < 0 renders as "N/A" in the load field. Writes into `buf` (size `bufsz`,
 * must be >= layout->thread_line_len + 1) and returns buf. */
char *layout_format_thread_line(char *buf, size_t bufsz, const LayoutParams_t *layout,
                                int thread_id, double freq_mhz, double load_percent);

#ifdef __cplusplus
}
#endif
