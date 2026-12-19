#!/usr/bin/env bash
# run_from_file_manager.sh — launches cpu-monitor from its own directory so
# the relative logs/ path resolves correctly regardless of CWD.
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR/.."
exec ./cpu-monitor "$@"
