/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_plotter_private.h"
#include <string.h>

typedef struct {
    GWeakRef window;
    GBytes *bytes;
    GFile *file;
} PlotExport;

static void request_free(PlotExport *r)
{
    g_weak_ref_clear(&r->window);
    g_bytes_unref(r->bytes);
    g_clear_object(&r->file);
    g_free(r);
}

static void report(PlotExport *r, const char *message)
{
    g_autoptr(GtkWindow) window = g_weak_ref_get(&r->window);
    if (!window || !gtk_window_get_child(window)) return;
    TioPlotterView *v = g_object_get_data(G_OBJECT(window), "tio-serial-plotter-view");
    if (!v) return;
    /* Dedicated dialog is accessible and is not overwritten by the live status
     * refresh. A closing plotter does not cancel an explicitly chosen write. */
    GtkAlertDialog *alert = gtk_alert_dialog_new("%s", message);
    gtk_alert_dialog_show(alert, window);
    g_object_unref(alert);
}

static void written(GObject *source, GAsyncResult *result, gpointer data)
{
    PlotExport *r = data;
    g_autoptr(GError) error = NULL;
    if (!g_file_replace_contents_finish(G_FILE(source), result, NULL, &error)) report(r, error->message);
    else report(r, _("Plot export saved."));
    request_free(r);
}

static void chosen(GObject *source, GAsyncResult *result, gpointer data)
{
    PlotExport *r = data;
    g_autoptr(GError) error = NULL;
    r->file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!r->file) {
        if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
            !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED)) report(r, error->message);
        request_free(r);
        return;
    }
    g_file_replace_contents_bytes_async(r->file, r->bytes, NULL, FALSE,
        G_FILE_CREATE_REPLACE_DESTINATION, NULL, written, r);
}

void tio_plotter_export(TioPlotterView *v, gboolean png)
{
    g_autoptr(GError) error = NULL;
    GBytes *bytes;
    if (png) bytes = tio_plotter_png(v, &error);
    else {
        char *csv = tio_plotter_model_csv(v->model);
        bytes = g_bytes_new_take(csv, strlen(csv));
    }
    if (!bytes) {
        GtkAlertDialog *alert = gtk_alert_dialog_new("%s", error->message);
        gtk_alert_dialog_show(alert, v->window); g_object_unref(alert);
        return;
    }
    PlotExport *r = g_new0(PlotExport, 1);
    g_weak_ref_init(&r->window, v->window); r->bytes = bytes;
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, png ? _("Export plot image") : _("Export plot samples"));
    gtk_file_dialog_set_initial_name(dialog, png ? "telemetry-plot.png" : "telemetry-plot.csv");
    gtk_file_dialog_save(dialog, v->window, NULL, chosen, r);
}
