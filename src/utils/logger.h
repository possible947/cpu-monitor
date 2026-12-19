/*
 * logger.h — logging setup (spec Section 3.5).
 */
#pragma once
#include <glib.h>
#ifdef __cplusplus
extern "C" {
#endif
void logger_init(const char *log_dir);
void logger_shutdown(void);
#ifdef __cplusplus
}
#endif
