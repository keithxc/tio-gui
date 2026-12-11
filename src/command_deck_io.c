/* SPDX-License-Identifier: GPL-3.0-only */
#include "command_deck_private.h"
#include "quick_preset_io.h"
#include <string.h>

typedef struct { GWeakRef deck, page; GCancellable *cancel; GBytes *bytes; gboolean exporting; } Request;
static void release(Request *r)
{
    g_weak_ref_clear(&r->deck); g_weak_ref_clear(&r->page);
    g_object_unref(r->cancel); g_clear_pointer(&r->bytes, g_bytes_unref); g_free(r);
}
static TioDeck *resolve(Request *r, GObject **owner)
{
    g_autoptr(GObject) page = g_weak_ref_get(&r->page);
    *owner = g_weak_ref_get(&r->deck);
    if (!page || !*owner || !tio_quick_request_current(*owner, r->cancel) ||
        !gtk_widget_get_visible(GTK_WIDGET(*owner))) return NULL;
    TioDeck *d = g_object_get_data(*owner, "tio-deck");
    return d && d->config ? d : NULL;
}
static void io_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; Request *r = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GBytes) bytes = NULL;
    gboolean ok = r->exporting ? tio_quick_preset_write_finish(result, &error) :
        (bytes = tio_quick_preset_read_finish(result, &error)) != NULL;
    g_autoptr(GObject) owner = NULL;
    TioDeck *d = resolve(r, &owner);
    if (d) {
        if (ok && !r->exporting) {
            gsize size; const char *json = g_bytes_get_data(bytes, &size);
            GPtrArray *parsed = NULL;
            ok = tio_quick_groups_decode(&parsed, json, size, &error);
            if (ok) {
                GPtrArray *old = d->config->quick_groups; d->config->quick_groups = parsed;
                ok = tio_deck_commit(d, old);
            }
        }
        if (error) tio_deck_status(d, error->message);
        else if (ok) tio_deck_status(d, tio_deck_tr(d, r->exporting ? "Command groups exported" : "Command groups imported"));
        tio_quick_request_cancel(owner);
    }
    release(r);
}
static void file_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Request *r = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = r->exporting ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error) :
        gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    g_autoptr(GObject) owner = NULL;
    TioDeck *d = resolve(r, &owner);
    if (!d || !file) { if (d) tio_quick_request_cancel(owner); release(r); return; }
    if (r->exporting) tio_quick_preset_write_bounded(file, r->bytes, TIO_QUICK_JSON_MAX, r->cancel, io_done, r);
    else tio_quick_preset_read_bounded(file, TIO_QUICK_JSON_MAX, r->cancel, io_done, r);
}
void tio_deck_file(GtkButton *button, gpointer data)
{
    TioDeck *d = data;
    gboolean exporting = !strcmp(g_object_get_data(G_OBJECT(button), "action"), "export");
    g_autoptr(GError) error = NULL;
    g_autofree gchar *json = exporting ? tio_quick_groups_encode(d->config->quick_groups, &error) : NULL;
    if (exporting && !json) {
        tio_deck_status(d, error ? error->message : tio_deck_tr(d, "Operation failed")); return;
    }
    Request *r = g_new0(Request, 1);
    g_weak_ref_init(&r->deck, d->root); g_weak_ref_init(&r->page, d->page);
    r->cancel = tio_quick_request_begin(G_OBJECT(d->root)); r->exporting = exporting;
    if (json) r->bytes = g_bytes_new(json, strlen(json));
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    GtkRoot *root = gtk_widget_get_root(d->root);
    GtkWindow *window = GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : NULL;
    if (exporting) {
        gtk_file_dialog_set_initial_name(dialog, "command-groups.json");
        gtk_file_dialog_save(dialog, window, r->cancel, file_done, r);
    } else gtk_file_dialog_open(dialog, window, r->cancel, file_done, r);
}
