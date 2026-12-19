/*
 * pcm_wrapper.cpp — extern "C" shim over Intel PCM (spec Section 1.4).
 *
 * Uses the standard PCM flow: PCM::getInstance() -> program() -> per
 * interval getSystemCounterState() before/after -> getConsumedJoules /
 * getDRAMConsumedJoules / getThermalHeadroom.
 *
 * Shares the MSR availability result from msr_params so PCM does not probe
 * the capability twice. TjMax per socket is provided by the C layer
 * (read from MSR 0x1A2 in msr_params.c) via pcm_set_tjmax().
 *
 * Sampling model: pcm_sample() is called once per tick. On the first call
 * it stores the baseline state and returns FALSE (no metrics yet). On
 * subsequent calls it computes deltas against the stored baseline,
 * caches the results, then advances the baseline for the next tick.
 * This ensures the energy delta spans the actual update interval.
 */
#include "pcm_wrapper.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "cpucounters.h"

using namespace pcm;

extern "C" {
#include "data/msr_params.h"
}

static std::atomic<bool>   g_pcm_programmed{false};
static std::atomic<bool>   g_pcm_failed{false};
static int                 g_socket_count = 0;

static std::vector<SocketCounterState> g_before;
static bool g_has_before = false;

/* Per-socket TjMax (Celsius), provided by the C layer via pcm_set_tjmax(). */
static double g_tjmax[64] = {0};
static double g_last_interval_seconds = 1.0;

/* Cached metrics from the most recent pcm_sample() call. */
static double g_package_watts[64] = {-1.0};
static double g_dram_watts[64] = {-1.0};
static double g_temp_c[64] = {-1.0};

void pcm_set_tjmax(int socket, double tjmax_c) {
    if (socket >= 0 && socket < 64) g_tjmax[socket] = tjmax_c;
}

void pcm_set_interval_seconds(double secs) {
    if (secs > 0.0) g_last_interval_seconds = secs;
}

bool pcm_available(void) {
    if (g_pcm_programmed.load(std::memory_order_relaxed)) return true;
    if (g_pcm_failed.load(std::memory_order_relaxed))   return false;

    if (!msr_is_available()) {
        g_pcm_failed.store(true, std::memory_order_relaxed);
        return false;
    }

    PCM *pcm = PCM::getInstance();
    if (!pcm) {
        g_pcm_failed.store(true, std::memory_order_relaxed);
        return false;
    }

    PCM::ErrorCode status = pcm->program();
    if (status != PCM::Success) {
        g_pcm_failed.store(true, std::memory_order_relaxed);
        g_warning("pcm_wrapper: PCM::program() failed with code %d", (int)status);
        return false;
    }

    g_socket_count = (int)pcm->getNumSockets();
    if (g_socket_count <= 0) {
        g_pcm_failed.store(true, std::memory_order_relaxed);
        return false;
    }
    if (g_socket_count > 64) g_socket_count = 64;

    g_pcm_programmed.store(true, std::memory_order_relaxed);
    return true;
}

int pcm_socket_count(void) {
    if (!pcm_available()) return 0;
    return g_socket_count;
}

static void get_socket_states(std::vector<SocketCounterState> &out) {
    PCM *pcm = PCM::getInstance();
    std::vector<CoreCounterState>   core_states;
    SystemCounterState              system_state;
    out.resize(g_socket_count);
    pcm->getAllCounterStates(system_state, out, core_states);
}

static double joules_to_watts(double joules, double secs) {
    if (secs <= 0.0 || joules < 0.0) return -1.0;
    return joules / secs;
}

bool pcm_sample(void) {
    if (!pcm_available()) return false;

    std::vector<SocketCounterState> current(g_socket_count);
    get_socket_states(current);

    if (!g_has_before) {
        /* First call: store current state as baseline and return FALSE
         * (no metrics yet). Use swap to avoid copying SocketCounterState. */
        g_before.swap(current);
        g_has_before = true;
        return false;
    }

    /* Compute metrics from g_before (previous tick) and current (this tick). */
    for (int i = 0; i < g_socket_count; i++) {
        double pkg_j = -1.0, dram_j = -1.0;
        try {
            pkg_j = getConsumedJoules(g_before[i], current[i]);
            dram_j = getDRAMConsumedJoules(g_before[i], current[i]);
        } catch (...) {}

        g_package_watts[i] = joules_to_watts(pkg_j, g_last_interval_seconds);
        g_dram_watts[i] = joules_to_watts(dram_j, g_last_interval_seconds);

        try {
            int32 headroom = getThermalHeadroom(g_before[i], current[i]);
            if (headroom == PCM_INVALID_THERMAL_HEADROOM) {
                g_temp_c[i] = -1.0;
            } else {
                double tjmax = g_tjmax[i];
                if (tjmax <= 0.0) {
                    g_temp_c[i] = -1.0;
                } else {
                    double temp = tjmax - (double)headroom;
                    if (temp < -50.0 || temp > 200.0) {
                        g_temp_c[i] = -1.0;
                    } else {
                        g_temp_c[i] = temp;
                    }
                }
            }
        } catch (...) {
            g_temp_c[i] = -1.0;
        }
    }

    /* Advance baseline: move current state to g_before for next tick. */
    g_before.swap(current);
    return true;
}

double pcm_socket_package_joules(int socket) {
    /* Joules not cached; only watts are cached. Return -1.0. */
    (void)socket;
    return -1.0;
}

double pcm_socket_dram_joules(int socket) {
    (void)socket;
    return -1.0;
}

double pcm_socket_temperature_c(int socket) {
    if (socket < 0 || socket >= g_socket_count) return -1.0;
    return g_temp_c[socket];
}

double pcm_socket_package_watts(int socket) {
    if (socket < 0 || socket >= g_socket_count) return -1.0;
    return g_package_watts[socket];
}

double pcm_socket_dram_watts(int socket) {
    if (socket < 0 || socket >= g_socket_count) return -1.0;
    return g_dram_watts[socket];
}
