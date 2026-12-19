# Changelog

All notable changes to this project will be documented in this file.

## [Unreleased]

### Added
- **CLI window resize on startup:** `cpu-monitor-cli` now sends `CSI 8 ; rows ; cols t` (XTerm window-resize escape) to the controlling tty *before* entering raw/alternate-screen mode, giving the emulator the best chance to apply the resize before the first frame is drawn. On Wayland sessions where the compositor ignores the request, the program starts normally — the user can resize the window manually to fit the content.
- If `xdotool` is installed (X11/XWayland sessions), it is also invoked as a secondary resize method, covering VTE-based terminals (GNOME Terminal, Tilix, xfce4-terminal) that block the XTerm escape by default.

### Changed
- **CLI column width expansion:** columns now fill the full terminal width evenly instead of leaving unused space on the right. Extra characters beyond the natural layout width are distributed equally across all NUMA columns.
- **CLI height formula** (`src/logic/layout.c`): `cli_height` increased by one line so the bottom border never sits on the last terminal row (prevents auto-scroll on some emulators). Correct computed height for a 2-NUMA 32-thread-per-node system is now **80×45**.
- **CLI flicker elimination:** full-screen `\e[2J` clear removed from the per-frame render path. Each frame now uses `\e[H` (cursor home) + `\e[K` (erase to end of line) per row, eliminating the visible flicker during updates. A single full clear is still issued on the very first frame to flush any pre-launch terminal content.

### Fixed
- **CLI trailing-pipe misalignment:** the `total_width` formula in `render_frame` was off by N columns (one per NUMA node), causing the right-side `|` border to appear one character short in data rows. Fixed by computing `total_width = (N+1) + Σ(col_widths[n] + 2)` directly.

- CPU topology detection via sysfs (`physical_package_id`, `node*/cpulist`)
- CPUID leaf 0x16 parsing for base/max frequency
- MSR-based baseline parameter reading (P1/P2 power limits, TjMax, TURBO_RATIO_LIMIT)
- Intel PCM integration for per-socket package/DRAM power and temperature metrics
- sysfs fallback chain: coretemp hwmon temperature, powercap RAPL energy counters
- `/proc/stat` delta-based per-thread load calculation
- NUMA-aware UI layout with per-thread frequency-mode colored progress bars
- CPU load categories: Idle (0-25%), Moderate (26-60%), High (61-85%), Critical (86-100%)
- Frequency modes: lfm (<50%), nominal (50-95%), turbo (>95%)
- Temperature status: Normal/Warning/Hot/Critical thresholds
- RAPL energy counter wrap-around handling in power calculations
- CAP_SYS_RAWIO capability self-check with informative UI warning banner
- Configurable update interval via `--interval N` CLI flag
- Structured logging to `logs/cpu-monitor.log` with 5MB rotation (3 backups)
- GTK4 CSS-based color theming for progress bars and status indicators
- Unit tests using GLib's g_test framework with mockable sysfs root
- Environment scripts: `check_env.sh`, `setup_msr_access.sh`, `run_from_file_manager.sh`
- Optional libadwaita support (disabled by default when not installed)
- **Interface Specification implementation (see `docs/Interface Specification.txt`):**
  - Shared layout computation module (`include/layout.h`, `src/logic/layout.c`) that computes, once at startup from `CpuTopology_t`, every sizing/formatting parameter used by *both* interfaces: thread-id width, frequency width, fixed thread-line length, column width, header/well line counts, and CLI/GTK4 window dimensions (enforcing the 80-character CLI minimum). Exposed via `cpu_monitor_layout()`.
  - Shared strict thread-line formatter `layout_format_thread_line()` producing the exact `"NNN| FFFF MHz | LL%"` format (zero-padded thread id, space-padded frequency, fixed-width load), used identically by the CLI and GTK4 renderers so their output never diverges.
  - New CLI pseudo-graphical interface (`src/ui_cli/cli_main.c`, `src/main_cli.c`, built via `make cli` as `cpu-monitor-cli`): NUMA columns with header/thread-list/monitoring-well sections, ANSI colored-background progress bars (blue = low frequency, green = nominal, orange = turbo) drawn behind the thread-line text, full status line, raw-terminal input handling, and `q`/`i`/`m` hotkeys. Builds with no GTK4 dependency (verified via `ldd`).
  - Tab management module (`src/ui/tabs.c`, `src/ui/tabs.h`): a thin `GtkStack`/`GtkStackSwitcher` wrapper exposing `tabs_new()` / `tabs_register()`. Only the CPU tab is populated today; the architecture is ready for future Memory/IO/GPU tabs.
  - `make cli` and `make gui` Makefile targets, splitting sources into a shared GTK-free core (`data/`, `logic/`, `utils/`), GTK4-only UI sources, and CLI-only UI sources. `make` / `make all` builds both binaries.
  - Hotkeys `i` (change update interval at runtime) and `m` (request restart with root privileges via `pkexec`, or inform the user a manual restart is required) in both interfaces, per spec §6.
  - Full status line matching spec §5 exactly: `"q - quit | i - interval | m - root restart | msr: ON/OFF | interval: Ns"`, shown in both CLI and GTK4.
  - `cpu_monitor_set_interval()` accessor on `CpuMonitor` so both UIs share one interval-mutation entry point for the `i` hotkey.

### Changed
- Moved `pcm-202604/` to `third_party/pcm/` as a vendored dependency
- Built `libpcm.a` with `PCM_BUILD_EXECUTABLES=OFF` to avoid unpopulated submodule issues
- PCM sampling API simplified to a single `pcm_sample()` call per tick
- Top-block model labels now ellipsize to avoid horizontal layout shifts
- Dark theme fallback CSS refined for stable window rendering
- **Interface Specification implementation:**
  - GTK4 thread rows (`src/ui/numa_panel.c`) reworked from a standalone `GtkProgressBar` (with its own inline percentage text) to a `GtkOverlay`: a colored background box sized by load%, with the shared formatted thread-line text rendered on top — matching spec §4.3 exactly and eliminating the previous formatting drift between the load bar and thread-line text.
  - Frequency-mode colors in the GTK4 CSS are now blue/green/orange (low/nominal/turbo) instead of the previous green/amber/red load-based palette, aligning with spec §4.1.
  - GTK4 window default size is now computed from the shared layout module instead of being hardcoded (`1400x900`).
  - GTK4 main content is now hosted inside a tab container (CPU tab) instead of being appended directly to the window.

### Fixed
- Corrected TjMax extraction from MSR 0x1A2: now reads bits 16–23 (IA32_TEMPERATURE_TARGET)
- Fixed PCM power readings under root: metrics are now computed as per-interval deltas instead of cumulative energy since startup
- Fixed window jittering/cropping: window is now resizable with a default size and margins applied to the content box
- Fixed GTK label text memory leaks in `top_block.c` and `numa_panel.c`
- Fixed CLI status/monitoring-well row misalignment caused by counting UTF-8 multi-byte glyphs (e.g. the `°` sign) as multiple bytes when padding cell text; padding now uses `g_utf8_strlen()` for character-accurate alignment.

### Notes
- libadwaita support: auto-detected via `pkg-config --exists libadwaita-1`
- PCM shim (`pcm_wrapper.cpp`) is the only C++ translation unit; all other code is C11
- See `DEVELOPER_README.md` for the new UI architecture and the rules for adding future tabs.
