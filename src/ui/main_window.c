/*
 * main_window.c — GTK4 main window: layout, CSS, key + timer wiring.
 *
 * A small AppUI struct holds the CpuMonitor pointer plus all widget
 * references that callbacks need (CpuMonitor itself is a plain C struct,
 * not a GObject, so g_object_set_data cannot be used on it).
 */
#include "ui/main_window.h"
#include "ui/numa_panel.h"
#include "ui/tabs.h"

#include <unistd.h>

static gboolean on_tick(gpointer user_data);

typedef struct {
    CpuMonitor *monitor;
    GtkWidget  *window;
    GtkWidget  *numa_panel;
    guint       timer_id;
} AppUI;

static void restart_timer(AppUI *ui) {
    if (ui->timer_id) g_source_remove(ui->timer_id);
    guint interval_sec = (guint)(cpu_monitor_interval(ui->monitor) + 0.5);
    if (interval_sec == 0) interval_sec = 1;
    ui->timer_id = g_timeout_add_seconds(interval_sec, on_tick, ui);
}

/* Hotkey 'i' (spec §6): prompt for a new interval in seconds. */
static void on_interval_response(GtkDialog *dialog, int response, gpointer user_data) {
    AppUI *ui = (AppUI *)user_data;
    if (response == GTK_RESPONSE_OK) {
        GtkWidget *entry = g_object_get_data(G_OBJECT(dialog), "entry");
        const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
        double val = g_ascii_strtod(text, NULL);
        if (val > 0.0) {
            cpu_monitor_set_interval(ui->monitor, val);
            restart_timer(ui);
        }
    }
    gtk_window_destroy(GTK_WINDOW(dialog));
}

static void prompt_interval(AppUI *ui) {
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Update interval",
        GTK_WINDOW(ui->window), GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_OK", GTK_RESPONSE_OK, NULL);

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *label = gtk_label_new("Interval (seconds):");
    GtkWidget *entry = gtk_entry_new();
    char buf[32];
    g_snprintf(buf, sizeof(buf), "%.2f", cpu_monitor_interval(ui->monitor));
    gtk_editable_set_text(GTK_EDITABLE(entry), buf);
    gtk_box_append(GTK_BOX(content), label);
    gtk_box_append(GTK_BOX(content), entry);
    g_object_set_data(G_OBJECT(dialog), "entry", entry);

    g_signal_connect(dialog, "response", G_CALLBACK(on_interval_response), ui);
    gtk_widget_set_visible(dialog, TRUE);
}

static void show_root_restart_message(AppUI *ui, const char *text) {
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(ui->window), GTK_DIALOG_MODAL,
        GTK_MESSAGE_INFO, GTK_BUTTONS_OK, "%s", text);
    g_signal_connect(dialog, "response", G_CALLBACK(gtk_window_destroy), NULL);
    gtk_widget_set_visible(dialog, TRUE);
}

/* The root instance exited: 126/127 mean authentication failed or was
 * dismissed, so bring this window back; anything else is a normal quit. */
static void on_root_child_done(GObject *src, GAsyncResult *res, gpointer user_data) {
    AppUI *ui = (AppUI *)user_data;
    GSubprocess *proc = G_SUBPROCESS(src);
    g_subprocess_wait_finish(proc, res, NULL);
    int code = g_subprocess_get_if_exited(proc) ? g_subprocess_get_exit_status(proc) : -1;
    g_object_unref(proc);
    if (code == 126 || code == 127 || code == -1) {
        gtk_widget_set_visible(ui->window, TRUE);
        show_root_restart_message(ui, "Privileged restart failed or was cancelled.");
    } else {
        gtk_window_destroy(GTK_WINDOW(ui->window));
    }
}

/* Hotkey 'm' (spec §6): relaunch as root via pkexec. pkexec wipes the
 * environment, so the display variables are passed explicitly. */
static void request_root_restart(AppUI *ui) {
    if (geteuid() == 0) {
        show_root_restart_message(ui, "Already running as root.");
        return;
    }
    char *pkexec = g_find_program_in_path("pkexec");
    char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (!pkexec || !exe) {
        show_root_restart_message(ui,
            "Automatic privileged restart is not available on this system.\n"
            "Please restart cpu-monitor manually as root (e.g. 'sudo ./cpu-monitor').");
        g_free(pkexec);
        g_free(exe);
        return;
    }

    GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(argv, pkexec);
    g_ptr_array_add(argv, g_strdup("env"));
    static const char *vars[] = { "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY",
                                  "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS",
                                  "GDK_BACKEND", NULL };
    for (int i = 0; vars[i]; i++) {
        const char *v = g_getenv(vars[i]);
        if (v) g_ptr_array_add(argv, g_strdup_printf("%s=%s", vars[i], v));
    }
    g_ptr_array_add(argv, exe);
    g_ptr_array_add(argv, NULL);

    GError *err = NULL;
    GSubprocess *proc = g_subprocess_newv((const gchar * const *)argv->pdata,
                                          G_SUBPROCESS_FLAGS_NONE, &err);
    g_ptr_array_free(argv, TRUE);
    if (!proc) {
        show_root_restart_message(ui, err ? err->message : "Failed to start pkexec.");
        g_clear_error(&err);
        return;
    }
    /* Hide this instance while the root one runs so two monitors never
     * sample at once; it is restored if authentication fails. */
    gtk_widget_set_visible(ui->window, FALSE);
    g_subprocess_wait_async(proc, NULL, on_root_child_done, ui);
}

static gboolean on_key_pressed(GtkEventControllerKey *key, guint keyval,
                               guint keycode, GdkModifierType state, gpointer user_data) {
    (void)key; (void)keycode; (void)state;
    AppUI *ui = (AppUI *)user_data;
    if (keyval == GDK_KEY_q || keyval == GDK_KEY_Q) {
        gtk_window_close(GTK_WINDOW(ui->window));
        return GDK_EVENT_STOP;
    }
    if (keyval == GDK_KEY_i || keyval == GDK_KEY_I) {
        prompt_interval(ui);
        return GDK_EVENT_STOP;
    }
    if (keyval == GDK_KEY_m || keyval == GDK_KEY_M) {
        request_root_restart(ui);
        return GDK_EVENT_STOP;
    }
    return GDK_EVENT_PROPAGATE;
}

static gboolean on_tick(gpointer user_data) {
    AppUI *ui = (AppUI *)user_data;

    cpu_monitor_tick(ui->monitor);

    MetricsSnapshot_t *snap = cpu_monitor_snapshot(ui->monitor);
    CpuTopology_t *topo = cpu_monitor_topology(ui->monitor);

    g_mutex_lock(&snap->mutex);


    /* Status line, identical to the CLI (spec §5). */
    gchar *status_text = g_strdup_printf(
        "q - quit | i - interval | m - root restart | msr: %s | interval: %.2gs",
        snap->msr_available ? "ON" : "OFF", cpu_monitor_interval(ui->monitor));
    numa_panel_set_status(ui->numa_panel, status_text);
    g_free(status_text);

    numa_panel_refresh(ui->numa_panel, topo, snap);

    g_mutex_unlock(&snap->mutex);

    return G_SOURCE_CONTINUE;
}

static void load_css(void) {
    const char *css_data =
        "window { background-color: #1e1e1e; color: #eeeeee; }"
        "label { color: #eeeeee; }"
        ".warn-banner { background: #3d2e1e; color: #ffb74d; border: 1px solid #ffb74d; "
                       "border-radius: 4px; padding: 6px; margin: 4px; }";

    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css_data);
    GdkDisplay *display = gdk_display_get_default();
    gtk_style_context_add_provider_for_display(display,
                                               GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

static GtkWidget *create_warning_banner(const char *message) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(box, "warn-banner");
    GtkWidget *icon = gtk_image_new_from_icon_name("dialog-warning");
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    GtkWidget *label = gtk_label_new(message);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0);
    gtk_box_append(GTK_BOX(box), icon);
    gtk_box_append(GTK_BOX(box), label);
    gtk_widget_set_hexpand(label, TRUE);
    return box;
}

void main_window_create(GtkApplication *app, CpuMonitor *monitor) {
    load_css();

    /* Prefer dark theme when available. */
    GtkSettings *settings = gtk_settings_get_default();
    g_object_set(G_OBJECT(settings), "gtk-application-prefer-dark-theme", TRUE, NULL);

    AppUI *ui = g_new0(AppUI, 1);
    ui->monitor = monitor;

    const LayoutParams_t *layout = cpu_monitor_layout(monitor);

    GtkWidget *window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(window), "CPU-Monitor");
    ui->window = window;

    CpuTopology_t *topo = cpu_monitor_topology(monitor);

    ui->numa_panel  = numa_panel_new(topo, layout);

    /* Tab system (spec §1.2): only the CPU tab exists today; future tabs
     * (Memory, IO, GPU) register the same way. */
    TabbedView_t tabs = tabs_new();

    GtkWidget *cpu_tab = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(cpu_tab, 10);
    gtk_widget_set_margin_end(cpu_tab, 10);
    gtk_widget_set_margin_top(cpu_tab, 10);
    gtk_widget_set_margin_bottom(cpu_tab, 10);
    tabs_register(&tabs, "cpu", "CPU", cpu_tab);

    gtk_window_set_child(GTK_WINDOW(window), tabs.root);

    gtk_box_append(GTK_BOX(cpu_tab), ui->numa_panel);

    /* Optional warning banner — shown once at startup if MSR unavailable. */
    const char *banner = cpu_monitor_error_banner(monitor);
    if (banner) {
        GtkWidget *warn = create_warning_banner(banner);
        gtk_box_append(GTK_BOX(cpu_tab), warn);
        gtk_widget_set_visible(warn, TRUE);
    }

    /* Key controller for q/i/m hotkeys */
    GtkEventController *key_ctrl = gtk_event_controller_key_new();
    gtk_widget_add_controller(window, key_ctrl);
    g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), ui);

    /* Register timer */
    restart_timer(ui);

    /* First refresh immediately so the window isn't blank */
    on_tick(ui);

    gtk_widget_set_visible(window, TRUE);
    gtk_window_present(GTK_WINDOW(window));
}
