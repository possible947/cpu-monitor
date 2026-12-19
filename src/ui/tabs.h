/*
 * tabs.h — tab management module (spec §1.2, §8.1, §9).
 *
 * Thin wrapper around GtkStack/GtkStackSwitcher so the rest of the UI code
 * only deals with "register a named tab, get the container widget back".
 * Only the CPU tab is populated today; adding Memory/IO/GPU later is just
 * another tabs_register() call plus its own panel module.
 */
#pragma once

#include <gtk/gtk.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    GtkWidget *root;       /* vertical box: switcher + stack, add this to the window */
    GtkWidget *stack;
} TabbedView_t;

/* Create an empty tabbed container. */
TabbedView_t tabs_new(void);

/* Register a new tab titled `title` (unique key `name`) showing `content`.
 * Returns `content` for convenience. */
GtkWidget *tabs_register(TabbedView_t *tabs, const char *name, const char *title,
                         GtkWidget *content);

#ifdef __cplusplus
}
#endif
