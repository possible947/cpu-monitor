# Developer Documentation

## Architecture Overview

CPU Monitor follows a layered architecture with a shared GTK-free core and two interchangeable UI front ends (spec: `docs/Interface Specification.txt`, §8):

```
┌───────────────────────────┐   ┌───────────────────────────┐
│   CLI UI Layer            │   │   GTK4 UI Layer           │
│   (src/ui_cli/)           │   │   (src/ui/)               │
│   - ANSI rendering        │   │   - GtkOverlay thread rows│
│   - raw-terminal input    │   │   - GtkStack tab system   │
│   - make cli              │   │   - make gui              │
└─────────────┬─────────────┘   └─────────────┬─────────────┘
              │                                │
              │   both read the same           │
              │   LayoutParams_t + snapshot    │
              ▼                                ▼
┌─────────────────────────────────────────────────────────┐
│                 Logic Layer (src/logic/)                 │
│  - cpu_monitor.c: startup sequence, tick, accessors      │
│  - layout.c: ONE shared layout/format computation used   │
│    by both UIs (thread-line text, column/window sizing)  │
│  - Threshold calculations (load, temp, freq modes)       │
└────────────────────┬────────────────────────────────────┘
                     │
                     │ Updates MetricsSnapshot
                     │
┌────────────────────▼────────────────────────────────────┐
│                 Data Layer (src/data/)                   │
│  - Hardware abstraction (sysfs, procfs, MSR)             │
│  - Intel PCM wrapper for RAPL power metrics              │
│  - CPU topology detection (NUMA, sockets, cores)         │
│  - Capability checking (CAP_SYS_RAWIO)                   │
└─────────────────────────────────────────────────────────┘
```

`src/data/`, `src/logic/`, and `src/utils/` contain **no GTK dependency** — `make cli` links only against GLib, never GTK4 (verify with `ldd cpu-monitor-cli | grep gtk`, which should print nothing).

### Key Components

**MetricsSnapshot** (`include/cpu_monitor_types.h`)
- Central data structure holding all CPU metrics
- Updated by data layer, read by UI layer
- Protected by mutex for thread safety

**CpuMonitor** (`src/logic/cpu_monitor.c`)
- Main orchestrator managing the update cycle
- Owns the `MetricsSnapshot`, the `CpuTopology_t`, and the shared `LayoutParams_t`
- `cpu_monitor_layout()` exposes the layout parameters to either UI
- `cpu_monitor_set_interval()` is the single entry point both UIs call from their `i` hotkey handler

**Data Collectors** (`src/data/`)
- `cpu_info.c`: CPU topology detection via sysfs/procfs
- `sysfs_reader.c`: Generic sysfs reading with testability support
- `msr_params.c`: MSR-based parameter reading (TjMax, power limits)
- `pcm_wrapper.cpp`: C++ wrapper around Intel PCM library
- `metrics_collector.c`: Periodic metric collection

## UI Architecture (CLI + GTK4)

Both interfaces implement the *same* unified interface template (spec §8.2): identical thread-line format, column width, column/window structure, and progress-bar behavior. They achieve this by sharing every sizing/formatting decision through the logic layer instead of each computing their own — this is the central design rule for this codebase's UI code.

### The layout module (`include/layout.h`, `src/logic/layout.c`)

`layout_compute(topo, rows_per_column)` is called once, in `cpu_monitor_new()`, right after topology + MSR baseline detection completes. It derives `LayoutParams_t`, containing:

- `thread_id_width`, `freq_width` — digit widths derived from the highest thread id and highest per-socket max frequency (spec §3.2/§3.3).
- `thread_line_len` / `column_width` — the fixed length of one thread line; **column width is driven only by this value** (spec §3.4), never by header or well content.
- `header_lines`, `well_lines`, `rows_per_column` — vertical sizing shared by both UIs.
- `cli_width` / `cli_height` — CLI terminal size in characters, with the 80-character minimum enforced (spec §1.4.1).
- `gtk_width` / `gtk_height` — GTK4 default window size in pixels, derived from the same character-based layout via a fixed cell-size heuristic (see `LAYOUT_CHAR_PX_W/H` in `layout.c`).

`layout_format_thread_line()` is the second half of the contract: given a `LayoutParams_t`, a thread id, a frequency, and a load percentage, it produces the exact string `"NNN| FFFF MHz | LL%"` (zero-padded id, space-padded frequency, fixed-width load field, `"N/A"` for negative/unavailable values). **Both `src/ui/numa_panel.c` and `src/ui_cli/cli_main.c` call this same function** — never format a thread line by hand in UI code; any format change belongs in `layout.c` alone.

Access the shared layout from a `CpuMonitor *` via `cpu_monitor_layout()`; never recompute it in UI code.

### GTK4 interface (`src/ui/`)

- `main_window.c` — top-level window, CSS, key controller (`q`/`i`/`m`), timer loop, tab container setup.
- `tabs.c` / `tabs.h` — tab management module, see below.
- `numa_panel.c` — one `GtkDrawingArea` that renders the same boxed frame as the CLI: per NUMA column a header, model + thread count, thread lines, and Temp/Power, plus the status row. Each thread line is `layout_format_thread_line()`'s output over a full-column-width bar colored `blue/green/orange` by frequency mode and filled by load% (spec §4.3).

### CLI interface (`src/ui_cli/`, entry point `src/main_cli.c`)

`cli_main.c` implements the same three-section NUMA column (header / thread list / monitoring well) using plain ANSI escape sequences — no ncurses or other TUI library dependency:

- Raw terminal mode (`termios`, `ICANON`/`ECHO` disabled) plus the alternate screen buffer (`\x1b[?1049h`) for a full-screen app that restores the shell cleanly on exit (`atexit(terminal_restore)`).
- **Anti-flicker rendering:** frames are drawn with `\x1b[H` (cursor home) followed by `\x1b[K` (erase to end of line) appended to every row — no full-screen `\x1b[2J` clear per frame. A single full clear is issued on the very first frame to flush pre-launch terminal content.
- The colored progress-bar background (spec §4.2) is implemented by wrapping the **first N characters** of the fixed-width thread-line text in an ANSI background color escape code (`\x1b[44m` blue / `\x1b[42m` green / `\x1b[48;5;208m` orange), where N is `column_width * load% / 100`, then resetting (`\x1b[0m`) before the remaining characters — i.e. the background is drawn *behind* the same text used by GTK4, not as a separate widget.
- **Column width expansion:** when the terminal is wider than the minimum natural layout width (number of NUMA nodes × column_width + borders), the extra space is distributed evenly across all NUMA columns. Each column gets `extra / N` additional characters; the first `extra % N` columns get one more. Both `append_plain_cell()` and `append_bar_cell()` receive the per-column expanded width so the progress bar tracks load correctly in the wider columns. This means `col_widths[]` (a VLA computed per frame) drives rendering instead of `lp->column_width` directly.
- **Terminal window resize at startup** (`terminal_resize()`): the function sends `CSI 8 ; rows ; cols t` (XTerm window-resize sequence) *directly to `/dev/tty`* (not via stdio) and, if `xdotool` is installed, also invokes it for VTE-based terminals that block the escape. Resize is sent **before** `tcsetattr` (before raw mode is enabled) so the emulator receives it in canonical tty state. After sending, the code polls `TIOCGWINSZ` for up to 600 ms (12 × 50 ms) to wait for the compositor's async SIGWINCH round-trip. On Wayland+GNOME the compositor rejects client-side resize requests regardless; the program starts silently without blocking. See the "Terminal resize on Wayland" note below.
- `select()` on stdin with a timeout equal to the current interval drives the loop: no input within the timeout → tick + re-render; input available → the character is dispatched to the `q`/`i`/`m` handler.
- `i` and `m` need real (cooked, echoing) keyboard input, so `read_line_cooked()` temporarily restores the original `termios` settings, prints a prompt, reads a line with `fgets()`, then re-enables raw mode.
- Column/row widths always come from `cpu_monitor_layout()`; `cli_main.c` never hardcodes a width.

#### Terminal resize on Wayland

On Wayland the compositor owns window sizes. Neither the XTerm `CSI 8 t` escape nor `xdotool` can resize a window that the compositor has already placed. Specifically:

- **Ghostty 1.3+** (GTK4, native Wayland): the escape reaches the terminal emulator but GNOME Shell rejects the compositor-side resize for already-visible windows.
- **GNOME Terminal / Tilix** (VTE): the `CSI 8 t` escape is blocked by VTE's `AllowWindowOps` guard (off by default); `xdotool` works in X11/XWayland sessions but not for native Wayland windows.
- **xterm / kitty**: `CSI 8 t` works as expected; resize is applied before the first frame.

Practical implication: on Wayland the user needs to **manually resize the terminal window** to fit the content after launch. The interface fills the available space at any size, so this is a minor cosmetic inconvenience, not a functional limitation.

### Tab management module (`src/ui/tabs.c`, `src/ui/tabs.h`)

A thin wrapper around `GtkStack` + `GtkStackSwitcher`:

```c
TabbedView_t tabs = tabs_new();               /* creates switcher + stack, tabs.root is what you add to the window */
GtkWidget *cpu_tab = gtk_box_new(...);        /* build your tab's content */
tabs_register(&tabs, "cpu", "CPU", cpu_tab);  /* name (unique key), title (switcher label), content widget */
gtk_window_set_child(GTK_WINDOW(window), tabs.root);
```

Only the CPU tab exists today (`main_window.c`), but the module already supports registering additional tabs (spec §1.2, §9).

#### Rules for adding a new tab (e.g. Memory, IO, GPU)

1. **One panel module per tab**, following the existing `numa_panel.c` pattern: `<name>_new(...)` builds and returns a `GtkWidget *`, `<name>_refresh(widget, ...)` updates it from the current snapshot. Do not put a new tab's rendering logic inside `main_window.c`.
2. **Add topology/metric fields to the data layer first** (`cpu_monitor_types.h` + a new collector in `src/data/`) — the tab's panel should only ever read from `CpuTopology_t` / `MetricsSnapshot_t` (or a new analogous struct), never poke sysfs/procfs directly.
3. **Extend `LayoutParams_t` if the new tab needs its own sizing rules** (e.g. a different column width), rather than hardcoding pixel/character sizes in the panel — keep the "layout module is the single source of truth" rule intact.
4. **Register the tab in `main_window_create()`** with `tabs_register(&tabs, "<key>", "<Title>", panel_widget)`. The key must be unique and stable (used internally by `GtkStack`); the title is what the user sees in the switcher.
5. **Mirror the tab in the CLI interface.** The CLI has no tab widget yet since only CPU exists; when a second tab is added, extend `cli_main.c` to accept a tab selector (e.g. a hotkey or a `--tab` flag) and add a `render_<tab>_frame()` function following the `render_frame()` pattern — reuse `layout_format_thread_line()` / `LayoutParams_t` fields for any per-thread-style content so CLI and GTK4 keep matching (spec §8.2). **Never let a new tab exist in only one interface.**
6. **Add a unit test** for any new pure interpretation function (thresholds, categories) in `tests/test_cpu_monitor.c`, following the existing `test_load_category` / `test_freq_mode` pattern — panels themselves are not unit-tested, only the logic they display.

## Adding a New Metric

To add a new CPU metric (e.g., cache hit rate):

### 1. Define Data Structure
Add to `MetricsSnapshot` in `include/cpu_monitor_types.h`:
```c
typedef struct {
    // ... existing fields ...
    double cache_hit_rate;  // New metric
} MetricsSnapshot;
```

### 2. Implement Data Collection
Create or extend a collector in `src/data/`:
```c
// src/data/cache_collector.c
double collect_cache_hit_rate(void) {
    // Read from sysfs or MSR
    return value;
}
```

### 3. Update Metrics Collector
Modify `src/data/metrics_collector.c` to call your collector:
```c
void metrics_collector_update(MetricsSnapshot *snapshot) {
    // ... existing collection ...
    snapshot->cache_hit_rate = collect_cache_hit_rate();
}
```

### 4. Add Interpretation Logic (Optional)
If the metric needs interpretation, add to `src/logic/cpu_monitor.c`:
```c
CacheStatus interpret_cache_hit_rate(double rate) {
    if (rate > 0.9) return CACHE_STATUS_EXCELLENT;
    if (rate > 0.7) return CACHE_STATUS_GOOD;
    return CACHE_STATUS_POOR;
}
```

### 5. Display in UI
Add the metric to **both** UIs, reusing shared formatting where possible:
```c
// src/ui/cache_widget.c (GTK4)
void cache_widget_update(GtkWidget *widget, double rate) {
    gtk_label_set_text(GTK_LABEL(widget), format_rate(rate));
}
```
```c
// src/ui_cli/cli_main.c (CLI) — add a cell_* provider function and
// call it from print_plain_row(), following cell_temp()/cell_power().
```

## Testing

### Running Tests
```bash
make test
```

Tests use GLib's testing framework and are located in `tests/`.

### Test Structure
- Unit tests for pure functions (threshold calculations, data interpretation, layout formatting)
- Integration tests with mocked sysfs data
- Tests use `CPU_MONITOR_SYSFS_ROOT` environment variable to redirect sysfs reads

### Adding Tests
Create test file in `tests/`:
```c
// tests/test_cache.c
#include <glib.h>
#include "logic/cpu_monitor.h"

static void test_cache_interpretation(void) {
    g_assert_cmpint(interpret_cache_hit_rate(0.95), ==, CACHE_STATUS_EXCELLENT);
    g_assert_cmpint(interpret_cache_hit_rate(0.75), ==, CACHE_STATUS_GOOD);
    g_assert_cmpint(interpret_cache_hit_rate(0.50), ==, CACHE_STATUS_POOR);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/cache/interpretation", test_cache_interpretation);
    return g_test_run();
}
```

Update `Makefile` to include the test:
```makefile
TEST_SRCS += tests/test_cache.c
```

## Build System

The project uses a Makefile-based build system with the following targets:

- `make` or `make all`: Build both the GTK4 (`cpu-monitor`) and CLI (`cpu-monitor-cli`) binaries
- `make gui`: Build only the GTK4 interface (`cpu-monitor`)
- `make cli`: Build only the CLI interface (`cpu-monitor-cli`); does **not** require GTK4 headers or libraries
- `make test`: Run unit tests
- `make debug`: Build with debug symbols and ASan
- `make valgrind`: Run the GTK4 binary under Valgrind for memory checking
- `make clean`: Remove build artifacts
- `make pcm`: Build Intel PCM library only

### Source layout for the build
- `CORE_C_SRCS` / `CORE_CPP_SRCS` (Makefile): `src/data/`, `src/logic/`, `src/utils/` — compiled once, shared by `cpu-monitor`, `cpu-monitor-cli`, and the test binary. Compiled only against GLib cflags (`GLIB_CFLAGS`), never GTK.
- `GUI_C_SRCS`: `src/main.c` + `src/ui/*.c` — compiled with `CFLAGS_GUI` (GLib + GTK4 cflags) and linked with `LDLIBS_GUI` (adds `-lgtk-4` etc.).
- `CLI_C_SRCS`: `src/main_cli.c` + `src/ui_cli/cli_main.c` — compiled and linked with plain `CFLAGS`/`LDLIBS` (GLib only).

When adding a new UI source file, add it to `GUI_C_SRCS` or `CLI_C_SRCS` as appropriate — never to `CORE_C_SRCS` unless it has zero UI-toolkit dependencies.

### Compiler Flags
- C code: `-std=c11 -Wall -Wextra -O2`
- C++ code: `-std=c++17 -Wall -Wextra -O2`
- Debug builds: `-g -fsanitize=address`

## Intel PCM Integration

The project includes Intel PCM as a git submodule in `third_party/pcm/`.

### Building PCM
```bash
make pcm
```

This builds `libpcm.a` with `PCM_BUILD_EXECUTABLES=OFF` to avoid building unnecessary tools.

### Using PCM Wrapper
The C++ wrapper (`src/data/pcm_wrapper.cpp`) exposes a C API:
```c
bool pcm_available(void);
int  pcm_socket_count(void);
bool pcm_sample(void);
double pcm_socket_package_watts(int socket);
double pcm_socket_dram_watts(int socket);
double pcm_socket_temperature_c(int socket);
```

Call `pcm_sample()` once per update tick. On the first call it establishes a baseline and returns `FALSE` (no metrics yet); on subsequent calls it computes the delta against the previous baseline, caches watts/temperature, and advances the baseline.

### Updating PCM
```bash
cd third_party/pcm
git pull
cd ../..
make clean
make pcm
```

## Code Style

- C code follows C11 standard
- C++ code follows C++17 standard
- Use `g_*` GLib functions for memory management and string operations
- Error handling: return -1.0 for invalid numeric values, NULL for pointers
- Logging: use `g_info()`, `g_warning()`, `g_debug()` with context
- Comments: document public APIs, explain non-obvious logic

## Debugging

### Enable Debug Logging
```bash
G_MESSAGES_DEBUG=all ./cpu-monitor
```

### Memory Debugging
```bash
make debug
./cpu-monitor  # Runs with AddressSanitizer
```

### Valgrind
```bash
make valgrind
```

### GDB
```bash
make debug
gdb ./cpu-monitor
```

## Troubleshooting

### MSR Access Denied
```
msr_params: MSR access unavailable (CAP_SYS_RAWIO=unset, /dev/cpu/0/msr=unreadable)
```
Solution: `sudo setcap cap_sys_rawio=ep ./cpu-monitor`

### No Temperature Data
Check if `coretemp` module is loaded:
```bash
lsmod | grep coretemp
```

### No Temperature Data with MSR Access
If PCM shows temperature as N/A even with root/CAP_SYS_RAWIO, check that TjMax is read from MSR 0x1A2 (bits 16–23). Older code paths that read bits 24–30 will fail.

### Power Values Look Astronomically High
This indicates the PCM delta is being computed against a stale or cumulative baseline. Ensure `pcm_sample()` is called exactly once per tick and that the wrapper advances the baseline after each sample.

### Window Jumps or Is Cropped by the Compositor
- Do not set `gtk_window_set_resizable(FALSE)` on windows with dynamic content
- Set a default size with `gtk_window_set_default_size()`
- Apply margins to the child content box, not the `GtkWindow` itself
- Use `gtk_label_set_ellipsize()` on labels whose text length changes

### CLI window does not resize on startup (Wayland)
The `CSI 8 ; rows ; cols t` escape is silently rejected by GNOME Shell on Wayland for already-displayed windows. This is a compositor-level restriction, not a terminal emulator bug:
- Verify the emulator is not xterm or kitty (those do support it)
- If `xdotool` is installed and the session is X11/XWayland, install it; resize will work automatically
- Otherwise, manually drag the terminal window to fit the content — the interface adapts to any size
- The computed required size is exposed by `cpu_monitor_layout()->cli_width` × `cli_height`; on a 2-socket 64-thread system this is **80×45**

### PCM Initialization Failed
Verify MSR module is loaded:
```bash
lsmod | grep msr
sudo modprobe msr
```

## Performance Considerations

- Default update interval: 1 second
- MSR reads are cached per socket (one representative CPU per socket)
- sysfs reads use cached file descriptors where possible
- PCM sampling is done once per update cycle via `pcm_sample()`; the first sample establishes a baseline and produces metrics only on the second tick
- UI updates are batched to minimize redraws
- Window margins are applied to the content box rather than the window to avoid compositor repositioning
- Top-block model labels use ellipsize to prevent horizontal layout shifts on label updates

## Contributing

1. Fork the repository
2. Create a feature branch
3. Make your changes
4. Add tests for new functionality
5. Ensure `make test` passes
6. Submit a pull request

## License

See LICENSE file for details.
