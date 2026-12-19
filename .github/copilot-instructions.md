# Copilot Instructions for `cpu-monitor`

## Build, test, and lint

Use the Makefile targets in repo root:

```bash
make                 # build app + PCM static library
make pcm             # build Intel PCM static library only
make test            # build and run GLib test binary
make debug           # ASan-enabled debug build
make valgrind        # run app under valgrind
make check-env       # environment and capability checks
```

Single-test workflow (GLib test path filter):

```bash
make pcm tests/test_cpu_monitor
./tests/test_cpu_monitor -p /logic/freq_mode
```

There is currently **no dedicated lint target** in this repository.

## High-level architecture

- The app is a 3-layer C architecture: `src/data` (collection from sysfs/procfs/MSR/PCM), `src/logic` (interpretation + orchestration), `src/ui` (GTK4 rendering and timer loop).
- `CpuMonitor` (`src/logic/cpu_monitor.c`) owns startup stages: topology detection (`cpu_info_detect`), socket baseline params (`msr_read_socket_params`), runtime access check (`msr_check_access` + PCM availability), then collector/snapshot setup.
- `MetricsSnapshot_t` (`include/cpu_monitor_types.h`) is the cross-layer contract. Data collection writes to it and UI reads it; always protect access with its `GMutex`.
- Runtime sampling is coordinated by `metrics_collector_sample()`:
  - per-thread load from `/proc/stat` deltas + per-thread freq from cpufreq sysfs
  - per-socket temp/power from PCM when available, otherwise fallback to `hwmon` + `intel-rapl` sysfs.
- PCM integration (`src/data/pcm_wrapper.cpp`) is delta-based: first `pcm_sample()` call only establishes a baseline and returns no metrics; subsequent calls produce watts/temp and advance baseline.

## Key codebase conventions

- **Unavailable numeric metrics use `-1.0` sentinel** (freq/temp/power/etc). UI formatters convert this to `"N/A"`; keep this behavior consistent when adding metrics.
- **Graceful degradation is intentional**: missing MSR/PCM/sysfs access should not stop the app. Keep fallback paths and non-fatal warnings intact.
- **Testability relies on path indirection**: data readers support `CPU_MONITOR_SYSFS_ROOT` so tests can mock `/sys` and `/proc` in temp dirs (`tests/test_cpu_monitor.c`).
- **Delta metrics require stateful first-sample behavior**: `/proc/stat`, RAPL energy, and PCM all need a baseline tick before valid derived values are available.
- **Logging pattern**: use GLib logging (`g_info/g_warning/g_debug/g_critical`), initialized via `logger_init("logs")`, with file rotation handled in `src/utils/logger.c`.
- **NUMA/socket mapping is discovered once at startup** and reused; avoid introducing repeated topology shell-outs during runtime ticks.
