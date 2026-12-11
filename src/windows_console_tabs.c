/* SPDX-License-Identifier: GPL-3.0-only */
#include "windows_console_private.h"
#include "windows_console_runtime.h"
#include "windows_console_session.h"
#include "windows_console_input.h"
#include "windows_console_tabs.h"

static GtkWidget *button(GtkWidget *box, const char *label, GCallback callback, gpointer data)
{
    GtkWidget *b = gtk_button_new_with_label(label); append(box, b);
    g_signal_connect(b, "clicked", callback, data); return b;
}
static GtkEntry *field(GtkWidget *box, const char *label, const char *value, int width)
{
    if (label) append(box, tio_ui_label(label));
    GtkEntry *e = GTK_ENTRY(gtk_entry_new()); text(e, value);
    gtk_editable_set_width_chars(GTK_EDITABLE(e), width); append(box, GTK_WIDGET(e)); return e;
}
static GtkCheckButton *check(GtkWidget *box, const char *label, gboolean active)
{
    GtkCheckButton *b = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(label));
    gtk_check_button_set_active(b, active); append(box, GTK_WIDGET(b)); return b;
}
static GtkDropDown *dropdown(GtkWidget *box, const char *label, const char *const *items, guint selected)
{
    if (label) append(box, tio_ui_label(label));
    GtkDropDown *d = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(items));
    gtk_drop_down_set_selected(d, selected); append(box, GTK_WIDGET(d)); return d;
}
void windows_console_tab_free(Tab *tab)
{
    tab->closing = TRUE; g_object_set_data(G_OBJECT(tab->page), "tab", NULL);
    g_signal_handlers_disconnect_by_data(tab->follow, tab);
    if (tab->timer) g_source_remove(tab->timer);
    g_clear_handle_id(&tab->search_refresh, g_source_remove);
    g_clear_pointer(&tab->search_query_key, g_free);
    windows_console_stop_tab(tab); gtk_window_destroy(tab->quick_window); g_clear_object(&tab->follow); tio_highlighter_free(tab->highlighter); tio_session_config_clear(&tab->config); g_free(tab);
}
static void remove_tab_finished(Tab *tab)
{
    App *app = tab->app; GtkWidget *page = tab->page; int index = gtk_notebook_page_num(app->notebook, page);
    g_ptr_array_remove(app->tabs, tab); windows_console_tab_free(tab); gtk_notebook_remove_page(app->notebook, index);
    if (!app->tabs->len) windows_console_new_tab(app, &app->settings.defaults);
}
static void close_log_error_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) page = data;
    int response = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL);
    g_object_set_data(G_OBJECT(page), "close-log-error-pending", NULL);
    if (response >= 0) g_object_set_data(G_OBJECT(page), "log-error-acknowledged", GINT_TO_POINTER(1));
}
static gboolean close_after_log(gpointer data)
{
    GtkWidget *page = data; Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    /* App shutdown takes over waiting, including an already visible error. */
    if (!tab || tab->app->closing) return G_SOURCE_REMOVE;
    if (tab->log_closing) return G_SOURCE_CONTINUE;
    if (tab->log_error && !g_object_get_data(G_OBJECT(page), "log-error-acknowledged")) {
        if (!g_object_get_data(G_OBJECT(page), "close-log-error-pending")) {
            g_object_set_data(G_OBJECT(page), "close-log-error-pending", GINT_TO_POINTER(1));
            GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", _("Could not finish writing the log"));
            const char *buttons[] = {_("Close"), NULL};
            gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
            gtk_alert_dialog_choose(dialog, tab->app->window, NULL, close_log_error_done, g_object_ref(page)); g_object_unref(dialog);
        }
        return G_SOURCE_CONTINUE;
    }
    remove_tab_finished(tab); return G_SOURCE_REMOVE;
}
static void remove_tab(Tab *tab)
{
    if (tab->closing || tab->app->closing) return;
    tab->closing = TRUE;
    windows_console_stop_tab(tab);
    gtk_widget_set_sensitive(tab->page, FALSE);
    if (close_after_log(tab->page) == G_SOURCE_CONTINUE)
        g_timeout_add_full(G_PRIORITY_DEFAULT, 30, close_after_log, g_object_ref(tab->page), g_object_unref);
}
static void close_tab_done(GObject *source, GAsyncResult *result, gpointer data)
{
    GtkWidget *page = data; Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    g_object_set_data(G_OBJECT(page), "close-confirm-pending", NULL);
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1 && tab && !tab->closing && !tab->app->closing) remove_tab(tab);
    g_object_unref(page);
}
static void close_tab_clicked(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    if (tab->closing || tab->app->closing || g_object_get_data(G_OBJECT(tab->page), "close-confirm-pending")) return;
    if (!tab->serial) { remove_tab(tab); return; }
    g_object_set_data(G_OBJECT(tab->page), "close-confirm-pending", GINT_TO_POINTER(1));
    GtkAlertDialog *dialog = gtk_alert_dialog_new(_("Disconnect and close this session?"));
    const char *buttons[] = {_("Cancel"), _("Disconnect and close"), NULL};
    gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_choose(dialog, tab->app->window, NULL, close_tab_done, g_object_ref(tab->page)); g_object_unref(dialog);
}
static void baud_selected(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)object; (void)pspec; Tab *tab = data; if (tab->app->translating) return; guint index = choice(tab->connection.baud);
    gtk_widget_set_visible(GTK_WIDGET(tab->baud), index == TIO_UI_CUSTOM_BAUD);
    if (index < TIO_UI_CUSTOM_BAUD) text(tab->baud, tio_ui_baud_rates[index]);
}
static void manual_device_done(GtkEventControllerFocus *focus, gpointer data)
{
    (void)focus; Tab *tab = data; if (!tab->serial) windows_console_refresh_clicked(NULL, tab);
}
static void quick_edit_save(GtkButton *button_, gpointer data)
{
    (void)button_; Tab *tab = data;
    for (guint i = 0; i < 4; i++) {
        replace(&tab->config.quick_payloads[i], entry(tab->quick_text[i]));
        tab->config.quick_modes[i] = choice(tab->quick_mode[i]);
        replace(&tab->config.quick_labels[i], entry(tab->quick_label[i]));
        gtk_button_set_label(tab->quick.buttons[i], tab->config.quick_labels[i]);
        tab->config.quick_endings[i] = choice(tab->quick_ending[i]);
    }
    g_autoptr(GError) error = NULL;
    if (!windows_console_save(tab->app, &error)) { set_status(tab, error->message); return; }
    gtk_widget_set_visible(GTK_WIDGET(tab->quick_window), FALSE);
}
static void quick_edit(GtkButton *button_, gpointer data)
{
    (void)button_; Tab *tab = data;
    for (guint i = 0; i < 4; i++) {
        text(tab->quick_text[i], tab->config.quick_payloads[i]);
        gtk_drop_down_set_selected(tab->quick_mode[i], tab->config.quick_modes[i]);
        text(tab->quick_label[i], tab->config.quick_labels[i]);
        gtk_drop_down_set_selected(tab->quick_ending[i], tab->config.quick_endings[i]);
    }
    gtk_window_present(tab->quick_window);
}
static void follow_changed(GtkCheckButton *button_, gpointer data)
{
    Tab *tab = data; gtk_widget_set_visible(tab->bottom_button, !checked(button_));
    if (checked(button_)) windows_console_follow_bottom(tab);
}
static void back_to_bottom(GtkButton *button_, gpointer data)
{
    (void)button_; Tab *tab = data; gtk_check_button_set_active(tab->follow, TRUE); windows_console_follow_bottom(tab);
}
void windows_console_new_tab(App *app, const TioSessionConfig *config)
{
    if (app->closing) return;
    Tab *tab = g_new0(Tab, 1); tab->app = app;
    tio_session_config_init(&tab->config); tio_session_config_copy(&tab->config, config);
    g_ptr_array_add(app->tabs, tab);
    tab->workspace = tio_workspace_ui_new(); GtkWidget *root = tab->workspace.root; tab->page = root;
    g_object_set_data(G_OBJECT(root), "tab", tab);
    tab->connection = tio_connection_ui_new(tab->workspace.toolbar);
    tab->ports = tab->connection.device; g_object_set_data(G_OBJECT(tab->ports), "user-content", GINT_TO_POINTER(1)); tab->baud = tab->connection.custom_baud;
    tab->controls = GTK_WIDGET(tab->ports); tab->connect = tab->connection.connect;
    text(tab->baud, config->baud);
    guint rate = TIO_UI_CUSTOM_BAUD;
    for (guint i = 0; i < TIO_UI_CUSTOM_BAUD; i++) if (!g_strcmp0(config->baud, tio_ui_baud_rates[i])) rate = i;
    gtk_drop_down_set_selected(tab->connection.baud, rate);
    gtk_widget_set_visible(GTK_WIDGET(tab->baud), rate == TIO_UI_CUSTOM_BAUD);
    g_signal_connect(tab->connection.baud, "notify::selected", G_CALLBACK(baud_selected), tab);
    g_signal_connect(tab->ports, "notify::selected", G_CALLBACK(windows_console_port_selected), tab);
    g_signal_connect(tab->connection.refresh, "clicked", G_CALLBACK(windows_console_refresh_clicked), tab);
    g_signal_connect(tab->connect, "clicked", G_CALLBACK(windows_console_connect_clicked), tab);
    GtkWidget *options = tab->workspace.options;
    tab->logging = check(options, _("Log session"), config->logging);
    GtkWidget *exp = gtk_expander_new(_("Connection and logging")); append(options, exp);
    gtk_widget_set_valign(exp, GTK_ALIGN_CENTER);
    g_object_bind_property(exp, "expanded", tab->workspace.advanced, "visible", G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
    tab->advanced = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6); gtk_widget_add_css_class(tab->advanced, "settings-card");
    append(tab->workspace.advanced, tio_ui_advanced_scroll(tab->advanced));
    GtkWidget *profiles_menu = gtk_menu_button_new(); gtk_menu_button_set_label(GTK_MENU_BUTTON(profiles_menu), _("Profiles"));
    tio_ui_message(profiles_menu, "i18n-label", "Profiles"); append(tab->advanced, profiles_menu);
    GtkWidget *profiles_pop = gtk_popover_new(); GtkWidget *profiles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6); tio_ui_margins(profiles, 8);
    gtk_popover_set_child(GTK_POPOVER(profiles_pop), profiles); gtk_menu_button_set_popover(GTK_MENU_BUTTON(profiles_menu), profiles_pop);
    tab->profile = field(profiles, "Profile", "", 24);
    button(profiles, _("Save"), G_CALLBACK(windows_console_profile_save), tab); button(profiles, _("Open in new tab"), G_CALLBACK(windows_console_profile_load), tab);
    GtkWidget *manual = row(); append(tab->advanced, manual);
    tab->device = field(manual, "Device", config->device, 18); gtk_widget_set_hexpand(GTK_WIDGET(tab->device), TRUE);
    GtkWidget *framing = row(); append(tab->advanced, framing);
    const char *bits[] = {"5", "6", "7", "8", NULL}, *stops[] = {"1", "2", NULL};
    const char *parity[] = {_("None"), _("Odd"), _("Even"), NULL}, *flow[] = {_("None"), "RTS/CTS", "XON/XOFF", NULL};
    tab->bits = dropdown(framing, "Data bits", bits, (guint)CLAMP(atoi(config->data_bits) - 5, 0, 3));
    tab->stops = dropdown(framing, "Stop bits", stops, g_str_equal(config->stop_bits, "2"));
    framing = row(); append(tab->advanced, framing);
    tab->parity = dropdown(framing, "Parity", parity, g_str_equal(config->parity, "odd") ? 1 : g_str_equal(config->parity, "even") ? 2 : 0);
    tab->flow = dropdown(framing, "Flow", flow, g_str_equal(config->flow, "hard") ? 1 : g_str_equal(config->flow, "soft") ? 2 : 0);
    framing = row(); append(tab->advanced, framing);
    tab->echo = check(framing, _("Local echo"), config->local_echo);
    tab->hex_tx = check(framing, _("HEX send"), FALSE);
    GtkWidget *logrow = row(); append(tab->advanced, logrow);
    g_autoptr(GDateTime) now = g_date_time_new_now_local(); g_autofree gchar *stamp = g_date_time_format(now, "%Y%m%d-%H%M%S-%f");
    g_autofree gchar *name = g_strdup_printf("serial-%s.log", stamp);
    g_autofree gchar *default_log = g_build_filename(config->log_directory, name, NULL);
    tab->log_path = field(logrow, "Log filename", *config->log_file ? config->log_file : default_log, 30);
    gtk_widget_set_hexpand(GTK_WIDGET(tab->log_path), TRUE); button(logrow, _("Browse…"), G_CALLBACK(windows_console_log_choose), tab);
    GtkWidget *line_exp = gtk_expander_new(_("Serial lines")); append(tab->advanced, line_exp);
    GtkWidget *line_box = row(); gtk_expander_set_child(GTK_EXPANDER(line_exp), line_box);
    const char *lines[] = {"DTR low", "DTR high", "RTS low", "RTS high", "Break"};
    for (guint i = 0; i < 5; i++) { GtkWidget *b = button(line_box, _(lines[i]), G_CALLBACK(windows_console_line_clicked), tab); tio_ui_message(b, "i18n-label", lines[i]); g_object_set_data(G_OBJECT(b), "line", GUINT_TO_POINTER(i)); }
    tab->reconnect = check(tab->advanced, _("Auto reconnect"), config->reconnect);
    tio_ui_message(GTK_WIDGET(tab->reconnect), "i18n-label", "Auto reconnect");
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->reconnect), _("Retry the same port once per second; pending sends are discarded after disconnect"));
    tab->status_led = tab->connection.status_led;
    tab->status = GTK_LABEL(gtk_label_new(_("Ready"))); gtk_label_set_xalign(tab->status, 0);
    gtk_label_set_ellipsize(tab->status, PANGO_ELLIPSIZE_END); gtk_widget_set_hexpand(GTK_WIDGET(tab->status), TRUE);
    tab->counts = GTK_LABEL(gtk_label_new("")); gtk_label_set_xalign(tab->counts, 1);
    gtk_label_set_ellipsize(tab->counts, PANGO_ELLIPSIZE_NONE); gtk_widget_set_hexpand(GTK_WIDGET(tab->counts), FALSE);
    GtkWidget *labels[] = {GTK_WIDGET(tab->status), GTK_WIDGET(tab->counts)};
    for (guint i = 0; i < 2; i++) { gtk_widget_add_css_class(labels[i], "dim-label"); gtk_widget_add_css_class(labels[i], "session-status"); append(options, labels[i]); }
    button(options, _("Clear"), G_CALLBACK(windows_console_clear_clicked), tab);
    TioSearchUi search = tio_search_ui_new(); tab->search_bar = search.bar;
    tab->search_row = tab->workspace.search; append(tab->search_row, GTK_WIDGET(search.bar));
    g_object_bind_property(search.bar, "search-mode-enabled", tab->search_row, "visible", G_BINDING_SYNC_CREATE);
    tab->search = search.entry; tab->search_case = search.match_case; tab->search_regex = search.regex; tab->search_feedback = search.feedback;
    g_signal_connect(tab->search, "activate", G_CALLBACK(windows_console_search_next), tab);
    g_signal_connect(tab->search, "search-changed", G_CALLBACK(windows_console_search_changed), tab);
    g_signal_connect(search.previous, "clicked", G_CALLBACK(windows_console_search_previous), tab);
    g_signal_connect(search.next, "clicked", G_CALLBACK(windows_console_search_next), tab);
    g_signal_connect(tab->search_case, "toggled", G_CALLBACK(windows_console_search_changed), tab);
    g_signal_connect(tab->search_regex, "toggled", G_CALLBACK(windows_console_search_changed), tab);
    GtkEventController *search_keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(search_keys, GTK_PHASE_CAPTURE);
    g_signal_connect(search_keys, "key-pressed", G_CALLBACK(windows_console_search_key), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->search), search_keys);
    tab->view = GTK_TEXT_VIEW(gtk_text_view_new()); tio_ui_console_text(tab->view);
    windows_console_apply_font(tab);
    tab->highlighter = tio_highlighter_new(gtk_text_view_get_buffer(tab->view));
    g_signal_connect(gtk_text_view_get_buffer(tab->view), "changed", G_CALLBACK(windows_console_serial_search_buffer_changed), tab);
    tab->scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new()); gtk_widget_set_vexpand(GTK_WIDGET(tab->scroll), TRUE);
    gtk_scrolled_window_set_child(tab->scroll, GTK_WIDGET(tab->view));
    GtkWidget *overlay = gtk_overlay_new(); gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(tab->scroll));
    tab->bottom_button = gtk_button_new_with_label(_("Back to bottom ↓"));
    gtk_widget_add_css_class(tab->bottom_button, "scroll-bottom");
    gtk_widget_set_halign(tab->bottom_button, GTK_ALIGN_END); gtk_widget_set_valign(tab->bottom_button, GTK_ALIGN_END);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), tab->bottom_button); gtk_widget_set_visible(tab->bottom_button, FALSE);
    g_signal_connect(tab->bottom_button, "clicked", G_CALLBACK(back_to_bottom), tab);
    tab->follow = GTK_CHECK_BUTTON(g_object_ref_sink(gtk_check_button_new())); gtk_check_button_set_active(tab->follow, TRUE);
    g_signal_connect(tab->follow, "toggled", G_CALLBACK(follow_changed), tab);
    tio_ui_bind_console_scroll(tab->scroll, tab->follow);
    append(tab->workspace.console, tio_ui_console_frame(overlay));
    GtkEventController *keys = gtk_event_controller_key_new(); gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    GtkIMContext *im = gtk_im_multicontext_new(); gtk_im_context_set_client_widget(im, GTK_WIDGET(tab->view));
    gtk_event_controller_key_set_im_context(GTK_EVENT_CONTROLLER_KEY(keys), im);
    g_signal_connect(im, "commit", G_CALLBACK(windows_console_committed), tab);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_object_set_data_full(G_OBJECT(focus), "im-context", g_object_ref(im), g_object_unref);
    g_signal_connect(focus, "enter", G_CALLBACK(windows_console_input_focus_enter), im);
    g_signal_connect(focus, "leave", G_CALLBACK(windows_console_input_focus_leave), im);
    gtk_widget_add_controller(GTK_WIDGET(tab->view), focus);
    g_object_unref(im);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(windows_console_key_pressed), tab); gtk_widget_add_controller(GTK_WIDGET(tab->view), keys);
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_CAPTURE);
    g_signal_connect(scroll, "scroll", G_CALLBACK(windows_console_scroll_console), tab); gtk_widget_add_controller(GTK_WIDGET(tab->scroll), scroll);
    TioSendUi send = tio_send_ui_new(tab->workspace.send, FALSE);
    tab->send = send.entry; tab->ending = send.ending; tab->send_button = send.send;
    g_signal_connect(tab->send, "activate", G_CALLBACK(windows_console_send_clicked), tab);
    g_signal_connect(send.send, "clicked", G_CALLBACK(windows_console_send_clicked), tab);
    guint ending = g_str_equal(config->line_ending, "lf") ? 1 : g_str_equal(config->line_ending, "cr") ? 2 : g_str_equal(config->line_ending, "crlf") ? 3 : 0;
    gtk_drop_down_set_selected(tab->ending, ending);
    tab->quick = tio_quick_ui_new(tab->workspace.quick, FALSE, FALSE); tab->hex_rx = tab->quick.hex;
    gtk_toggle_button_set_active(tab->hex_rx, config->hex_output);
    tab->quick_window = GTK_WINDOW(gtk_window_new()); gtk_window_set_title(tab->quick_window, _("Customize quick buttons"));
    gtk_window_set_transient_for(tab->quick_window, app->window); gtk_window_set_modal(tab->quick_window, TRUE);
    gtk_window_set_hide_on_close(tab->quick_window, TRUE);
    gtk_window_set_default_size(tab->quick_window, 980, 620);
    GtkWidget *quick = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10); tio_ui_margins(quick, 14);
    GtkWidget *quick_scroll = gtk_scrolled_window_new(); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(quick_scroll), quick); gtk_window_set_child(tab->quick_window, quick_scroll);
    GtkWidget *hint = gtk_label_new(_("Payload supports \\r, \\n, \\t, \\e, and \\xNN escapes.")); gtk_widget_add_css_class(hint, "tio-caption"); gtk_label_set_xalign(GTK_LABEL(hint), 0); append(quick, hint);
    GtkWidget *grid = tio_ui_quick_grid_new(FALSE); append(quick, grid);
    for (guint i = 0; i < 4; i++) {
        TioQuickFieldsUi fields = tio_ui_quick_fields_new(GTK_GRID(grid), i, config->quick_labels[i],
            config->quick_payloads[i], config->quick_modes[i], config->quick_endings[i]);
        tab->quick_text[i] = fields.payload; tab->quick_label[i] = fields.label;
        tab->quick_mode[i] = fields.mode; tab->quick_ending[i] = fields.ending;
        GtkButton *b = tab->quick.buttons[i]; g_object_set_data(G_OBJECT(b), "user-content", GINT_TO_POINTER(1)); gtk_button_set_label(b, config->quick_labels[i]);
        g_signal_connect(b, "clicked", G_CALLBACK(windows_console_quick_clicked), tab); g_object_set_data(G_OBJECT(b), "index", GUINT_TO_POINTER(i));
    }
    GtkWidget *editor_actions = row(); gtk_widget_set_halign(editor_actions, GTK_ALIGN_END); append(quick, editor_actions);
    GtkWidget *cancel = gtk_button_new_with_label(_("Cancel")); append(editor_actions, cancel);
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_widget_hide), tab->quick_window);
    gtk_widget_add_css_class(button(editor_actions, _("Save"), G_CALLBACK(quick_edit_save), tab), "suggested-action");
    g_signal_connect(tab->quick.customize, "clicked", G_CALLBACK(quick_edit), tab);
    GtkWidget *label = tio_ui_row(6); tab->title = GTK_LABEL(gtk_label_new(config->device && *config->device ? config->device : _("Serial"))); append(label, GTK_WIDGET(tab->title));
    gtk_label_set_ellipsize(tab->title, PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_width_chars(tab->title, 16); gtk_label_set_max_width_chars(tab->title, 22);
    g_object_set_data(G_OBJECT(tab->title), "user-content", GINT_TO_POINTER(1));
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic"); gtk_button_set_has_frame(GTK_BUTTON(close), FALSE);
    gtk_widget_set_tooltip_text(close, _("Close this session")); append(label, close);
    g_signal_connect(close, "clicked", G_CALLBACK(close_tab_clicked), tab);
    int page = gtk_notebook_append_page(app->notebook, root, label); gtk_notebook_set_current_page(app->notebook, page);
    GtkEventController *workspace_keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(workspace_keys, GTK_PHASE_CAPTURE);
    g_signal_connect(workspace_keys, "key-pressed", G_CALLBACK(windows_console_workspace_key), tab); gtk_widget_add_controller(root, workspace_keys);
    GtkEventController *device_focus = gtk_event_controller_focus_new();
    g_signal_connect(device_focus, "leave", G_CALLBACK(manual_device_done), tab); gtk_widget_add_controller(GTK_WIDGET(tab->device), device_focus);
    g_signal_connect(tab->search_bar, "notify::search-mode-enabled", G_CALLBACK(windows_console_search_mode_changed), tab);
    tab->timer = g_timeout_add(30, windows_console_tick, tab); windows_console_refresh_clicked(NULL, tab);
}
