/*
 * layout.c — implementation of the shared layout computation module.
 * See include/layout.h for the contract both UIs rely on.
 */
#include "layout.h"

#include <stdio.h>
#include <string.h>
#include <math.h>

/* Header shows: CPU model line + core/thread count line (spec §2, item 1). */
#define LAYOUT_HEADER_LINES 2
/* Monitoring well shows: temperature + power (spec §2, item 3). */
#define LAYOUT_WELL_LINES 2

/* Approximate monospace cell size used only to translate the
 * character-based layout into a GTK4 pixel default window size. */
#define LAYOUT_CHAR_PX_W 9
#define LAYOUT_CHAR_PX_H 20

static int digit_width(long value) {
    int w = 1;
    if (value < 0) value = -value;
    while (value >= 10) { value /= 10; w++; }
    return w;
}

LayoutParams_t layout_compute(const CpuTopology_t *topo, int rows_per_column) {
    LayoutParams_t lp = {0};

    int num_cpus = topo ? topo->num_cpus : 0;
    int num_numa_nodes = topo ? topo->num_numa_nodes : 1;
    if (num_numa_nodes < 1) num_numa_nodes = 1;
    lp.num_numa_nodes = num_numa_nodes;

    /* §3.2: thread id width from the highest thread id (num_cpus - 1). */
    lp.thread_id_width = digit_width(num_cpus > 0 ? num_cpus - 1 : 0);
    if (lp.thread_id_width < 2) lp.thread_id_width = 2; /* min "00" per example */

    /* §3.3: freq width from the highest known socket max frequency. */
    double max_freq = 0.0;
    if (topo) {
        for (int i = 0; i < topo->num_sockets; i++) {
            if (topo->sockets[i].max_mhz > max_freq) max_freq = topo->sockets[i].max_mhz;
        }
    }
    if (max_freq <= 0.0) max_freq = 3600.0; /* sane fallback so layout is stable */
    lp.freq_width = digit_width((long)llround(max_freq));
    if (lp.freq_width < 3) lp.freq_width = 3;

    /* §3.1: "NNN| FFFF MHz | LLL%" — measure with a worst-case sample. */
    char sample[64];
    layout_format_thread_line(sample, sizeof(sample), &lp, num_cpus > 0 ? num_cpus - 1 : 0,
                              max_freq, 100.0);
    lp.thread_line_len = (int)strlen(sample);

    lp.header_lines = LAYOUT_HEADER_LINES;
    lp.well_lines = LAYOUT_WELL_LINES;

    /* §3.4: column width is driven only by the thread line length. */
    lp.column_width = lp.thread_line_len;

    /* Largest NUMA node determines the number of thread rows per column
     * unless the caller requests a fixed wrap. */
    int max_node_threads = 0;
    if (topo) {
        for (int i = 0; i < topo->num_numa_nodes; i++) {
            if ((int)topo->numa_nodes[i].thread_count > max_node_threads)
                max_node_threads = (int)topo->numa_nodes[i].thread_count;
        }
    }
    lp.rows_per_column = (rows_per_column > 0) ? rows_per_column : max_node_threads;
    if (lp.rows_per_column < 1) lp.rows_per_column = 1;

    /* §1.4.1: CLI width = columns * (column_width + separator) + border,
     * expanded to the 80-char minimum. */
    int cli_width = num_numa_nodes * (lp.column_width + 1) + 1;
    lp.cli_width = (cli_width < LAYOUT_CLI_MIN_WIDTH) ? LAYOUT_CLI_MIN_WIDTH : cli_width;

    /* CLI height: top-border + NUMA-header + border + header_lines + border +
     * thread_rows + border + well_lines + border + status + bottom-border
     * + 1 extra line so the bottom border never sits on the last terminal row
     * (prevents the cursor from scrolling the content up on some emulators). */
    lp.cli_height = 1 + 1 + lp.header_lines + 1 + lp.rows_per_column + 1 + lp.well_lines + 3 + 1;

    lp.gtk_width = lp.cli_width * LAYOUT_CHAR_PX_W;
    lp.gtk_height = lp.cli_height * LAYOUT_CHAR_PX_H;

    return lp;
}

char *layout_format_thread_line(char *buf, size_t bufsz, const LayoutParams_t *layout,
                                int thread_id, double freq_mhz, double load_percent) {
    if (!buf || bufsz == 0) return buf;

    char freq_field[32];
    if (freq_mhz < 0.0) {
        snprintf(freq_field, sizeof(freq_field), "%*s", layout->freq_width, "N/A");
    } else {
        snprintf(freq_field, sizeof(freq_field), "%*ld", layout->freq_width, lround(freq_mhz));
    }

    /* Fixed 4-char width (covers "100%") so the line length never varies
     * with the current load value (spec §3.1/§3.4). */
    char load_field[16];
    if (load_percent < 0.0) {
        snprintf(load_field, sizeof(load_field), "%-4s", "N/A");
    } else {
        snprintf(load_field, sizeof(load_field), "%3.0f%%", load_percent);
    }

    snprintf(buf, bufsz, "%0*d| %s MHz | %s",
             layout->thread_id_width, thread_id, freq_field, load_field);
    return buf;
}
