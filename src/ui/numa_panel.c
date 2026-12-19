/*
 * numa_panel.c — GTK4 counterpart of the CLI frame (spec §2, §3, §4).
 *
 * The whole main block is drawn by one GtkDrawingArea so it mirrors the CLI
 * exactly: boxed NUMA columns (header / model + thread count / thread lines /
 * temp + power) and a status row. Thread lines use the shared
 * layout_format_thread_line() text; the load bar is a colored background
 * (blue/green/orange by frequency mode) spanning the full column width and
 * filled proportionally to load (spec §4.3).
 */
#include "ui/numa_panel.h"

#include <math.h>
#include <string.h>

#define FONT_DESC "Monospace 11"
#define PAD_X 8.0
#define ROW_PAD 4.0

typedef struct {
    char   *line;
    double  load;
    FreqMode mode;
} ThreadRow;

typedef struct {
    char *title, *model, *threads, *temp, *power;
    GArray *rows;           /* ThreadRow, in node thread order */
} NodeData;

typedef struct {
    int       num_nodes;
    NodeData *nodes;
    int       rows_per_column;
    char     *status;
    LayoutParams_t layout;
    int       cell_w, cell_h;  /* px, measured once */
} PanelData;

static void node_data_clear_rows(NodeData *nd) {
    for (guint i = 0; i < nd->rows->len; i++)
        g_free(g_array_index(nd->rows, ThreadRow, i).line);
    g_array_set_size(nd->rows, 0);
}

static void panel_data_free(gpointer data) {
    PanelData *pd = data;
    for (int n = 0; n < pd->num_nodes; n++) {
        NodeData *nd = &pd->nodes[n];
        node_data_clear_rows(nd);
        g_array_free(nd->rows, TRUE);
        g_free(nd->title); g_free(nd->model); g_free(nd->threads);
        g_free(nd->temp); g_free(nd->power);
    }
    g_free(pd->nodes);
    g_free(pd->status);
    g_free(pd);
}

static void set_rgb(cairo_t *cr, FreqMode mode) {
    switch (mode) {
        case FREQ_MODE_NOMINAL: cairo_set_source_rgb(cr, 0.306, 0.604, 0.024); break;
        case FREQ_MODE_TURBO:   cairo_set_source_rgb(cr, 1.0, 0.529, 0.0);     break;
        default:                cairo_set_source_rgb(cr, 0.173, 0.435, 0.733); break;
    }
}

static void draw_text(cairo_t *cr, PangoLayout *pl, const char *text,
                      double x, double y, double max_w) {
    pango_layout_set_text(pl, text, -1);
    pango_layout_set_width(pl, max_w > 0 ? (int)(max_w * PANGO_SCALE) : -1);
    pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_END);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, pl);
}

static void hline(cairo_t *cr, double x1, double x2, double y) {
    cairo_move_to(cr, x1, y);
    cairo_line_to(cr, x2, y);
    cairo_stroke(cr);
}

static void draw_cb(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data) {
    (void)height;
    PanelData *pd = data;
    int N = pd->num_nodes;
    if (N <= 0) return;

    PangoLayout *pl = gtk_widget_create_pango_layout(GTK_WIDGET(area), "");
    PangoFontDescription *fd = pango_font_description_from_string(FONT_DESC);
    pango_layout_set_font_description(pl, fd);
    pango_font_description_free(fd);

    int tw, th;
    pango_layout_set_text(pl, "0", -1);
    pango_layout_get_pixel_size(pl, &tw, &th);
    double rh = th + ROW_PAD;
    double colw = (double)(width - 1) / N;
    double fg = 0.93;

    cairo_set_line_width(cr, 1.0);
    double y = 0.5;
    int rows = pd->rows_per_column;

    /* Section y offsets (in rows), identical to the CLI frame order. */
    double y_hdr   = y + rh * 0 + 0;           /* header row top */
    double y_b1    = y_hdr + rh;
    double y_model = y_b1;
    double y_b2    = y_model + rh * 2;
    double y_rows  = y_b2;
    double y_b3    = y_rows + rh * rows;
    double y_temp  = y_b3;
    double y_b4    = y_temp + rh * 2;
    double y_stat  = y_b4;
    double y_b5    = y_stat + rh;

    /* Thread bars first, so text and borders draw over them. */
    for (int n = 0; n < N; n++) {
        double x0 = n * colw + 0.5;
        for (guint r = 0; r < pd->nodes[n].rows->len && (int)r < rows; r++) {
            ThreadRow *tr = &g_array_index(pd->nodes[n].rows, ThreadRow, r);
            double load = tr->load < 0.0 ? 0.0 : (tr->load > 100.0 ? 100.0 : tr->load);
            double fill = (colw - 1) * load / 100.0;
            if (fill < 1.0) continue;
            set_rgb(cr, tr->mode);
            cairo_rectangle(cr, x0 + 1, y_rows + r * rh, fill, rh);
            cairo_fill(cr);
        }
    }

    cairo_set_source_rgb(cr, fg, fg, fg);
    double ty = (rh - th) / 2.0;
    for (int n = 0; n < N; n++) {
        NodeData *nd = &pd->nodes[n];
        double x0 = n * colw + 0.5, tx = x0 + PAD_X, mw = colw - 2 * PAD_X;
        draw_text(cr, pl, nd->title,   tx, y_hdr + ty, mw);
        draw_text(cr, pl, nd->model,   tx, y_model + ty, mw);
        draw_text(cr, pl, nd->threads, tx, y_model + rh + ty, mw);
        for (guint r = 0; r < nd->rows->len && (int)r < rows; r++)
            draw_text(cr, pl, g_array_index(nd->rows, ThreadRow, r).line,
                      tx, y_rows + r * rh + ty, mw);
        draw_text(cr, pl, nd->temp,  tx, y_temp + ty, mw);
        draw_text(cr, pl, nd->power, tx, y_temp + rh + ty, mw);
    }
    draw_text(cr, pl, pd->status ? pd->status : "", 0.5 + PAD_X, y_stat + ty, width - 2 * PAD_X);

    /* Frame: horizontal separators, outer box, column dividers. */
    cairo_set_source_rgb(cr, 0.5, 0.5, 0.5);
    double ys[] = { y, y_b1, y_b2, y_b3, y_b4, y_b5 };
    for (guint i = 0; i < G_N_ELEMENTS(ys); i++) hline(cr, 0.5, width - 0.5, ys[i]);
    for (int n = 0; n <= N; n++) {
        double x = n * colw + 0.5;
        double bottom = (n == 0 || n == N) ? y_b5 : y_b4;
        cairo_move_to(cr, x, y);
        cairo_line_to(cr, x, bottom);
        cairo_stroke(cr);
    }
    /* Status row has only outer borders. */
    g_object_unref(pl);
}

static void measure(GtkWidget *w, PanelData *pd) {
    PangoLayout *pl = gtk_widget_create_pango_layout(w, "0");
    PangoFontDescription *fd = pango_font_description_from_string(FONT_DESC);
    pango_layout_set_font_description(pl, fd);
    pango_font_description_free(fd);
    pango_layout_get_pixel_size(pl, &pd->cell_w, &pd->cell_h);
    g_object_unref(pl);
}

GtkWidget *numa_panel_new(CpuTopology_t *topo, const LayoutParams_t *layout) {
    PanelData *pd = g_new0(PanelData, 1);
    pd->layout = *layout;
    pd->rows_per_column = layout->rows_per_column > 0 ? layout->rows_per_column : 16;
    pd->num_nodes = topo->num_numa_nodes;
    pd->nodes = g_new0(NodeData, pd->num_nodes > 0 ? pd->num_nodes : 1);
    for (int n = 0; n < pd->num_nodes; n++) {
        NodeData *nd = &pd->nodes[n];
        nd->rows = g_array_new(FALSE, TRUE, sizeof(ThreadRow));
        nd->title = g_strdup_printf("NUMA %d", topo->numa_nodes[n].node_id);
        int si = (n < topo->num_sockets) ? n : 0;
        const char *model = topo->sockets[si].model;
        if (g_str_has_prefix(model, "Intel(R) ")) model += strlen("Intel(R) ");
        nd->model = g_strdup(model);
        nd->threads = g_strdup_printf("%u threads", topo->numa_nodes[n].thread_count);
        nd->temp = g_strdup("Temp: N/A");
        nd->power = g_strdup("Power: N/A");
    }

    GtkWidget *area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(area, TRUE);
    gtk_widget_set_vexpand(area, FALSE);
    g_object_set_data_full(G_OBJECT(area), "panel-data", pd, panel_data_free);
    measure(area, pd);

    /* Rows: top border + header + model/threads(2) + rows + temp/power(2) + status. */
    int total_rows = 1 + 2 + pd->rows_per_column + 2 + 1;
    int h = (int)((pd->cell_h + ROW_PAD) * total_rows) + 2;
    int w = pd->cell_w * layout->cli_width;
    gtk_widget_set_size_request(area, w, h);
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), w);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), h);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw_cb, pd, NULL);
    return area;
}

void numa_panel_set_status(GtkWidget *widget, const char *text) {
    PanelData *pd = g_object_get_data(G_OBJECT(widget), "panel-data");
    if (!pd) return;
    g_free(pd->status);
    pd->status = g_strdup(text);
}

void numa_panel_refresh(GtkWidget *widget, CpuTopology_t *topo, MetricsSnapshot_t *snap) {
    PanelData *pd = g_object_get_data(G_OBJECT(widget), "panel-data");
    if (!pd) return;

    for (int n = 0; n < pd->num_nodes; n++) {
        NodeData *nd = &pd->nodes[n];
        NumaNode_t *node = &topo->numa_nodes[n];
        int si = (n < topo->num_sockets) ? n : 0;
        SocketMetric_t *sm = &snap->sockets[si];

        g_free(nd->temp);
        g_free(nd->power);
        nd->temp  = (sm->temp_c < 0.0) ? g_strdup("Temp: N/A")
                                       : g_strdup_printf("Temp: %.0f\xC2\xB0" "C", sm->temp_c);
        nd->power = (sm->package_watts < 0.0) ? g_strdup("Power: N/A")
                                              : g_strdup_printf("Power: %.0fW", sm->package_watts);

        node_data_clear_rows(nd);
        for (guint t = 0; t < node->thread_count; t++) {
            int cpu = node->thread_ids[t];
            if (cpu < 0 || cpu >= snap->num_threads) continue;
            ThreadMetric_t *tm = &snap->threads[cpu];
            char line[128];
            layout_format_thread_line(line, sizeof(line), &pd->layout, tm->thread_id,
                                      tm->freq_mhz, tm->load_percent);
            ThreadRow tr = { g_strdup(line), tm->load_percent, tm->freq_mode };
            g_array_append_val(nd->rows, tr);
        }
    }
    gtk_widget_queue_draw(widget);
}
