/* SPDX-License-Identifier: GPL-3.0-only */
#include "win_bench.h"
#include "win_bench_xmodem.h"
#include "win_wave.h"
#include "windows_console_session.h"
#include "serial_composer.h"
#include "session_request.h"

typedef struct {
    GWeakRef page;
    GtkWindow *window;
    GtkDropDown *mode, *direction;
    GtkEntry *expected;
    GtkLabel *progress;
    GtkWidget *choose, *cancel;
    WinXmodem *job;
    guint64 generation;
    gint64 started;
    gboolean picker, hidden, stopping, cancelling;
} Transfer;
static Transfer *get(Tab *tab) { return g_object_get_data(G_OBJECT(tab->page), "win-xmodem"); }
static Tab *resolve(Transfer *state)
{
    g_autoptr(GtkWidget) page = g_weak_ref_get(&state->page);
    return page ? g_object_get_data(G_OBJECT(page), "tab") : NULL;
}
static void destroy_window(Transfer *state)
{
    if (!state->window) return;
    gtk_window_destroy(state->window); g_clear_object(&state->window);
    state->mode = state->direction = NULL; state->expected = NULL;
    state->progress = NULL; state->choose = state->cancel = NULL;
}
static void free_state(gpointer data)
{
    Transfer *state = data;
    if (state->job) { win_xmodem_abort(state->job); win_xmodem_unref(state->job); }
    destroy_window(state); g_weak_ref_clear(&state->page); g_free(state);
}
static void sensitivity(Transfer *state)
{
    if (!state->window) return;
    gboolean busy = state->job || state->picker;
    gtk_widget_set_sensitive(state->choose, !busy);
    gtk_widget_set_sensitive(GTK_WIDGET(state->direction), !busy);
    gtk_widget_set_sensitive(GTK_WIDGET(state->mode), !busy);
    gtk_widget_set_sensitive(GTK_WIDGET(state->expected), !busy);
    gtk_widget_set_sensitive(state->cancel, state->job && !state->cancelling);
}
static void cancel_transfer(GtkButton *button, gpointer data)
{
    (void)button; Transfer *state = data;
    if (state->job) {
        state->cancelling = TRUE;
        win_xmodem_cancel(state->job);
        gtk_label_set_text(state->progress, _("Cancelling transfer…"));
        sensitivity(state);
    }
}
static gboolean close_transfer(GtkWindow *window, gpointer data)
{
    Transfer *state = data;
    if (state->job || state->picker) {
        cancel_transfer(NULL, state); state->hidden = TRUE;
        gtk_widget_set_visible(GTK_WIDGET(window), FALSE); return TRUE;
    }
    destroy_window(state); return TRUE;
}
static gboolean options(Transfer *state, TioXmodemOptions *result)
{
    const TioXmodemMode modes[] = {TIO_XMODEM_CHECKSUM, TIO_XMODEM_CRC, TIO_XMODEM_1K};
    *result = (TioXmodemOptions){.mode=modes[MIN(choice(state->mode), 2)],
        .receive=choice(state->direction) == 1, .timeout_ms=3000, .max_retries=10, .max_bytes=64 * 1024 * 1024};
    const char *size = entry(state->expected);
    if (result->receive && *size) {
        if (!g_ascii_isdigit(*size)) return FALSE;
        errno = 0; char *end = NULL; guint64 value = g_ascii_strtoull(size, &end, 10);
        if (errno || !end || *end || value > result->max_bytes) return FALSE;
        result->known_receive_size = TRUE; result->receive_size = value;
    }
    return TRUE;
}
static void chosen(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(TioSessionRequest) request = data;
    /* The picker stores its direction on itself; controls may have closed. */
    gboolean receive = GPOINTER_TO_INT(g_object_get_data(source, "receive"));
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = receive ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error) :
        gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    Tab *tab = g_object_get_data(G_OBJECT(request->page), "tab");
    if (!tab) return;
    Transfer *state = get(tab); if (!state) return;
    state->picker = FALSE;
    if (!state->window) return;
    sensitivity(state);
    if (state->hidden || tab->closing || tab->app->closing || tab->stopping ||
        request->generation != tab->connection_generation) {
        if (state->hidden && !state->job) destroy_window(state);
        return;
    }
    if (!file) {
        if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
            !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) gtk_label_set_text(state->progress, error->message);
        return;
    }
    if (!tab->connected || win_wave_busy(tab) || !tio_native_send_ready(tab->serial)) {
        gtk_label_set_text(state->progress, _("Connect and stop all other sends before transferring")); return;
    }
    TioXmodemOptions config;
    if (!options(state, &config)) { gtk_label_set_text(state->progress, _("Expected size must be 0–67108864 bytes, or empty")); return; }
    g_autofree gchar *path = g_file_get_path(file);
    if (!path) { gtk_label_set_text(state->progress, _("Choose a local file")); return; }
    /* Allow a complete packet plus response time at the selected baud. */
    guint64 baud = MAX((guint64)1, g_ascii_strtoull(entry(tab->baud), NULL, 10));
    guint64 octets = config.mode == TIO_XMODEM_1K ? 1029 : 133;
    guint64 wire_ms = (octets * 12000 + baud - 1) / baud;
    guint64 delay_ms = octets * ((guint64)tab->config.output_delay + tab->config.output_line_delay);
    config.timeout_ms = (uint32_t)MIN((guint64)60000, 3000 + wire_ms + delay_ms);
    state->generation = tab->connection_generation; state->started = g_get_monotonic_time();
    state->stopping = state->cancelling = FALSE; state->job = win_xmodem_new(path, &config);
    gtk_label_set_text(state->progress, _("Preparing XMODEM file…")); sensitivity(state);
    tio_composer_refresh(tab->page);
}
static void choose_file(GtkButton *button, gpointer data)
{
    (void)button; Transfer *state = data; Tab *tab = resolve(state);
    if (!tab || tab->closing || tab->app->closing || state->job || state->picker) return;
    if (!tab->connected || win_wave_busy(tab) || !tio_native_send_ready(tab->serial)) {
        gtk_label_set_text(state->progress, _("Connect and stop all other sends before transferring")); return;
    }
    if (choice(tab->bits) != 3 || choice(tab->flow) == 2) {
        gtk_label_set_text(state->progress, _("XMODEM requires 8 data bits and hardware or no flow control"));
        return;
    }
    TioXmodemOptions config;
    if (!options(state, &config)) { gtk_label_set_text(state->progress, _("Expected size must be 0–67108864 bytes, or empty")); return; }
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, config.receive ? _("Receive XMODEM — choose a new file") : _("Send XMODEM file"));
    g_object_set_data(G_OBJECT(dialog), "receive", GINT_TO_POINTER(config.receive));
    state->picker = TRUE; sensitivity(state);
    TioSessionRequest *request = tio_session_request_new(tab->page, tab->connection_generation);
    if (config.receive) {
        gtk_file_dialog_set_initial_name(dialog, "received.bin");
        gtk_file_dialog_save(dialog, state->window, tab->dialogs, chosen, request);
    } else gtk_file_dialog_open(dialog, state->window, tab->dialogs, chosen, request);
    g_object_unref(dialog);
}
static GtkWidget *caption(const char *value)
{
    GtkWidget *label = gtk_label_new(value); gtk_label_set_xalign(GTK_LABEL(label), 0);
    tio_adaptive_label_configure(GTK_LABEL(label)); return label;
}
void win_bench_transfer_open(Tab *tab)
{
    Transfer *state = get(tab);
    if (!state) {
        state = g_new0(Transfer, 1); g_weak_ref_init(&state->page, tab->page);
        g_object_set_data_full(G_OBJECT(tab->page), "win-xmodem", state, free_state);
    }
    if (state->window) { state->hidden = FALSE; gtk_window_present(state->window); return; }
    state->window = GTK_WINDOW(g_object_ref_sink(gtk_window_new())); state->hidden = FALSE;
    gtk_window_set_title(state->window, _("XMODEM file transfer"));
    gtk_window_set_default_size(state->window, 500, 280);
    gtk_window_set_transient_for(state->window, tab->app->window);
    /* The page owns this window; shutdown destroys it before freeing the tab. */
    g_signal_connect(state->window, "close-request", G_CALLBACK(close_transfer), state);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8); tio_ui_margins(root, 12);
    gtk_window_set_child(state->window, root);
    const char *directions[] = {_("Send file"), _("Receive file"), NULL};
    const char *modes[] = {"XMODEM-128 checksum", "XMODEM-128 CRC", "XMODEM-1K CRC", NULL};
    GtkWidget *bar = tio_adaptive_bar_new(6); append(root, bar);
    state->direction = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(directions));
    state->mode = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(modes)); gtk_drop_down_set_selected(state->mode, 1);
    tio_adaptive_dropdown_configure(state->direction, FALSE); tio_adaptive_dropdown_configure(state->mode, FALSE);
    tio_adaptive_bar_append(bar, GTK_WIDGET(state->direction), 90); tio_adaptive_bar_append(bar, GTK_WIDGET(state->mode), 80);
    append(root, caption(_("Receive size (optional, bytes)")));
    state->expected = GTK_ENTRY(gtk_entry_new()); gtk_entry_set_input_purpose(state->expected, GTK_INPUT_PURPOSE_DIGITS);
    gtk_entry_set_max_length(state->expected, 8); append(root, GTK_WIDGET(state->expected));
    append(root, caption(_("Up to 64 MiB. Receive creates a new file. Empty size preserves trailing SUB bytes; only supply a size agreed with the sender.")));
    /* All progress chrome stays inside this tool's folded disclosure. */
    GtkWidget *expander = gtk_expander_new(_("Transfer progress")); gtk_expander_set_expanded(GTK_EXPANDER(expander), TRUE);
    state->progress = GTK_LABEL(caption(_("Ready"))); gtk_expander_set_child(GTK_EXPANDER(expander), GTK_WIDGET(state->progress)); append(root, expander);
    GtkWidget *actions = tio_adaptive_bar_new(6);
    gtk_widget_set_margin_top(actions, 6);
    append(root, actions);
    state->choose = gtk_button_new_with_label(_("Choose file and start…"));
    gtk_widget_add_css_class(state->choose, "suggested-action");
    state->cancel = gtk_button_new_with_label(_("Cancel transfer"));
    tio_adaptive_bar_append(actions, state->choose, 90); tio_adaptive_bar_append(actions, state->cancel, 80);
    g_signal_connect(state->choose, "clicked", G_CALLBACK(choose_file), state);
    g_signal_connect(state->cancel, "clicked", G_CALLBACK(cancel_transfer), state);
    sensitivity(state); tio_adaptive_window_clamp_min(state->window); gtk_window_present(state->window);
}
gboolean win_bench_transfer_busy(Tab *tab)
{ Transfer *state = get(tab); return state && state->job; }
void win_bench_transfer_event(Tab *tab, const TioNativeEvent *event)
{
    Transfer *state = get(tab); if (!state || !state->job) return;
    if (state->generation != tab->connection_generation || tab->closing || tab->stopping ||
        (event->kind == TIO_NATIVE_STATUS && !event->connected) || event->kind == TIO_NATIVE_DONE) {
        state->stopping = TRUE; win_xmodem_abort(state->job); return;
    }
    if (event->kind == TIO_NATIVE_RX && event->arrival_us >= state->started)
        win_xmodem_rx(state->job, event->bytes, event->arrival_us);
    else if (event->kind == TIO_NATIVE_TX) win_xmodem_confirm(state->job, g_bytes_get_size(event->bytes));
}
void win_bench_transfer_tick(Tab *tab)
{
    Transfer *state = get(tab); if (!state || !state->job) return;
    if (tab->closing || tab->stopping || !tab->connected || state->generation != tab->connection_generation) {
        state->stopping = TRUE; win_xmodem_abort(state->job);
    }
    guint64 bytes, blocks; gboolean success; g_autofree gchar *message = NULL;
    gboolean done = win_xmodem_snapshot(state->job, &bytes, &blocks, &success, &message);
    if (!done && !state->stopping && tio_native_send_ready(tab->serial)) {
        g_autoptr(GBytes) output = win_xmodem_output(state->job);
        if (output) {
            g_autoptr(GError) error = NULL;
            if (tio_native_send_exclusive(tab->serial, output, &error)) win_xmodem_submitted(state->job);
            else if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_BUSY)) {
                state->stopping = TRUE; win_xmodem_abort(state->job);
            }
        }
    }
    if (!done) {
        g_autofree gchar *value = g_strdup_printf(_("XMODEM: %" G_GUINT64_FORMAT " bytes, %" G_GUINT64_FORMAT " blocks"), bytes, blocks);
        if (state->progress) tio_ui_set_label_if_changed(state->progress,
            state->cancelling ? _("Cancelling transfer…") : value);
        return;
    }
    /* Keep the channel exclusive while an already submitted write drains.
     * A protocol cancel or a file error does not disconnect the serial port. */
    if (!state->stopping && tab->connected && state->generation == tab->connection_generation &&
        !tio_native_idle(tab->serial)) return;
    win_xmodem_unref(state->job); state->job = NULL;
    if (state->progress) gtk_label_set_text(state->progress, message ? message : _("XMODEM stopped"));
    set_status(tab, message ? message : _("XMODEM stopped")); sensitivity(state);
    tio_composer_refresh(tab->page);
    if (state->hidden) destroy_window(state);
}
void win_bench_transfer_stop(Tab *tab)
{
    Transfer *state = get(tab);
    if (state && state->job) { state->stopping = TRUE; win_xmodem_abort(state->job); }
}
void win_bench_transfer_shutdown(Tab *tab)
{ g_object_set_data(G_OBJECT(tab->page), "win-xmodem", NULL); }
