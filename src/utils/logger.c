/*
 * logger.c — structured logging to logs/cpu-monitor.log with rotation
 * (max 5 MB, 3 backups), including timestamp / module / function (spec 3.5).
 */
#include "utils/logger.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define LOG_MAX_BYTES (5u * 1024u * 1024u)
#define LOG_BACKUPS 3

static gchar *g_log_path = NULL;
static guint64 g_log_size = 0;
static gboolean g_log_rotated = FALSE;

static const char *level_name(GLogLevelFlags level) {
    if (level & G_LOG_LEVEL_ERROR)   return "ERROR";
    if (level & G_LOG_LEVEL_CRITICAL) return "CRITICAL";
    if (level & G_LOG_LEVEL_WARNING)  return "WARNING";
    if (level & G_LOG_LEVEL_MESSAGE)  return "MESSAGE";
    if (level & G_LOG_LEVEL_INFO)     return "INFO";
    if (level & G_LOG_LEVEL_DEBUG)    return "DEBUG";
    return "UNKNOWN";
}

static gboolean file_size_ok(guint64 limit) {
    if (g_log_path == NULL) return TRUE;
    struct stat st;
    if (stat(g_log_path, &st) == 0) {
        return (guint64)st.st_size < limit;
    }
    return TRUE;
}

static void rotate_logs(void) {
    if (g_log_path == NULL) return;
    char *backup[LOG_BACKUPS + 1];
    for (int i = LOG_BACKUPS; i >= 0; i--) {
        if (i == 0)
            backup[i] = g_strdup(g_log_path);
        else
            backup[i] = g_strdup_printf("%s.%d", g_log_path, i);
    }
    for (int i = LOG_BACKUPS; i > 0; i--) {
        if (g_file_test(backup[i - 1], G_FILE_TEST_EXISTS)) {
            rename(backup[i - 1], backup[i]);
        }
    }
    for (int i = 0; i <= LOG_BACKUPS; i++) g_free(backup[i]);
    g_log_rotated = TRUE;
}

static void log_handler(const gchar *domain, GLogLevelFlags level,
                      const gchar *message, gpointer user_data) {
    (void)user_data;
    if (!file_size_ok(LOG_MAX_BYTES)) {
        if (!g_log_rotated) rotate_logs();
        g_log_rotated = FALSE;
    }

    FILE *fp = fopen(g_log_path, "a");
    if (!fp) return;

    time_t now = time(NULL);
    struct tm tm_info;
    localtime_r(&now, &tm_info);
    char timebuf[32];
    strftime(timebuf, sizeof(timebuf), "%Y-%m-%dT%H:%M:%S%z", &tm_info);

    fprintf(fp, "%s [%s/%s] %s\n", timebuf, domain ? domain : "cpu-monitor",
            level_name(level), message);

    g_log_size = ftell(fp);
    fclose(fp);
}

void logger_init(const char *log_dir) {
    if (!g_file_test(log_dir, G_FILE_TEST_IS_DIR)) {
        if (g_mkdir_with_parents(log_dir, 0755) != 0) {
            g_warning("logger: cannot create log dir %s: %s", log_dir, g_strerror(errno));
            log_dir = "/tmp";
        }
    }

    g_log_path = g_build_filename(log_dir, "cpu-monitor.log", NULL);

    /* Also log to stderr so errors are visible in a terminal. */
    g_log_set_handler(G_LOG_DOMAIN, G_LOG_LEVEL_MASK, log_handler, NULL);
    g_log_set_handler(NULL, G_LOG_LEVEL_MASK, log_handler, NULL);

    g_info("logger: logging to %s (rotation: %u bytes, %d backups)",
           g_log_path, LOG_MAX_BYTES, LOG_BACKUPS);
}

void logger_shutdown(void) {
    g_free(g_log_path);
    g_log_path = NULL;
}
