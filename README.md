# CPU Monitor

A real-time CPU monitoring tool for Linux systems with two interchangeable interfaces: a **CLI pseudo-graphical interface** and a **GTK4 graphical interface**. Both follow the same layout rules and thread-line format — see `docs/Interface Specification.txt`.

## Features

- Real-time monitoring of CPU frequency, temperature, and power consumption
- Support for multi-socket systems with NUMA topology
- Per-core frequency and load visualization, one column per NUMA node
- CLI and GTK4 interfaces share identical thread-line formatting and sizing rules
- Intel PCM integration for accurate RAPL power measurements
- Graceful degradation when MSR access is unavailable
- Configurable update interval (also changeable at runtime with the `i` hotkey)
- Low resource overhead

## Requirements

### System Requirements
- Linux kernel with `msr` module support
- GTK4 development libraries (only required for `make gui`)
- Intel PCM (included as submodule)
- libcap for capability checking

### Dependencies
```bash
# Fedora/RHEL
sudo dnf install gtk4-devel glib2-devel libcap-devel

# Ubuntu/Debian
sudo apt install libgtk-4-dev libglib2.0-dev libcap-dev
```

## Building

```bash
# Clone with submodules
git clone --recursive <repository-url>
cd cpu-monitor

# Build both interfaces (cpu-monitor + cpu-monitor-cli)
make

# Build only the GTK4 interface
make gui

# Build only the CLI interface (no GTK4 required)
make cli

# Run tests
make test

# Install (optional)
sudo make install
```

## Usage

```bash
# GTK4 interface, default 1-second interval
./cpu-monitor

# CLI pseudo-graphical interface
./cpu-monitor-cli

# Custom update interval (e.g., 2 seconds)
./cpu-monitor --interval 2
./cpu-monitor-cli --interval 2

# Run from file manager
./scripts/run_from_file_manager.sh
```

> **CLI window size:** on startup `cpu-monitor-cli` automatically attempts to resize the terminal window to the exact dimensions required for the interface layout. This works natively in **xterm** and **kitty**. On **Wayland sessions** (GNOME, KDE) the compositor typically does not allow running applications to resize their own window, so the resize may be silently ignored. If the interface appears clipped or scrolled after launch, **manually drag the terminal window to fit all content** — the interface will fill the available space correctly at any size.

### Hotkeys (both interfaces)

| Key | Action |
|-----|--------|
| `q` | Quit |
| `i` | Change the update interval at runtime |
| `m` | Request a restart with root privileges (falls back to a manual-restart notice if unavailable) |

### MSR Access

For accurate power and temperature readings, the tool needs MSR access:

```bash
# Option 1: Set capability (recommended)
sudo setcap cap_sys_rawio=ep ./cpu-monitor

# Option 2: Run as root
sudo ./cpu-monitor

# Option 3: Load msr module
sudo modprobe msr
```

Without MSR access, the tool falls back to sysfs readings which may be less accurate or unavailable on some systems.

## Architecture

The project follows a layered architecture with the interface split into a shared core and two interchangeable UI front ends:

- **Data Layer** (`src/data/`): Hardware abstraction, sysfs/procfs readers, PCM wrapper
- **Logic Layer** (`src/logic/`): Business logic, data interpretation, threshold calculations, and the shared layout module (`layout.c`) that both UIs use for sizing/formatting
- **CLI UI Layer** (`src/ui_cli/`): ANSI-based pseudo-graphical terminal interface (`make cli`)
- **GTK4 UI Layer** (`src/ui/`): GTK4 widgets, tab management, event handling (`make gui`)

See `DEVELOPER_README.md` for detailed architecture documentation, including the tab system and rules for adding new tabs.

## License

See LICENSE file for details.
