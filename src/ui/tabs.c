/*
 * tabs.c — see tabs.h.
 */
#include "ui/tabs.h"

TabbedView_t tabs_new(void) {
    TabbedView_t tv;
    tv.root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    tv.stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(tv.stack), GTK_STACK_TRANSITION_TYPE_NONE);

    GtkWidget *switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(tv.stack));
    gtk_widget_set_halign(switcher, GTK_ALIGN_CENTER);

    gtk_box_append(GTK_BOX(tv.root), switcher);
    gtk_box_append(GTK_BOX(tv.root), tv.stack);
    gtk_widget_set_vexpand(tv.stack, TRUE);

    return tv;
}

GtkWidget *tabs_register(TabbedView_t *tabs, const char *name, const char *title,
                         GtkWidget *content) {
    gtk_stack_add_titled(GTK_STACK(tabs->stack), content, name, title);
    return content;
}
