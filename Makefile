# Makefile for CPU-Monitor (C11 + single C++ PCM shim)
# Mixed build: gcc for .c, g++ for pcm_wrapper.cpp, final link via g++.
#
# `make gui` builds the GTK4 interface (`cpu-monitor`).
# `make cli` builds the CLI pseudo-graphical interface (`cpu-monitor-cli`),
# sharing the data/logic core but never linking against GTK4 (spec §1.1).
# `make` / `make all` builds both.

CC      := gcc
CXX     := g++

GLIB_CFLAGS := $(shell pkg-config --cflags glib-2.0)
GLIB_LIBS   := $(shell pkg-config --libs glib-2.0)
GTK_CFLAGS  := $(shell pkg-config --cflags gtk4)
GTK_LIBS    := $(shell pkg-config --libs gtk4)

CFLAGS   := -Wall -Wextra -std=c11 -O2 $(GLIB_CFLAGS) -I include -I src -I third_party/pcm/src
CXXFLAGS := -Wall -Wextra -O2 -std=c++17 $(GLIB_CFLAGS) -I include -I src -I third_party/pcm/src
CFLAGS_GUI   := $(CFLAGS) $(GTK_CFLAGS)
CXXFLAGS_GUI := $(CXXFLAGS) $(GTK_CFLAGS)
LDLIBS      := $(GLIB_LIBS) -lcap
LDLIBS_GUI  := $(GTK_LIBS) $(LDLIBS)

# Optional libadwaita (GUI only)
LIBADWAITA_CFLAGS :=
LIBADWAITA_LIBS   :=
ifeq ($(shell pkg-config --exists libadwaita-1 && echo yes),yes)
    LIBADWAITA_CFLAGS := $(shell pkg-config --cflags libadwaita-1)
    LIBADWAITA_LIBS   := $(shell pkg-config --libs libadwaita-1)
    CFLAGS_GUI   += -DHAVE_LIBADWAITA $(LIBADWAITA_CFLAGS)
    CXXFLAGS_GUI += -DHAVE_LIBADWAITA $(LIBADWAITA_CFLAGS)
    LDLIBS_GUI   += $(LIBADWAITA_LIBS)
    HAVE_ADWAITA := yes
else
    HAVE_ADWAITA := no
endif

# PCM static library (built by the `pcm` target below)
PCM_BUILD_DIR  := third_party/pcm/build
PCM_LIB_DIR    := $(PCM_BUILD_DIR)/src
PCM_STATIC_LIB := $(PCM_LIB_DIR)/libPCM_STATIC_SILENT.a

# Core object files: data + logic + utils layers, shared by both UIs and
# by the test binary. Contains no GTK dependency (spec §8.1).
CORE_C_SRCS := \
    src/data/cpu_info.c \
    src/data/sysfs_reader.c \
    src/data/msr_params.c \
    src/data/metrics_collector.c \
    src/logic/cpu_monitor.c \
    src/logic/layout.c \
    src/utils/logger.c

CORE_CPP_SRCS := src/data/pcm_wrapper.cpp

# GTK4 interface sources (`make gui`)
GUI_C_SRCS := \
    src/main.c \
    src/ui/main_window.c \
    src/ui/numa_panel.c \
    src/ui/tabs.c

# CLI interface sources (`make cli`)
CLI_C_SRCS := \
    src/main_cli.c \
    src/ui_cli/cli_main.c

# Test sources
TEST_SRCS := tests/test_cpu_monitor.c

CORE_OBJS := $(CORE_C_SRCS:.c=.o) $(CORE_CPP_SRCS:.cpp=.o)
GUI_OBJS  := $(GUI_C_SRCS:.c=.o)
CLI_OBJS  := $(CLI_C_SRCS:.c=.o)
TEST_OBJS := $(TEST_SRCS:.c=.o)

BIN_GUI  := cpu-monitor
BIN_CLI  := cpu-monitor-cli
TEST_BIN := tests/test_cpu_monitor

PREFIX  ?= /usr/local
DESTDIR ?=

.PHONY: all gui cli clean debug valgrind check-env test pcm help install uninstall

all: gui cli

gui: pcm $(BIN_GUI)
cli: pcm $(BIN_CLI)

help:
	@echo "Targets: all | gui | cli | pcm | test | check-env | debug | valgrind | clean"

# ---- PCM static library ----
pcm: $(PCM_STATIC_LIB)

$(PCM_STATIC_LIB):
	cmake -S third_party/pcm -B $(PCM_BUILD_DIR) \
		-DCMAKE_BUILD_TYPE=Release -DPCM_BUILD_EXECUTABLES=OFF
	cmake --build $(PCM_BUILD_DIR) --target PCM_STATIC_SILENT -j$$(nproc)

# ---- Pattern rules ----
# GUI sources need GTK4 cflags; core/CLI sources only need GLib.
$(GUI_OBJS): %.o: %.c
	$(CC) $(CFLAGS_GUI) -c $< -o $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

# ---- Link (via g++ for libstdc++) ----
$(BIN_GUI): $(CORE_OBJS) $(GUI_OBJS) $(PCM_STATIC_LIB)
	$(CXX) $(CXXFLAGS_GUI) -o $@ $(CORE_OBJS) $(GUI_OBJS) \
		$(PCM_STATIC_LIB) -lstdc++ -lpthread $(LDFLAGS) $(LDLIBS_GUI)

$(BIN_CLI): $(CORE_OBJS) $(CLI_OBJS) $(PCM_STATIC_LIB)
	$(CXX) $(CXXFLAGS) -o $@ $(CORE_OBJS) $(CLI_OBJS) \
		$(PCM_STATIC_LIB) -lstdc++ -lpthread $(LDFLAGS) $(LDLIBS)

# ---- Tests ----
$(TEST_BIN): $(TEST_OBJS) $(CORE_OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $(TEST_OBJS) $(CORE_OBJS) \
		$(PCM_STATIC_LIB) -lstdc++ -lpthread $(LDFLAGS) $(GLIB_LIBS) -lcap

test: pcm $(TEST_BIN)
	$(TEST_BIN)

# ---- Debug / sanitizer ----
debug: CFLAGS := -Wall -Wextra -std=c11 -g -DDEBUG -fsanitize=address $(GLIB_CFLAGS) -I include -I src -I third_party/pcm/src
debug: CFLAGS_GUI := $(CFLAGS) $(GTK_CFLAGS)
debug: CXXFLAGS := -Wall -Wextra -O0 -g -DDEBUG -fsanitize=address -std=c++17 $(GLIB_CFLAGS) -I include -I src -I third_party/pcm/src
debug: CXXFLAGS_GUI := $(CXXFLAGS) $(GTK_CFLAGS)
debug: LDFLAGS := -fsanitize=address
debug: clean pcm
	$(MAKE) CFLAGS="$(CFLAGS)" CFLAGS_GUI="$(CFLAGS_GUI)" CXXFLAGS="$(CXXFLAGS)" \
		CXXFLAGS_GUI="$(CXXFLAGS_GUI)" LDFLAGS="$(LDFLAGS)" all

valgrind: gui
	valgrind --leak-check=full --show-leak-kinds=all ./$(BIN_GUI) --interval 1 || true

check-env:
	bash scripts/check_env.sh

# ---- Install (run `make` first, then `sudo make install`) ----
# Grants cap_sys_rawio to the GUI binary (MSR access), installs the desktop
# entry (System Tools menu, themed icon) and a modules-load.d entry for msr.
install:
	@test -f $(BIN_GUI) -a -f $(BIN_CLI) || { echo "Run 'make' first, then 'sudo make install'"; exit 1; }
	install -Dm755 $(BIN_GUI) $(DESTDIR)$(PREFIX)/bin/$(BIN_GUI)
	install -Dm755 $(BIN_CLI) $(DESTDIR)$(PREFIX)/bin/$(BIN_CLI)
	install -Dm644 data/cpu-monitor.desktop $(DESTDIR)$(PREFIX)/share/applications/cpu-monitor.desktop
	install -Dm644 data/msr.conf $(DESTDIR)/etc/modules-load.d/cpu-monitor-msr.conf
	@if [ -z "$(DESTDIR)" ]; then \
		for b in $(BIN_GUI) $(BIN_CLI); do \
			setcap cap_sys_rawio=ep $(PREFIX)/bin/$$b \
				|| echo "warning: setcap failed for $$b; run as root for temperature/power"; \
		done; \
		modprobe msr 2>/dev/null || true; \
		update-desktop-database $(PREFIX)/share/applications 2>/dev/null || true; \
	fi

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(BIN_GUI) $(DESTDIR)$(PREFIX)/bin/$(BIN_CLI)
	rm -f $(DESTDIR)$(PREFIX)/share/applications/cpu-monitor.desktop
	rm -f $(DESTDIR)/etc/modules-load.d/cpu-monitor-msr.conf

clean:
	rm -f $(CORE_OBJS) $(GUI_OBJS) $(CLI_OBJS) $(BIN_GUI) $(BIN_CLI) $(TEST_OBJS) $(TEST_BIN)
	rm -rf $(PCM_BUILD_DIR)

