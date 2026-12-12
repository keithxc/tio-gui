/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_parity_ui.h"
#include "native_console_private.h"
#include "native_composer.h"
#include "native_display.h"
#include "native_instrument.h"
#include "native_deck.h"
#include "command_deck.h"
#include "log_io_ui.h"
#include "log_rotation_controls.h"
#include "serial_tools.h"
#include "ui_vertical_layout.h"
static void rename_tab(GtkGestureClick *gesture, int presses, double x, double y, gpointer data);

static void console_bar_visible(GtkStack *stack, GParamSpec *unused, GtkWidget *bar)
{
    (void)unused;
    GtkWidget *scroll = g_object_get_data(G_OBJECT(bar), "tio-scroll-source");
    gtk_widget_set_visible(bar, gtk_stack_get_visible_child(stack) == scroll);
}

static void console_bar_attach(GtkGrid *grid, Tab *tab, GtkScrolledWindow *scroll)
{
    GtkWidget *bar = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL,
                                       gtk_scrolled_window_get_vadjustment(scroll));
    g_object_bind_property(scroll, "vadjustment", bar, "adjustment", G_BINDING_SYNC_CREATE);
    g_object_set_data_full(G_OBJECT(bar), "tio-scroll-source", g_object_ref(scroll), g_object_unref);
    tio_ui_scroll_gesture(bar, scroll);
    GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(wheel, GTK_PHASE_CAPTURE);
    g_signal_connect(wheel, "scroll", G_CALLBACK(tio_native_console_scroll_console), tab);
    gtk_widget_add_controller(bar, wheel);
    gtk_scrolled_window_set_policy(scroll, GTK_POLICY_NEVER, GTK_POLICY_EXTERNAL);
    gtk_grid_attach(grid, bar, 1, 0, 1, 1);
    g_signal_connect_object(tab->console_stack, "notify::visible-child",
                            G_CALLBACK(console_bar_visible), bar, 0);
    console_bar_visible(tab->console_stack, NULL, bar);
}

void tio_native_console_tab_free(Tab *tab)
{
    tio_log_rotation_controls_shutdown(g_object_get_data(G_OBJECT(tab->page), "log-rotation-controls"));
    tio_command_deck_page_shutdown(tab->page);
    tio_composer_shutdown(tab->page);
    tab->closing = TRUE; g_object_set_data(G_OBJECT(tab->page), "tab", NULL);
    g_signal_handlers_disconnect_by_data(tab->follow, tab);
    if (tab->timer) g_source_remove(tab->timer);
    g_clear_handle_id(&tab->search_refresh, g_source_remove);
    g_clear_pointer(&tab->search_query_key, g_free);
    tio_native_console_stop_tab(tab);
    if (tab->sequence_window) gtk_window_destroy(GTK_WINDOW(tab->sequence_window));
    if (tab->analyzer_window) gtk_window_destroy(GTK_WINDOW(tab->analyzer_window));
    g_clear_handle_id(&tab->capture_timer, g_source_remove);
    g_clear_pointer(&tab->capture, tio_capture_unref);
    g_clear_pointer(&tab->log_model, tio_log_model_free);
    native_display_cleanup(tab);
    g_clear_pointer(&tab->terminal, tio_terminal_free);
    gtk_window_destroy(tab->quick_window); g_clear_object(&tab->follow); tio_highlighter_free(tab->highlighter); tio_session_config_clear(&tab->config); g_free(tab);
}
static void remove_tab_finished(Tab *tab)
{
    App *app = tab->app; GtkWidget *page = tab->page; int index = gtk_notebook_page_num(app->notebook, page);
    g_ptr_array_remove(app->tabs, tab); tio_native_console_tab_free(tab); gtk_notebook_remove_page(app->notebook, index);
    if (!app->tabs->len) tio_native_console_new_tab(app, &app->settings.defaults);
}
static void close_log_error_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) page = data;
    int response = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL);
    g_object_set_data(G_OBJECT(page), "close-log-error-pending", NULL);
    if (response >= 0) g_object_set_data(G_OBJECT(page), "log-error-acknowledged", GINT_TO_POINTER(1));
}
static gboolean close_after_recording(gpointer data)
{
    GtkWidget *page = data; Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    /* App shutdown takes over waiting, including an already visible error. */
    if (!tab || tab->app->closing) return G_SOURCE_REMOVE;
    if (tab->log_closing || (tab->capture && !tio_capture_finished(tab->capture))) return G_SOURCE_CONTINUE;
    if (tab->log_error && !g_object_get_data(G_OBJECT(page), "log-error-acknowledged")) {
        if (!g_object_get_data(G_OBJECT(page), "close-log-error-pending")) {
            g_object_set_data(G_OBJECT(page), "close-log-error-pending", GINT_TO_POINTER(1));
            g_autofree gchar *message = tio_log_error_text(tab->log_dropped, tab->log_io_error);
            GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", message);
            const char *buttons[] = {_("Close"), NULL};
            gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
            gtk_alert_dialog_choose(dialog, tab->app->window, NULL, close_log_error_done, g_object_ref(page)); g_object_unref(dialog);
        }
        return G_SOURCE_CONTINUE;
    }
    remove_tab_finished(tab); return G_SOURCE_REMOVE;
}
void tio_native_console_remove_tab(Tab *tab)
{
    if (tab->closing || tab->app->closing) return;
    tio_command_deck_page_shutdown(tab->page);
    tio_composer_shutdown(tab->page);
    tab->closing = TRUE;
    tio_native_console_stop_tab(tab);
    gtk_widget_set_sensitive(tab->page, FALSE);
    if (close_after_recording(tab->page) == G_SOURCE_CONTINUE) {
        g_timeout_add_full(G_PRIORITY_DEFAULT, 30, close_after_recording, g_object_ref(tab->page), g_object_unref);
    }
}
static void close_tab_done(GObject *source, GAsyncResult *result, gpointer data)
{
    GtkWidget *page = data; Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    g_object_set_data(G_OBJECT(page), "close-confirm-pending", NULL);
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1 && tab && !tab->closing && !tab->app->closing) tio_native_console_remove_tab(tab);
    g_object_unref(page);
}
static void close_tab_clicked(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    if (tab->closing || tab->app->closing || g_object_get_data(G_OBJECT(tab->page), "close-confirm-pending")) return;
    if (!tab->serial) { tio_native_console_remove_tab(tab); return; }
    g_object_set_data(G_OBJECT(tab->page), "close-confirm-pending", GINT_TO_POINTER(1));
    GtkAlertDialog *dialog = gtk_alert_dialog_new(_("Disconnect and close this session?"));
    const char *buttons[] = {_("Cancel"), _("Disconnect and close"), NULL};
    gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_choose(dialog, tab->app->window, NULL, close_tab_done, g_object_ref(tab->page)); g_object_unref(dialog);
}
void tio_native_console_connection_sensitive(Tab *tab, gboolean sensitive)
{
    GtkWidget *widgets[] = {GTK_WIDGET(tab->connection.device), GTK_WIDGET(tab->connection.baud),
        GTK_WIDGET(tab->connection.custom_baud), GTK_WIDGET(tab->connection.refresh),
        GTK_WIDGET(tab->device), GTK_WIDGET(tab->bits), GTK_WIDGET(tab->stops), GTK_WIDGET(tab->parity),
        GTK_WIDGET(tab->flow), GTK_WIDGET(tab->reconnect), GTK_WIDGET(tab->logging), GTK_WIDGET(tab->log_path)};
    for (guint i = 0; i < G_N_ELEMENTS(widgets); i++) gtk_widget_set_sensitive(widgets[i], sensitive);
}
static void baud_selected(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)object; (void)pspec; Tab *tab = data; if (tab->app->translating) return; guint index = tio_native_console_choice(tab->connection.baud);
    gtk_widget_set_visible(GTK_WIDGET(tab->baud), index == TIO_UI_CUSTOM_BAUD);
    if (index < TIO_UI_CUSTOM_BAUD) tio_native_console_text(tab->baud, tio_ui_baud_rates[index]);
}
static gboolean workspace_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data)
{
    (void)controller; (void)code; Tab *tab = data;
    guint lower = gdk_keyval_to_lower(key); gboolean command = (state & GDK_CONTROL_MASK) != 0;
#ifdef __APPLE__
    command |= (state & GDK_META_MASK) != 0;
#endif
    if (command && lower == GDK_KEY_t) { tio_native_console_new_tab(tab->app, &tab->app->settings.defaults); return TRUE; }
    if (command && lower == GDK_KEY_w) { close_tab_clicked(NULL, tab); return TRUE; }
    if (command && (key == GDK_KEY_Page_Up || key == GDK_KEY_Page_Down)) {
        gint count = gtk_notebook_get_n_pages(tab->app->notebook), current = gtk_notebook_get_current_page(tab->app->notebook);
        gtk_notebook_set_current_page(tab->app->notebook, (current + count + (key == GDK_KEY_Page_Up ? -1 : 1)) % count); return TRUE;
    }
    if ((state & GDK_ALT_MASK) && key >= GDK_KEY_1 && key <= GDK_KEY_9) {
        if ((gint)(key-GDK_KEY_1) < gtk_notebook_get_n_pages(tab->app->notebook)) gtk_notebook_set_current_page(tab->app->notebook, key-GDK_KEY_1);
        return TRUE;
    }
    if (key == GDK_KEY_F5) { if (!tab->serial) tio_native_console_connect_clicked(NULL, tab); return TRUE; }
    if (key == GDK_KEY_F6) { tio_native_console_stop_tab(tab); return TRUE; }
    if (command && (state & GDK_SHIFT_MASK) && lower == GDK_KEY_l) { tio_native_console_clear_clicked(NULL, tab); return TRUE; }

    if ((state & GDK_CONTROL_MASK) && (state & GDK_SHIFT_MASK) && (key == GDK_KEY_f || key == GDK_KEY_F)) {
        tio_native_console_show_search(NULL, tab); return TRUE;
    }
    if (key == GDK_KEY_F3) { tio_native_console_show_search(NULL, tab); tio_native_console_serial_search(tab, !(state & GDK_SHIFT_MASK), FALSE); return TRUE; }
    return FALSE;
}
static void manual_device_done(GtkEventControllerFocus *focus, gpointer data)
{
    (void)focus; Tab *tab = data; if (!tab->serial) tio_native_console_refresh_clicked(NULL, tab);
}
static GtkWidget *connection_label(const char *caption, GtkWidget *control)
{
    GtkWidget *label = gtk_label_new(caption);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    tio_ui_wrap_label(GTK_LABEL(label), -1);
    gtk_widget_add_css_class(label, "dim-label");
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), control);
    return label;
}
static GtkWidget *connection_field(GtkWidget *card, const char *caption, GtkWidget *control)
{
    GtkWidget *row = tio_ui_wrap_row(8);
    tio_native_console_append(row, connection_label(caption, control));
    gtk_widget_set_hexpand(control, TRUE);
    tio_native_console_append(row, control);
    tio_native_console_append(card, row);
    return row;
}
void tio_native_console_new_tab(App *app, const TioSessionConfig *config)
{
    if (app->closing) return;
    Tab *tab = g_new0(Tab, 1); tab->app = app; tab->id = ++app->next_id;
    tab->log_model = tio_log_model_new(); tab->display_line_start = TRUE;
    tio_session_config_init(&tab->config); tio_session_config_copy(&tab->config, config);
    g_ptr_array_add(app->tabs, tab);
    tab->workspace = tio_workspace_ui_new(); GtkWidget *root = tab->workspace.root; tab->page = root;
    g_object_set_data(G_OBJECT(root), "tab", tab);
    tab->connection = tio_connection_ui_new(tab->workspace.toolbar);
    tab->ports = tab->connection.device; g_object_set_data(G_OBJECT(tab->ports), "user-content", GINT_TO_POINTER(1)); tab->baud = tab->connection.custom_baud;
    tab->controls = GTK_WIDGET(tab->ports); tab->connect = tab->connection.connect;
    tio_native_console_text(tab->baud, config->baud);
    guint rate = TIO_UI_CUSTOM_BAUD;
    for (guint i = 0; i < TIO_UI_CUSTOM_BAUD; i++) if (!g_strcmp0(config->baud, tio_ui_baud_rates[i])) rate = i;
    gtk_drop_down_set_selected(tab->connection.baud, rate);
    gtk_widget_set_visible(GTK_WIDGET(tab->baud), rate == TIO_UI_CUSTOM_BAUD);
    g_signal_connect(tab->connection.baud, "notify::selected", G_CALLBACK(baud_selected), tab);
    g_signal_connect(tab->ports, "notify::selected", G_CALLBACK(tio_native_console_port_selected), tab);
    g_signal_connect(tab->connection.refresh, "clicked", G_CALLBACK(tio_native_console_refresh_clicked), tab);
    g_signal_connect(tab->connect, "clicked", G_CALLBACK(tio_native_console_connect_clicked), tab);
    GtkWidget *options = tab->workspace.options;
    tab->timestamps = tio_native_console_check(options, _("Timestamps"), config->timestamps);
    tab->logging = tio_native_console_check(options, _("Log session"), config->logging);
    tab->highlight_toggle = tio_native_console_check(options, _("Highlight view"), TRUE);
    g_signal_connect(tab->highlight_toggle, "toggled", G_CALLBACK(tio_native_console_highlight_changed), tab);
    GtkWidget *exp = gtk_expander_new(_("Connection and logging"));
    tio_ui_message(exp, "i18n-label", "Connection and logging");
    tio_native_console_append(options, exp);
    g_object_bind_property(exp, "expanded", tab->workspace.advanced, "visible", G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
    tab->advanced = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6); gtk_widget_add_css_class(tab->advanced, "session-settings");
    tio_native_console_append(tab->workspace.advanced, tio_ui_advanced_scroll(tab->advanced));
    /* Keep the panel structure, with responsive selectors and actions. */
    GtkWidget *heading = tio_ui_wrap_row(8); tio_native_console_append(tab->advanced, heading);
    tab->settings_stack = GTK_STACK(gtk_stack_new());
    /* Keep the terminal stationary when switching Advanced pages during RX. */
    gtk_stack_set_vhomogeneous(tab->settings_stack, TRUE);
    gtk_stack_set_transition_type(tab->settings_stack, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    GtkWidget *switcher = gtk_stack_switcher_new(); gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), tab->settings_stack);
    gtk_widget_add_css_class(switcher, "settings-switcher"); gtk_widget_set_hexpand(switcher, TRUE); gtk_widget_set_halign(switcher, GTK_ALIGN_START);
    GtkLayoutManager *segments = gtk_widget_get_layout_manager(switcher);
    if (GTK_IS_BOX_LAYOUT(segments)) gtk_box_layout_set_homogeneous(GTK_BOX_LAYOUT(segments), FALSE);
    tio_ui_wrap(switcher, 4);
    tio_native_console_append(heading, switcher);
    tab->settings_actions = tio_ui_wrap_row(8); tio_native_console_append(heading, tab->settings_actions);
    tio_native_console_append(tab->advanced, GTK_WIDGET(tab->settings_stack));
    GtkWidget *profiles_menu = gtk_menu_button_new(); gtk_menu_button_set_label(GTK_MENU_BUTTON(profiles_menu), _("Profiles"));
    tio_ui_message(profiles_menu, "i18n-label", "Profiles");
    gtk_widget_set_tooltip_text(profiles_menu, _("Connection profiles"));
    GtkWidget *profiles_pop = gtk_popover_new(); GtkWidget *profiles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6); tio_ui_margins(profiles, 8);
    gtk_widget_set_size_request(profiles, 260, -1);
    gtk_popover_set_child(GTK_POPOVER(profiles_pop), profiles); gtk_menu_button_set_popover(GTK_MENU_BUTTON(profiles_menu), profiles_pop);
    tab->saved_profiles = GTK_DROP_DOWN(gtk_drop_down_new(NULL, NULL)); tio_native_console_append(profiles, GTK_WIDGET(tab->saved_profiles));
    tio_adaptive_dropdown_configure(tab->saved_profiles, FALSE);
    g_object_set_data(G_OBJECT(tab->saved_profiles), "user-content", GINT_TO_POINTER(1));
    tab->profile = tio_native_console_field(profiles, "Profile", "", 24);
    g_signal_connect(tab->saved_profiles, "notify::selected", G_CALLBACK(tio_native_console_profiles_selected), tab);
    tio_native_console_profiles_refresh(tab);
    tio_native_console_append(profiles, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    tio_native_console_button(profiles, _("Save"), G_CALLBACK(tio_native_console_profile_save), tab); tio_native_console_button(profiles, _("Open in new tab"), G_CALLBACK(tio_native_console_profile_load), tab);
    gtk_widget_add_css_class(tio_native_console_button(profiles, _("Delete profile"), G_CALLBACK(tio_native_console_profile_delete), tab), "destructive-action");
    /* Grid measures HfW rows at its minimum column widths even for an
     * unconstrained height request. Wrapping there can make that minimum
     * taller than the height at a wider allocation, violating GtkStack's
     * measurement contract. Sum independent rows' intrinsic heights instead. */
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8); gtk_widget_add_css_class(card, "settings-card");
    GtkStackPage *connection_page = gtk_stack_add_titled(tab->settings_stack, card, "connection", _("Connection"));
    g_object_set_data(G_OBJECT(connection_page), "i18n-title", "Connection");
    tab->device = GTK_ENTRY(gtk_entry_new()); tio_native_console_text(tab->device, config->device);
    connection_field(card, _("Device"), GTK_WIDGET(tab->device));
    const char *bits[] = {"5", "6", "7", "8", NULL}, *stops[] = {"1", "2", NULL};
    guint parity_index = tio_serial_parity_index(config->parity);
    const char *parity[] = {_("None"), _("Odd"), _("Even"), _("Mark (unsupported)"), _("Space (unsupported)"), NULL};
    if (parity_index < 3) parity[3] = NULL;
    const char *flow[] = {_("None"), "RTS/CTS", "XON/XOFF", NULL};
    tab->bits = tio_native_console_dropdown(NULL, NULL, bits, (guint)CLAMP(atoi(config->data_bits) - 5, 0, 3));
    tab->stops = tio_native_console_dropdown(NULL, NULL, stops, g_str_equal(config->stop_bits, "2"));
    tab->parity = tio_native_console_dropdown(NULL, NULL, parity, parity_index);
    const char *parity_sources[] = {"None", "Odd", "Even", "Mark (unsupported)", "Space (unsupported)"};
    for (guint i = 0; i < (parity_index < 3 ? 3u : 5u); ++i) {
        g_autofree char *key = g_strdup_printf("i18n-choice-%u", i);
        tio_ui_message(GTK_WIDGET(tab->parity), key, parity_sources[i]);
    }
    tab->flow = tio_native_console_dropdown(NULL, NULL, flow, g_str_equal(config->flow, "hard") ? 1 : g_str_equal(config->flow, "soft") ? 2 : 0);
    /* Framing reads as one sentence: compact pairs packed from the left. */
    GtkWidget *framing = tio_ui_wrap_row(8); tio_native_console_append(card, framing);
    const char *captions[] = {_("Data bits"), _("Stop bits"), _("Parity"), _("Flow control")};
    GtkWidget *controls[] = {GTK_WIDGET(tab->bits), GTK_WIDGET(tab->stops), GTK_WIDGET(tab->parity), GTK_WIDGET(tab->flow)};
    for (guint i = 0; i < G_N_ELEMENTS(controls); i++) {
        tio_ui_control_pair(framing, connection_label(captions[i], controls[i]), controls[i]);
    }
    GtkWidget *switches = tio_ui_wrap_row(6); tio_native_console_append(card, switches);
    tab->echo = tio_native_console_check(switches, _("Local echo"), config->local_echo);
    tab->hex_tx = tio_native_console_check(switches, _("HEX send"), FALSE);
    g_autoptr(GDateTime) now = g_date_time_new_now_local(); g_autofree gchar *stamp = g_date_time_format(now, "%Y%m%d-%H%M%S-%f");
    g_autofree gchar *name = g_strdup_printf("serial-%s.log", stamp);
    g_autofree gchar *default_log = g_build_filename(config->log_directory, name, NULL);
    tab->log_path = tio_native_console_field(NULL, NULL, *config->log_file ? config->log_file : default_log, 30);
    GtkWidget *logrow = connection_field(card, _("Log filename"), GTK_WIDGET(tab->log_path));
    GtkWidget *browse = tio_native_console_button(logrow, NULL, G_CALLBACK(tio_native_console_log_choose), tab); gtk_button_set_icon_name(GTK_BUTTON(browse), "document-open-symbolic");
    gtk_widget_set_tooltip_text(browse, _("Browse…"));
    tab->reconnect = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Auto reconnect")));
    gtk_check_button_set_active(tab->reconnect, config->reconnect);
    tio_ui_message(GTK_WIDGET(tab->reconnect), "i18n-label", "Auto reconnect");
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->reconnect), _("Retry the same port once per second; pending sends are discarded after disconnect"));
    tio_native_console_tools_controls(tab); tio_native_console_append(tab->settings_actions, profiles_menu);
    tab->status_led = tab->connection.status_led;
    tab->status = GTK_LABEL(gtk_label_new(_("Ready"))); gtk_label_set_xalign(tab->status, 0);
    tio_ui_wrap_label(tab->status, 36); gtk_widget_set_hexpand(GTK_WIDGET(tab->status), TRUE);
    tab->counts = GTK_LABEL(gtk_label_new("")); gtk_label_set_xalign(tab->counts, 1);
    tio_ui_wrap_label(tab->counts, 44); gtk_widget_set_hexpand(GTK_WIDGET(tab->counts), FALSE);
    /* Status details live in the options popover, never in a permanent row. */
    tio_native_console_append(options, GTK_WIDGET(tab->status));
    tio_native_console_append(options, GTK_WIDGET(tab->counts));
    g_signal_connect(tab->workspace.clear, "clicked", G_CALLBACK(tio_native_console_clear_clicked), tab);
    TioSearchUi search = tio_search_ui_new(); tab->search_bar = search.bar;
    tab->search_row = tab->workspace.search; tio_native_console_append(tab->search_row, GTK_WIDGET(search.bar));
    g_object_bind_property(search.bar, "search-mode-enabled", tab->search_row, "visible", G_BINDING_SYNC_CREATE);
    tab->search = search.entry; tab->search_case = search.match_case; tab->search_regex = search.regex; tab->search_feedback = search.feedback;
    g_signal_connect(tab->search, "activate", G_CALLBACK(tio_native_console_search_next), tab);
    g_signal_connect(tab->search, "search-changed", G_CALLBACK(tio_native_console_search_changed), tab);
    g_signal_connect(search.previous, "clicked", G_CALLBACK(tio_native_console_search_previous), tab);
    g_signal_connect(search.next, "clicked", G_CALLBACK(tio_native_console_search_next), tab);
    g_signal_connect(tab->search_case, "toggled", G_CALLBACK(tio_native_console_search_changed), tab);
    g_signal_connect(tab->search_regex, "toggled", G_CALLBACK(tio_native_console_search_changed), tab);
    GtkEventController *search_keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(search_keys, GTK_PHASE_CAPTURE);
    g_signal_connect(search_keys, "key-pressed", G_CALLBACK(tio_native_console_search_key), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->search), search_keys);
    tab->view = GTK_TEXT_VIEW(gtk_text_view_new()); tio_ui_console_text(tab->view);
    tio_native_console_font(GTK_WIDGET(tab->view), app->settings.font_size);
    tab->highlighter = tio_highlighter_new(gtk_text_view_get_buffer(tab->view));
    tio_highlighter_rules(tab->highlighter, app->settings.highlight_rules, NULL);
    g_signal_connect(gtk_text_view_get_buffer(tab->view), "notify::has-selection", G_CALLBACK(tio_native_console_selection_changed), tab);
    g_signal_connect(gtk_text_view_get_buffer(tab->view), "changed", G_CALLBACK(tio_native_console_serial_search_buffer_changed), tab);
    tab->scroll = GTK_SCROLLED_WINDOW(gtk_scrolled_window_new());
    gtk_widget_add_css_class(GTK_WIDGET(tab->scroll), "tio-terminal-viewport");
    gtk_widget_set_name(GTK_WIDGET(tab->scroll), "tio-terminal-viewport"); gtk_widget_set_vexpand(GTK_WIDGET(tab->scroll), TRUE);
    gtk_scrolled_window_set_child(tab->scroll, GTK_WIDGET(tab->view));
    tab->bottom_button = gtk_button_new_with_label(_("Back to bottom ↓"));
    gtk_widget_add_css_class(tab->bottom_button, "scroll-bottom");
    gtk_widget_set_halign(tab->bottom_button, GTK_ALIGN_END); gtk_widget_set_valign(tab->bottom_button, GTK_ALIGN_END);
    gtk_widget_set_visible(tab->bottom_button, FALSE);
    g_signal_connect(tab->bottom_button, "clicked", G_CALLBACK(tio_native_console_back_to_bottom), tab);
    tab->follow = GTK_CHECK_BUTTON(g_object_ref_sink(gtk_check_button_new())); gtk_check_button_set_active(tab->follow, TRUE);
    g_signal_connect(tab->follow, "toggled", G_CALLBACK(tio_native_console_follow_changed), tab);
    tio_ui_bind_console_scroll(tab->scroll, tab->follow);
    tab->console_stack = GTK_STACK(gtk_stack_new()); gtk_stack_set_vhomogeneous(tab->console_stack, FALSE);
    gtk_stack_add_named(tab->console_stack, GTK_WIDGET(tab->scroll), "highlight");
    tab->terminal = tio_terminal_new(tio_native_console_terminal_output, tab);
    tio_terminal_set_highlighter(tab->terminal, tab->highlighter);
    GtkTextView *terminal_view = tio_terminal_view(tab->terminal); tio_native_console_font(GTK_WIDGET(terminal_view), app->settings.font_size);
    GtkWidget *terminal_scroll = gtk_scrolled_window_new();
    gtk_widget_add_css_class(terminal_scroll, "tio-terminal-viewport");
    gtk_widget_set_name(terminal_scroll, "tio-terminal-viewport"); gtk_widget_set_vexpand(terminal_scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(terminal_scroll), GTK_WIDGET(terminal_view));
    tio_ui_bind_console_scroll(GTK_SCROLLED_WINDOW(terminal_scroll), tab->follow);
    gtk_stack_add_named(tab->console_stack, terminal_scroll, "terminal");
    gtk_stack_set_visible_child_name(tab->console_stack, "highlight");
    /* A text view may validate its lines and change the shared adjustment
     * during snapshot. Paint the rails before either text view, so the thumb
     * uses this frame's allocation and updates on the following frame. */
    GtkGrid *console_grid = GTK_GRID(gtk_grid_new());
    console_bar_attach(console_grid, tab, tab->scroll);
    console_bar_attach(console_grid, tab, GTK_SCROLLED_WINDOW(terminal_scroll));
    gtk_widget_set_hexpand(GTK_WIDGET(tab->console_stack), TRUE);
    gtk_grid_attach(console_grid, GTK_WIDGET(tab->console_stack), 0, 0, 1, 1);
    GtkWidget *overlay = gtk_overlay_new(); gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(console_grid));
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), tab->bottom_button);
    tio_native_console_append(tab->workspace.console, tio_ui_console_frame(overlay));
    tio_native_console_setup_terminal_input(tab, terminal_view);
    GtkEventController *keys = gtk_event_controller_key_new(); gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    GtkIMContext *im = gtk_im_multicontext_new(); gtk_im_context_set_client_widget(im, GTK_WIDGET(tab->view));
    gtk_event_controller_key_set_im_context(GTK_EVENT_CONTROLLER_KEY(keys), im);
    g_signal_connect(im, "commit", G_CALLBACK(tio_native_console_committed), tab);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_object_set_data_full(G_OBJECT(focus), "im-context", g_object_ref(im), g_object_unref);
    g_signal_connect(focus, "enter", G_CALLBACK(tio_native_console_input_focus_enter), im);
    g_signal_connect(focus, "leave", G_CALLBACK(tio_native_console_input_focus_leave), im);
    gtk_widget_add_controller(GTK_WIDGET(tab->view), focus);
    g_object_unref(im);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(tio_native_console_key_pressed), tab); gtk_widget_add_controller(GTK_WIDGET(tab->view), keys);
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_CAPTURE);
    g_signal_connect(scroll, "scroll", G_CALLBACK(tio_native_console_scroll_console), tab); gtk_widget_add_controller(GTK_WIDGET(tab->scroll), scroll);
    TioSendUi send = tio_send_ui_new(tab->workspace.send, TRUE);
    tio_native_console_setup_history(tab, send.history);
    tab->send = send.entry; tab->ending = send.ending; tab->send_button = send.send;
    guint ending = g_str_equal(config->line_ending, "lf") ? 1 : g_str_equal(config->line_ending, "cr") ? 2 : g_str_equal(config->line_ending, "crlf") ? 3 : 0;
    gtk_drop_down_set_selected(tab->ending, ending);
    tio_native_composer_setup(tab);
    gtk_widget_set_visible(GTK_WIDGET(tab->hex_tx), FALSE);
    tab->quick = tio_quick_ui_new(tab->workspace.quick, TRUE, TRUE); tab->hex_rx = tab->quick.hex;
    gtk_toggle_button_set_active(tab->hex_rx, config->hex_output);
    g_signal_connect(tab->quick.sequences, "clicked", G_CALLBACK(tio_native_console_on_sequences_clicked), tab);
    g_signal_connect(tab->quick.analyze, "clicked", G_CALLBACK(tio_native_console_on_analyzer_clicked), tab);
    tab->quick_window = GTK_WINDOW(gtk_window_new()); gtk_window_set_title(tab->quick_window, _("Customize quick buttons"));
    gtk_window_set_transient_for(tab->quick_window, app->window); gtk_window_set_modal(tab->quick_window, TRUE);
    gtk_window_set_hide_on_close(tab->quick_window, TRUE);
    gtk_window_set_default_size(tab->quick_window, 620, 620);
    GtkWidget *quick = tio_ui_vertical(10); tio_ui_margins(quick, 14);
    GtkWidget *quick_scroll = gtk_scrolled_window_new(); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(quick_scroll), quick); gtk_window_set_child(tab->quick_window, quick_scroll);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(quick_scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(quick_scroll), 620);
    GtkWidget *hint = gtk_label_new(_("Payload supports \\r, \\n, \\t, \\e, and \\xNN escapes.")); gtk_widget_add_css_class(hint, "tio-caption"); gtk_label_set_xalign(GTK_LABEL(hint), 0); tio_native_console_append(quick, hint);
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(quick_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    for (guint i = 0; i < 4; i++) {
        GtkWidget *card = tio_ui_vertical(6);
        gtk_widget_add_css_class(card, "tio-card"); tio_native_console_append(quick, card);
        g_autofree gchar *number = g_strdup_printf("%u", i + 1);
        tio_native_console_append(card, gtk_label_new(number));
        tab->quick_label[i] = tio_native_console_field(card, "Label", config->quick_labels[i], 16);
        tab->quick_text[i] = tio_native_console_field(card, "Payload", config->quick_payloads[i], 20);
        GtkWidget *choices = tio_ui_wrap_row(6); tio_native_console_append(card, choices);
        const char *modes[] = {_("Text"), "HEX", NULL}, *endings[] = {_("None"), "LF", "CR", "CRLF", NULL};
        const char *crcs[] = {_("None"), "CRC-8", "CRC-16/MODBUS", "CRC-32", NULL};
        tab->quick_mode[i] = tio_native_console_dropdown(choices, _("Mode"), modes, config->quick_modes[i]);
        tab->quick_ending[i] = tio_native_console_dropdown(choices, _("Line ending"), endings, config->quick_endings[i]);
        tab->quick_crc[i] = tio_native_console_dropdown(choices, _("Checksum"), crcs, config->quick_crcs[i]);
        GtkWidget *delay = tio_ui_wrap_row(6); tio_native_console_append(card, delay);
        tio_native_console_append(delay, tio_ui_label("Delay (ms)"));
        tab->quick_delay[i] = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0, 60000, 10));
        gtk_spin_button_set_value(tab->quick_delay[i], config->quick_delays[i]);
        tio_native_console_append(delay, GTK_WIDGET(tab->quick_delay[i]));
        GtkWidget *inserts = tio_ui_wrap_row(6);
        const char *names[] = {"CR", "LF", "Tab", "Esc"};
        for (guint k = 0; k < 4; k++) {
            GtkWidget *insert = tio_native_console_button(inserts, names[k], G_CALLBACK(tio_native_console_quick_insert), tab);
            gtk_widget_add_css_class(insert, "tio-macro-key");
            g_object_set_data(G_OBJECT(insert), "index", GUINT_TO_POINTER(i));
            g_object_set_data(G_OBJECT(insert), "control", GUINT_TO_POINTER(k));
        }
        tio_native_console_append(card, inserts);
        tab->quick_preview[i] = GTK_LABEL(gtk_label_new(""));
        gtk_label_set_xalign(tab->quick_preview[i], 0); tio_ui_wrap_label(tab->quick_preview[i], 80);
        gtk_widget_add_css_class(GTK_WIDGET(tab->quick_preview[i]), "monospace");
        tio_native_console_append(card, GTK_WIDGET(tab->quick_preview[i]));
        g_signal_connect(tab->quick_text[i], "changed", G_CALLBACK(tio_native_console_quick_changed), tab);
        g_signal_connect(tab->quick_mode[i], "notify::selected", G_CALLBACK(tio_native_console_quick_option), tab);
        g_signal_connect(tab->quick_ending[i], "notify::selected", G_CALLBACK(tio_native_console_quick_option), tab);
        g_signal_connect(tab->quick_crc[i], "notify::selected", G_CALLBACK(tio_native_console_quick_option), tab);
        GtkButton *b = tab->quick.buttons[i]; g_object_set_data(G_OBJECT(b), "user-content", GINT_TO_POINTER(1)); gtk_button_set_label(b, config->quick_labels[i]);
        g_signal_connect(b, "clicked", G_CALLBACK(tio_native_console_quick_clicked), tab); g_object_set_data(G_OBJECT(b), "index", GUINT_TO_POINTER(i));
    }
    GtkWidget *editor_actions = tio_ui_wrap_row(6); gtk_widget_set_halign(editor_actions, GTK_ALIGN_END); tio_native_console_append(quick, editor_actions);
    tio_native_console_button(editor_actions, _("Import button group…"), G_CALLBACK(tio_native_console_quick_import), tab);
    tio_native_console_button(editor_actions, _("Export button group…"), G_CALLBACK(tio_native_console_quick_export), tab);
    GtkWidget *cancel = gtk_button_new_with_label(_("Cancel")); tio_native_console_append(editor_actions, cancel);
    g_signal_connect(cancel, "clicked", G_CALLBACK(tio_native_console_quick_cancel), tab);
    tab->quick_save_button = GTK_BUTTON(tio_native_console_button(editor_actions, _("Save"), G_CALLBACK(tio_native_console_quick_edit_save), tab));
    gtk_widget_add_css_class(GTK_WIDGET(tab->quick_save_button), "suggested-action");
    tab->quick_status = GTK_LABEL(gtk_label_new("")); gtk_label_set_wrap(tab->quick_status, TRUE); tio_native_console_append(quick, GTK_WIDGET(tab->quick_status));
    tio_native_console_quick_validate(tab);
    g_signal_connect(tab->quick.customize, "clicked", G_CALLBACK(tio_native_console_quick_edit), tab);
    GtkWidget *label = tio_ui_row(6); tab->title = GTK_LABEL(gtk_label_new(*config->tab_name ? config->tab_name : config->device && *config->device ? config->device : _("Serial"))); tio_native_console_append(label, tio_ui_tab_caption(tab->title));
    gtk_widget_set_valign(label, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(label, 1); gtk_widget_set_margin_bottom(label, 1);
    GtkGesture *rename = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rename), 0);
    g_signal_connect(rename, "pressed", G_CALLBACK(rename_tab), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->title), GTK_EVENT_CONTROLLER(rename));
    g_object_set_data(G_OBJECT(tab->title), "user-content", GINT_TO_POINTER(1));
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic"); gtk_button_set_has_frame(GTK_BUTTON(close), FALSE);
    gtk_widget_set_tooltip_text(close, _("Close this session")); tio_native_console_append(label, close);
    g_signal_connect(close, "clicked", G_CALLBACK(close_tab_clicked), tab);
    int page = gtk_notebook_append_page(app->notebook, root, label); gtk_notebook_set_tab_reorderable(app->notebook, root, TRUE); gtk_notebook_set_current_page(app->notebook, page);
    GtkEventController *workspace_keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(workspace_keys, GTK_PHASE_CAPTURE);
    g_signal_connect(workspace_keys, "key-pressed", G_CALLBACK(workspace_key), tab); gtk_widget_add_controller(root, workspace_keys);
    GtkEventController *device_focus = gtk_event_controller_focus_new();
    g_signal_connect(device_focus, "leave", G_CALLBACK(manual_device_done), tab); gtk_widget_add_controller(GTK_WIDGET(tab->device), device_focus);
    g_signal_connect(tab->search_bar, "notify::search-mode-enabled", G_CALLBACK(tio_native_console_search_mode_changed), tab);
    native_display_attach(tab);
    native_instrument_setup(tab);
    native_deck_attach(tab);
    tab->timer = g_timeout_add(30, tio_native_console_tick, tab); tio_native_console_refresh_clicked(NULL, tab);
}
void tio_native_console_tabs_reordered(GtkNotebook *notebook, GtkWidget *child, guint page, gpointer data)
{
    (void)child; (void)page; App *app = data; g_ptr_array_set_size(app->tabs, 0);
    for (gint i = 0; i < gtk_notebook_get_n_pages(notebook); i++) {
        Tab *tab = g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(notebook, i)), "tab"); if (tab) g_ptr_array_add(app->tabs, tab);
    }
}
typedef struct { GtkWidget *page; GtkWindow *window; GtkEntry *name; } RenameTab;
static void rename_free(gpointer data) { RenameTab *rename = data; g_object_unref(rename->page); g_free(rename); }
static void rename_apply(GtkButton *b, gpointer data)
{
    (void)b; RenameTab *rename = data; Tab *tab = g_object_get_data(G_OBJECT(rename->page), "tab");
    if (tab && !tab->closing) {
        tio_native_console_replace(&tab->config.tab_name, tio_native_console_entry(rename->name));
        gtk_label_set_text(tab->title, *tab->config.tab_name ? tab->config.tab_name : tio_native_console_entry(tab->device));
        g_autoptr(GError) error = NULL; if (!tio_native_console_save(tab->app, &error)) { tio_native_console_set_status(tab, error->message); return; }
    }
    gtk_window_destroy(rename->window);
}
static void rename_tab(GtkGestureClick *gesture, int presses, double x, double y, gpointer data)
{
    (void)x; (void)y; if (presses != 2 && gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)) != 3) return; Tab *tab = data;
    RenameTab *rename = g_new0(RenameTab, 1); rename->page = g_object_ref(tab->page); rename->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(rename->window, _("Rename session")); gtk_window_set_transient_for(rename->window, tab->app->window);
    gtk_window_set_destroy_with_parent(rename->window, TRUE);
    g_object_set_data_full(G_OBJECT(rename->window), "rename", rename, rename_free);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8); tio_ui_margins(box, 12); gtk_window_set_child(rename->window, box);
    rename->name = tio_native_console_field(box, "Name", tab->config.tab_name, 24); gtk_entry_set_max_length(rename->name, 128);
    tio_native_console_button(box, _("Save"), G_CALLBACK(rename_apply), rename);
    tio_adaptive_window_clamp_min(rename->window);
    gtk_window_present(rename->window);
}
