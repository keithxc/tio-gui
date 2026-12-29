/* SPDX-License-Identifier: GPL-3.0-only */
#include "win_wave.h"
#include "serial_composer.h"
#include "windows_console_runtime.h"
#include "windows_console_session.h"
#include "win_bench.h"

static TioComposerReady composer_probe(gpointer user)
{
    Tab *tab = user;
    if (!tab->connected || tab->closing || tab->stopping) return TIO_COMPOSER_DISCONNECTED;
    if (win_bench_transfer_busy(tab) || tio_sequence_runner_active(tab->sequence_runner) || tab->quick_send_timer ||
        !tio_native_send_ready(tab->serial))
        return TIO_COMPOSER_BUSY;
    return TIO_COMPOSER_READY;
}
static gboolean composer_send(GBytes *bytes, guint64 token, gpointer user, GError **error)
{
    (void)token; Tab *tab = user;
    if (composer_probe(tab) != TIO_COMPOSER_READY) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Stop the current send before starting another"));
        return FALSE;
    }
    return tio_native_send_exclusive(tab->serial, bytes, error);
}
static void composer_history(const char *value, gpointer user)
{ Tab *tab = user; tio_settings_push_history(&tab->app->settings, value); }
static GPtrArray *composer_items(gpointer user)
{ Tab *tab = user; return tab->app->settings.history; }
/* Rebuild from the current shared history on every open; buttons own copies. */
static void history_pick(GtkButton *button, gpointer data)
{
    Tab *tab = data;
    if (tab->closing) return;
    tio_composer_history_load(tab->page, g_object_get_data(G_OBJECT(button), "history-text"));
    GtkWidget *pop = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
}
static void history_open(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)spec; Tab *tab = data;
    if (tab->closing || !gtk_widget_get_visible(GTK_WIDGET(object))) return;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    tio_ui_margins(box, 6);
    GPtrArray *items = tab->app->settings.history;
    if (!items || !items->len) {
        GtkWidget *empty = gtk_label_new(_("No send history"));
        gtk_widget_add_css_class(empty, "dim-label");
        tio_ui_margins(empty, 8);
        append(box, empty);
    }
    for (guint i = items ? items->len : 0; i > 0; --i) {
        const char *value = g_ptr_array_index(items, i - 1);
        GtkWidget *button = gtk_button_new();
        gtk_widget_add_css_class(button, "flat");
        gtk_widget_add_css_class(button, "menu-item");
        GtkWidget *label = gtk_label_new(value);
        tio_ui_wrap_label(GTK_LABEL(label), 44);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_button_set_child(GTK_BUTTON(button), label);
        g_object_set_data_full(G_OBJECT(button), "history-text", g_strdup(value), g_free);
        g_signal_connect(button, "clicked", G_CALLBACK(history_pick), tab);
        append(box, button);
    }
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), 260);
    gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(scroll), 440);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 320);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
    gtk_popover_set_child(GTK_POPOVER(object), scroll);
}
static void history_attach(Tab *tab, GtkMenuButton *history)
{
    if (!history) return;
    GtkWidget *pop = gtk_popover_new();
    gtk_menu_button_set_popover(history, pop);
    g_signal_connect(pop, "notify::visible", G_CALLBACK(history_open), tab);
}
void win_wave_attach(Tab *tab, GtkMenuButton *history)
{
    TioComposerBackend backend = {.probe=composer_probe, .send=composer_send,
        .history=composer_history, .history_items=composer_items,
        .translate=windows_console_native_translate, .user=tab,
        .timed_interval_ms=&tab->config.timed_interval_ms, .timed_count=&tab->config.timed_count};
    tio_composer_attach(tab->page, tab->workspace.root, tab->send, tab->ending, tab->send_button, &backend);
    history_attach(tab, history);
}
gboolean win_wave_busy(Tab *tab)
{ return win_bench_transfer_busy(tab) || tab->quick_send_timer || tio_composer_active(tab->page) || tio_sequence_runner_active(tab->sequence_runner); }
void win_wave_stop(Tab *tab)
{
    g_clear_handle_id(&tab->quick_send_timer, g_source_remove);
    tio_composer_disconnected(tab->page);
    g_clear_pointer(&tab->sequence_runner, tio_sequence_runner_free);
    tab->sequence_paused = FALSE;
}
void win_wave_received(Tab *tab, const guint8 *bytes, gsize length, gint64 arrival_us)
{
    tio_sequence_runner_feed_at(tab->sequence_runner, bytes, length, arrival_us);
}
static gboolean sequence_connected(Tab *tab)
{ return tab->connected && !tab->closing && !tab->stopping && !win_bench_transfer_busy(tab) && !tab->quick_send_timer && !tio_composer_active(tab->page); }
static gboolean sequence_composer_active(Tab *tab) { return win_bench_transfer_busy(tab) || tio_composer_active(tab->page); }
static gboolean sequence_save(Tab *tab, GError **error)
{ return windows_console_save(tab->app, error); }
static TioSequenceSendResult sequence_send(TioSequenceOperation operation, const GByteArray *payload, gpointer data)
{
    Tab *tab = data;
    if (!sequence_connected(tab)) return TIO_SEQUENCE_ERROR;
    if (!tio_native_send_ready(tab->serial)) return TIO_SEQUENCE_WAIT;
    if (operation == TIO_SEQUENCE_PROBE) return TIO_SEQUENCE_ACCEPT;
    if (operation != TIO_SEQUENCE_WRITE || !payload) return TIO_SEQUENCE_ERROR;
    if (!payload->len) return TIO_SEQUENCE_ACCEPT;
    g_autoptr(GBytes) bytes = g_bytes_new(payload->data, payload->len);
    return tio_native_send_exclusive(tab->serial, bytes, NULL) ? TIO_SEQUENCE_ACCEPT : TIO_SEQUENCE_ERROR;
}
#define TIO_SEQUENCE_UI_NO_ANALYZER
#include "sequence_ui.h"
void win_wave_sequences(GtkButton *button, gpointer data)
{ on_sequences_clicked(button, data); }
