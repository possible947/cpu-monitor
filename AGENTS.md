# AGENTS.md

C11 Linux CPU monitor with two interchangeable UIs — GTK4 (`cpu-monitor`) and ANSI CLI (`cpu-monitor-cli`) — sharing one GTK-free core. Normative UI rules live in `docs/Interface Specification.txt` (space in the filename — quote it); architecture, tab rules, and add-a-metric checklist live in `DEVELOPER_README.md`.

## Build & verify

```bash
make          # both binaries; all targets first build vendored Intel PCM via CMake
make cli      # CLI only — works without GTK4 installed
make test     # builds and runs the GLib test binary
make debug    # ASan build; runs clean first, deleting the PCM build (full rebuild)
make check-env
```

- Single test: `make pcm tests/test_cpu_monitor && ./tests/test_cpu_monitor -p /logic/freq_mode` (the test binary target does not depend on the PCM lib, so build `pcm` first).
- No lint target; `-Wall -Wextra` warnings are the only lint.
- `third_party/pcm` is vendored source, not a git submodule (README's submodule claim is stale). Never clone/update it separately — `make pcm` is the only setup step.
- CLI must never link GTK: `ldd cpu-monitor-cli | grep gtk` must print nothing.
- Accurate temp/power needs MSR access (`sudo setcap cap_sys_rawio=ep ./cpu-monitor` or root); without it the app degrades to sysfs fallbacks — this is intentional, keep it non-fatal.

## Hard rules

- Core (`src/data/`, `src/logic/`, `src/utils/`) compiles against GLib only, never GTK. New sources go into `GUI_C_SRCS` or `CLI_C_SRCS` in the Makefile; only add to `CORE_C_SRCS` if the file has zero UI dependencies.
- `src/logic/layout.c` is the single source of truth for sizing/formatting. Both UIs call `layout_format_thread_line()` — never format a thread line or hardcode a width in UI code.
- Any feature (tab, metric, panel) must land in **both** UIs (spec §8.2). Step-by-step tab rules in `DEVELOPER_README.md`.
- `MetricsSnapshot_t` (`include/cpu_monitor_types.h`) is the cross-layer contract, mutex-protected. UI panels read only the snapshot/topology — never read sysfs/procfs from UI code.
- Unavailable numeric metrics use the `-1.0` sentinel; UI renders it as `"N/A"`. Keep this convention for new metrics.
- Delta metrics (`/proc/stat`, PCM, RAPL) need a first baseline tick: `pcm_sample()` intentionally returns no data on the first call. Power values exploding = baseline not advancing per tick.
- Tests mock sysfs via the `CPU_MONITOR_SYSFS_ROOT` env var (see `tests/test_cpu_monitor.c`).
- Logging is GLib-only (`g_info`/`g_warning`/`g_debug`), file output to `logs/`; debug with `G_MESSAGES_DEBUG=all ./cpu-monitor`.
