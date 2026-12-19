/*
 * pcm_wrapper.h — extern "C" shim over Intel PCM (spec Section 1.4).
 *
 * The only C++ translation unit in the project. Exposes a pure-C API that
 * the C data/logic/ui layers call. Internally uses the standard PCM flow:
 * PCM::getInstance() -> program() -> getSystemCounterState() before/after
 * -> getConsumedJoules / getDRAMConsumedJoules / getThermalHeadroom.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returns TRUE once PCM::getInstance()->program() has succeeded. The result
 * is cached: a failed program() is never retried, but pcm_available() will
 * reflect the latest state. */
bool pcm_available(void);

/* Number of sockets PCM detected (0 if pcm_available() is false). */
int pcm_socket_count(void);

/* Single-call sampling: on first call, initializes state and returns FALSE.
 * On subsequent calls, computes delta from previous sample and returns TRUE.
 * Returns FALSE if PCM is not available. */
bool pcm_sample(void);

/* Joules consumed between the most recent begin/end pair, in Joules.
 * -1.0 if unavailable. */
double pcm_socket_package_joules(int socket);
double pcm_socket_dram_joules(int socket);

/* Temperature in Celsius = TjMax - thermal_headroom. -1.0 if unavailable. */
double pcm_socket_temperature_c(int socket);

/* Watts for the most recent interval, computed inside pcm_sample().
 * -1.0 if unavailable. */
double pcm_socket_package_watts(int socket);
double pcm_socket_dram_watts(int socket);

/* Internal plumbing called by the C logic layer: TjMax per socket (Celsius)
 * and the elapsed interval seconds between sample_begin/end pairs. */
void pcm_set_tjmax(int socket, double tjmax_c);
void pcm_set_interval_seconds(double secs);

#ifdef __cplusplus
}
#endif
