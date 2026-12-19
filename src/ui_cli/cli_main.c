/*
 * cli_main.c — CLI pseudo-graphical interface implementation.
 * See cli_main.h for the module contract; see docs/Interface
 * Specification.txt §2-§6 for the visual/behavioral rules implemented
 * here (NUMA columns, thread-line format, colored background bar,
 * status line, hotkeys).
 */
#include "ui_cli/cli_main.h"
#include "layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <math.h>
#include <time.h>

#define ANSI_RESET      "\x1b[0m"
#define ANSI_BG_BLUE    "\x1b[44m"   /* low freq (LFM)  */
#define ANSI_BG_GREEN   "\x1b[42m"   /* nominal freq    */
#define ANSI_BG_ORANGE  "\x1b[48;5;208m" /* turbo range */
#define ANSI_HIDE_CUR   "\x1b[?25l"
#define ANSI_SHOW_CUR   "\x1b[?25h"
#define ANSI_ALT_ON     "\x1b[?1049h"
#define ANSI_ALT_OFF    "\x1b[?1049l"
#define ANSI_HOME       "\x1b[H"
#define ANSI_CLEAR      "\x1b[2J"

/* Resize the terminal window to the requested character-cell dimensions.
 *
 * We write to /dev/tty directly (bypassing stdio buffering) and send the
 * resize sequence BEFORE entering raw mode / alternate screen, since some
 * emulators ignore the escape when it arrives inside the alt buffer.
 *
 * Methods tried:
 *  1. CSI 8 ; rows ; cols t  — XTerm / Ghostty / kitty / xterm.
 *  2. xdotool (X11 only) — for VTE-based terminals that block the escape.
 *
 * On Wayland without xdotool the window size is not changed programmatically;
 * the interface adapts to whatever size the user provides. */
static void terminal_resize(int cols, int rows) {
    /* Open the controlling tty directly so the escape reaches the emulator
     * regardless of how stdio is connected. */
    int ttyfd = open("/dev/tty", O_RDWR | O_NOCTTY);
    if (ttyfd < 0) ttyfd = STDOUT_FILENO;

    /* Method 1: standard XTerm CSI 8 sequence, sent directly to the tty. */
    char seq[32];
    int seqlen = snprintf(seq, sizeof(seq), "\x1b[8;%d;%dt", rows, cols);
    (void)write(ttyfd, seq, (size_t)seqlen);
    if (ttyfd != STDOUT_FILENO)
        close(ttyfd);

    /* Method 2: xdotool (X11 / XWayland sessions). Runs async; the caller's
     * nanosleep gives it time to complete before the first render. */
    if (g_find_program_in_path("xdotool")) {
        char *cmd = g_strdup_printf(
            "xdotool getactivewindow windowsize --usehints %d %d 2>/dev/null",
            cols, rows);
        g_spawn_command_line_async(cmd, NULL);
        g_free(cmd);
    }
}

static struct termios g_orig_termios;
static int g_raw_active = 0;

static void terminal_restore(void) {
    if (g_raw_active) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
        g_raw_active = 0;
    }
    fputs(ANSI_SHOW_CUR ANSI_ALT_OFF, stdout);
    fflush(stdout);
}

static void terminal_raw_enable(const LayoutParams_t *lp) {
    tcgetattr(STDIN_FILENO, &g_orig_termios);

    /* Send resize BEFORE entering raw mode and alternate screen so the
     * emulator can honour it in canonical state. */
    terminal_resize(lp->cli_width, lp->cli_height);

    /* Poll up to 600 ms for the terminal to apply the resize (needed on
     * Wayland where the resize is asynchronous via compositor round-trip). */
    for (int attempt = 0; attempt < 12; attempt++) {
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 50000000L };
        nanosleep(&ts, NULL);
        struct winsize ws;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 &&
            (int)ws.ws_col == lp->cli_width &&
            (int)ws.ws_row == lp->cli_height)
            break;
    }

    struct termios raw = g_orig_termios;
    raw.c_lflag &= ~(ICANON | ECHO);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    g_raw_active = 1;

    fputs(ANSI_ALT_ON ANSI_HIDE_CUR, stdout);
    fflush(stdout);
}

/* Read one line of input from the terminal with local echo, temporarily
 * leaving raw mode (used by the 'i' hotkey, spec §6). */
static void read_line_cooked(const char *prompt, char *buf, size_t bufsz) {
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios); /* cooked + echo */
    fputs(ANSI_SHOW_CUR, stdout);
    printf("\n%s", prompt);
    fflush(stdout);
    if (!fgets(buf, (int)bufsz, stdin)) buf[0] = '\0';
    buf[strcspn(buf, "\n")] = '\0';

    struct termios raw = g_orig_termios;
    raw.c_lflag &= ~(ICANON | ECHO);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    fputs(ANSI_HIDE_CUR, stdout);
}

static const char *freq_mode_color(FreqMode mode) {
    switch (mode) {
        case FREQ_MODE_NOMINAL: return ANSI_BG_GREEN;
        case FREQ_MODE_TURBO:   return ANSI_BG_ORANGE;
        default:                return ANSI_BG_BLUE; /* LFM + unknown */
    }
}

/* Wraps `text` (exactly `width` visible chars) with a colored background
 * over the first `fill` characters, per spec §4.1/§4.2. */
static void append_bar_cell(GString *out, const char *text, int width, int fill,
                            const char *color) {
    if (fill > width) fill = width;
    if (fill < 0) fill = 0;
    if (fill > 0) {
        g_string_append(out, color);
        g_string_append_len(out, text, fill);
        g_string_append(out, ANSI_RESET);
    }
    if (fill < width) {
        g_string_append_len(out, text + fill, width - fill);
    }
}

static void append_plain_cell(GString *out, const char *text, int width) {
    /* Use UTF-8 character count (not byte length) so multi-byte glyphs
     * like the degree sign don't throw off column alignment. */
    glong char_len = g_utf8_strlen(text, -1);
    glong visible = (char_len > width) ? width : char_len;
    const char *end = g_utf8_offset_to_pointer(text, visible);
    g_string_append_len(out, text, end - text);
    for (glong i = visible; i < width; i++) g_string_append_c(out, ' ');
}

static int row_total_width(int num_numa_nodes, int column_width) {
    return (num_numa_nodes + 1) + num_numa_nodes * (column_width + 2);
}

static void print_border(int total_width) {
    putchar('+');
    for (int i = 0; i < total_width - 2; i++) putchar('-');
    putchar('+');
    /* Erase to end of line to avoid leftover chars from previous frames. */
    fputs("\x1b[K\n", stdout);
}

static void finalize_and_print(GString *row) {
    fputs(row->str, stdout);
    fputs("\x1b[K\n", stdout);
    g_string_free(row, TRUE);
}

/* `col_widths[n]` is the expanded column width for column n (may be
 * larger than lp->column_width when extra space is distributed). */
static void print_plain_row(CpuTopology_t *topo, const int *col_widths,
                            const char *(*cell_text)(CpuTopology_t *, int, void *), void *ctx) {
    GString *row = g_string_new("|");
    for (int n = 0; n < topo->num_numa_nodes; n++) {
        g_string_append_c(row, ' ');
        const char *text = cell_text(topo, n, ctx);
        append_plain_cell(row, text, col_widths[n]);
        g_string_append(row, " |");
    }
    finalize_and_print(row);
}

/* ---- cell text providers ---- */

static const char *cell_numa_header(CpuTopology_t *topo, int n, void *ctx) {
    (void)ctx;
    static char buf[64];
    snprintf(buf, sizeof(buf), "NUMA %d", topo->numa_nodes[n].node_id);
    return buf;
}

static const char *cell_model(CpuTopology_t *topo, int n, void *ctx) {
    (void)ctx;
    /* First socket whose representative CPU belongs to this NUMA node,
     * falling back to socket n if the topology is 1:1. */
    int socket_idx = (n < topo->num_sockets) ? n : 0;
    const char *model = topo->sockets[socket_idx].model;
    if (g_str_has_prefix(model, "Intel(R) ")) model += strlen("Intel(R) ");
    return model;
}

static const char *cell_cores(CpuTopology_t *topo, int n, void *ctx) {
    (void)ctx;
    static char buf[64];
    snprintf(buf, sizeof(buf), "%u threads", topo->numa_nodes[n].thread_count);
    return buf;
}

typedef struct { MetricsSnapshot_t *snap; CpuTopology_t *topo; } WellCtx;

static const char *cell_temp(CpuTopology_t *topo, int n, void *ctx) {
    WellCtx *w = (WellCtx *)ctx;
    int socket_idx = (n < topo->num_sockets) ? n : 0;
    static char buf[32];
    double t = w->snap->sockets[socket_idx].temp_c;
    if (t < 0.0) snprintf(buf, sizeof(buf), "Temp: N/A");
    else snprintf(buf, sizeof(buf), "Temp: %.0f\xC2\xB0" "C", t);
    return buf;
}

static const char *cell_power(CpuTopology_t *topo, int n, void *ctx) {
    WellCtx *w = (WellCtx *)ctx;
    int socket_idx = (n < topo->num_sockets) ? n : 0;
    static char buf[32];
    double p = w->snap->sockets[socket_idx].package_watts;
    if (p < 0.0) snprintf(buf, sizeof(buf), "Power: N/A");
    else snprintf(buf, sizeof(buf), "Power: %.0fW", p);
    return buf;
}

/* ---- frame rendering ---- */

static void render_frame(CpuMonitor *monitor, const LayoutParams_t *lp) {
    CpuTopology_t *topo = cpu_monitor_topology(monitor);
    MetricsSnapshot_t *snap = cpu_monitor_snapshot(monitor);

    int N = topo->num_numa_nodes;
    int natural_total = row_total_width(N, lp->column_width);
    int target_total  = (lp->cli_width > natural_total) ? lp->cli_width : natural_total;

    /* Distribute extra space evenly across columns (spec §1.4.1 and §3.4).
     * Each column gets a base extra, and the first `remainder` columns get
     * one additional character so every pixel is consumed. */
    int extra        = target_total - natural_total;   /* total extra chars */
    int base_extra   = (N > 0) ? extra / N : 0;
    int remainder    = (N > 0) ? extra % N : 0;

    int col_widths[N];
    for (int n = 0; n < N; n++)
        col_widths[n] = lp->column_width + base_extra + (n < remainder ? 1 : 0);

    /* Recompute total with distributed widths: (N+1) pipes + N*(col+2) spaces. */
    int total_width = N + 1;
    for (int n = 0; n < N; n++) total_width += col_widths[n] + 2; /* " col " */

    /* On the first frame: clear the screen fully so no residual content
     * remains after the terminal resize.  Subsequent frames use only
     * ANSI_HOME + per-line erase-to-EOL to avoid flicker. */
    static int first_frame = 1;
    if (first_frame) {
        fputs(ANSI_HOME ANSI_CLEAR, stdout);
        first_frame = 0;
    } else {
        fputs(ANSI_HOME, stdout);
    }

    print_border(total_width);
    print_plain_row(topo, col_widths, cell_numa_header, NULL);
    print_border(total_width);
    print_plain_row(topo, col_widths, cell_model, NULL);
    print_plain_row(topo, col_widths, cell_cores, NULL);
    print_border(total_width);

    g_mutex_lock(&snap->mutex);

    for (int row = 0; row < lp->rows_per_column; row++) {
        GString *line = g_string_new("|");
        for (int n = 0; n < N; n++) {
            NumaNode_t *node = &topo->numa_nodes[n];
            int cw = col_widths[n];
            g_string_append_c(line, ' ');
            if ((guint)row < node->thread_count) {
                int cpu = node->thread_ids[row];
                ThreadMetric_t *tm = &snap->threads[cpu];
                /* Format against the base (thread-line) width, then pad to
                 * the expanded column width so the bar still tracks load. */
                char text[128];
                layout_format_thread_line(text, sizeof(text), lp, tm->thread_id,
                                          tm->freq_mhz, tm->load_percent);
                /* Right-pad the text to the expanded column width. */
                int base_len = lp->column_width;
                int pad = cw - base_len;
                char padded[256];
                snprintf(padded, sizeof(padded), "%-*s", cw, text);
                (void)pad; /* used implicitly by snprintf width */
                double load = tm->load_percent < 0.0 ? 0.0 : tm->load_percent;
                int fill = (int)lround(cw * (load / 100.0));
                append_bar_cell(line, padded, cw, fill, freq_mode_color(tm->freq_mode));
            } else {
                for (int i = 0; i < cw; i++) g_string_append_c(line, ' ');
            }
            g_string_append(line, " |");
        }
        finalize_and_print(line);
    }

    print_border(total_width);

    WellCtx wctx = { .snap = snap, .topo = topo };
    print_plain_row(topo, col_widths, cell_temp, &wctx);
    print_plain_row(topo, col_widths, cell_power, &wctx);

    print_border(total_width);

    /* Status line (spec §5). */
    char status[256];
    snprintf(status, sizeof(status),
             "q - quit | i - interval | m - root restart | msr: %s | interval: %.2gs",
             snap->msr_available ? "ON" : "OFF", cpu_monitor_interval(monitor));

    GString *srow = g_string_new("|");
    g_string_append_c(srow, ' ');
    append_plain_cell(srow, status, total_width - 4);
    g_string_append(srow, " |");
    finalize_and_print(srow);

    print_border(total_width);

    g_mutex_unlock(&snap->mutex);

    fflush(stdout);
}

/* Hotkey 'm' (spec §6): relaunch this binary as root and wait for it. The
 * child inherits the terminal (needed for the sudo/pkexec password prompt),
 * so the terminal is handed back in cooked mode while it runs. */
static void request_root_restart(const LayoutParams_t *lp) {
    char buf[8];
    if (geteuid() == 0) {
        read_line_cooked("Already running as root. Press Enter to continue...", buf, sizeof(buf));
        return;
    }

    char *exe = g_file_read_link("/proc/self/exe", NULL);
    char *launcher = g_find_program_in_path("sudo");
    if (!launcher) launcher = g_find_program_in_path("pkexec");

    if (exe && launcher) {
        char *argv[] = { launcher, exe, NULL };
        gint status = 0;
        terminal_restore();
        fputs("\nRestarting as root...\n", stdout);
        fflush(stdout);
        gboolean spawned = g_spawn_sync(NULL, argv, NULL, G_SPAWN_CHILD_INHERITS_STDIN,
                                        NULL, NULL, NULL, NULL, &status, NULL);
        if (spawned && g_spawn_check_wait_status(status, NULL)) exit(0);
        terminal_raw_enable(lp);
        fputs(ANSI_HOME ANSI_CLEAR, stdout);
        g_free(exe);
        g_free(launcher);
        read_line_cooked("Privileged restart failed or was cancelled. Press Enter to continue...",
                         buf, sizeof(buf));
        return;
    }
    g_free(exe);
    g_free(launcher);
    read_line_cooked(
        "Neither sudo nor pkexec is available.\n"
        "Please restart cpu-monitor manually as root (e.g. 'sudo ./cpu-monitor-cli').\n"
        "Press Enter to continue...", buf, sizeof(buf));
}

int cli_run(CpuMonitor *monitor) {
    const LayoutParams_t *lp = cpu_monitor_layout(monitor);

    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "cpu-monitor-cli: stdin/stdout must be a terminal\n");
        return 1;
    }

    terminal_raw_enable(lp);
    atexit(terminal_restore);

    render_frame(monitor, lp);

    int running = 1;
    while (running) {
        double interval = cpu_monitor_interval(monitor);
        struct timeval tv;
        tv.tv_sec = (time_t)interval;
        tv.tv_usec = (suseconds_t)((interval - tv.tv_sec) * 1000000);

        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);
        int ret = select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv);

        if (ret > 0 && FD_ISSET(STDIN_FILENO, &fds)) {
            char c;
            if (read(STDIN_FILENO, &c, 1) == 1) {
                if (c == 'q' || c == 'Q') {
                    running = 0;
                    continue;
                } else if (c == 'i' || c == 'I') {
                    char buf[32];
                    read_line_cooked("New interval (seconds): ", buf, sizeof(buf));
                    double val = g_ascii_strtod(buf, NULL);
                    if (val > 0.0) cpu_monitor_set_interval(monitor, val);
                    render_frame(monitor, lp);
                    continue;
                } else if (c == 'm' || c == 'M') {
                    request_root_restart(lp);
                    render_frame(monitor, lp);
                    continue;
                }
            }
        }

        cpu_monitor_tick(monitor);
        render_frame(monitor, lp);
    }

    terminal_restore();
    return 0;
}
