/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"

static const char *const flow_values[4] = {"none", "hard", "soft", NULL};

static const char *const parity_values[6] = {"none", "even", "odd", "mark", "space", NULL};

static const char *const stop_bits_values[3] = {"1", "2", NULL};

static const char *const data_bits_values[5] = {"5", "6", "7", "8", NULL};

static GtkWidget *build_profile_popover(TioTab *tab)
{
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_size_request(root, 240, -1);

    tab->profile_empty_label = GTK_LABEL(make_label(_("No saved profiles")));
    gtk_widget_add_css_class(GTK_WIDGET(tab->profile_empty_label), "dim-label");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(tab->profile_empty_label));

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 220);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    tab->profile_list = GTK_LIST_BOX(gtk_list_box_new());
    gtk_list_box_set_selection_mode(tab->profile_list, GTK_SELECTION_NONE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(tab->profile_list));
    gtk_box_append(GTK_BOX(root), scroll);

    gtk_box_append(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    tab->profile_save_button = GTK_BUTTON(gtk_button_new_with_label(_("Save as new profile…")));
    tab->profile_update_button = GTK_BUTTON(gtk_button_new_with_label(_("Update this profile")));
    tab->profile_duplicate_button = GTK_BUTTON(gtk_button_new_with_label(_("Duplicate…")));
    tab->profile_delete_button = GTK_BUTTON(gtk_button_new_with_label(_("Delete profile")));
    gtk_widget_add_css_class(GTK_WIDGET(tab->profile_delete_button), "destructive-action");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(tab->profile_save_button));
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(tab->profile_update_button));
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(tab->profile_duplicate_button));
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(tab->profile_delete_button));

    g_signal_connect(tab->profile_list, "row-activated", G_CALLBACK(on_profile_row_activated), tab);
    g_signal_connect(tab->profile_save_button, "clicked", G_CALLBACK(on_profile_save_clicked), tab);
    g_signal_connect(tab->profile_update_button,
                     "clicked",
                     G_CALLBACK(on_profile_update_clicked),
                     tab);
    g_signal_connect(tab->profile_duplicate_button,
                     "clicked",
                     G_CALLBACK(on_profile_duplicate_clicked),
                     tab);
    g_signal_connect(tab->profile_delete_button,
                     "clicked",
                     G_CALLBACK(on_profile_delete_clicked),
                     tab);
    return root;
}

static GtkWidget *build_history_popover(TioTab *tab)
{
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_size_request(root, 280, -1);
    gtk_widget_set_margin_top(root, 8);
    gtk_widget_set_margin_bottom(root, 8);
    gtk_widget_set_margin_start(root, 8);
    gtk_widget_set_margin_end(root, 8);

    tab->history_empty_label = GTK_LABEL(make_label(_("No history yet")));
    gtk_widget_add_css_class(GTK_WIDGET(tab->history_empty_label), "dim-label");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(tab->history_empty_label));

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 260);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    tab->history_list = GTK_LIST_BOX(gtk_list_box_new());
    gtk_list_box_set_selection_mode(tab->history_list, GTK_SELECTION_NONE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(tab->history_list));
    gtk_box_append(GTK_BOX(root), scroll);

    gtk_box_append(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    tab->history_clear_button = GTK_BUTTON(gtk_button_new_with_label(_("Clear history")));
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(tab->history_clear_button));

    g_signal_connect(tab->history_list, "row-activated", G_CALLBACK(on_history_row_activated), tab);
    g_signal_connect(tab->history_clear_button,
                     "clicked",
                     G_CALLBACK(on_history_clear_clicked),
                     tab);
    return root;
}

static GtkWidget *build_search_bar(TioTab *tab)
{
    TioSearchUi search = tio_search_ui_new();
    tab->search_bar = search.bar; tab->search_entry = search.entry;
    tab->search_previous_button = search.previous; tab->search_next_button = search.next;
    tab->search_case_toggle = search.match_case; tab->search_regex_toggle = search.regex;
    tab->search_feedback = search.feedback;
    GtkEventController *search_keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(search_keys, GTK_PHASE_CAPTURE);
    g_signal_connect(search_keys, "key-pressed", G_CALLBACK(on_search_key), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->search_entry), search_keys);

    gtk_search_bar_connect_entry(tab->search_bar, GTK_EDITABLE(tab->search_entry));
    gtk_search_bar_set_show_close_button(tab->search_bar, TRUE);
    g_signal_connect(tab->search_bar, "notify::search-mode-enabled", G_CALLBACK(on_search_visibility), tab);

    g_signal_connect(tab->search_entry, "search-changed", G_CALLBACK(on_search_changed), tab);
    g_signal_connect(tab->search_entry, "activate", G_CALLBACK(on_search_activate), tab);
    g_signal_connect(tab->search_entry, "stop-search", G_CALLBACK(on_search_stopped), tab);
    g_signal_connect(tab->search_next_button, "clicked", G_CALLBACK(on_search_next), tab);
    g_signal_connect(tab->search_previous_button,
                     "clicked",
                     G_CALLBACK(on_search_previous),
                     tab);
    g_signal_connect(tab->search_case_toggle,
                     "toggled",
                     G_CALLBACK(on_search_option_toggled),
                     tab);
    g_signal_connect(tab->search_regex_toggle,
                     "toggled",
                     G_CALLBACK(on_search_option_toggled),
                     tab);
    return GTK_WIDGET(tab->search_bar);
}

/* Builds one session: its own toolbar, terminal, send bar and settings, in a
   widget the notebook can page. Everything window-wide is reached through
   tab->app, so nothing here assumes it is the only session. */
TioTab *tio_tab_new(TioApp *app)
{
    TioTab *tab = g_new0(TioTab, 1);
    tab->app = app;
    static guint64 next_tab_id = 0;
    tab->id = ++next_tab_id;
    tab->log_model = tio_log_model_new();
    tab->child_pid = -1;
    tab->follow_output = TRUE;
    tio_session_config_init(&tab->config);
    tab->highlight_follow = TRUE;
    tio_session_config_copy(&tab->config, &app->settings.defaults);
    g_clear_pointer(&tab->config.tab_name, g_free);
    tab->config.tab_name = g_strdup("");

    tab->workspace = tio_workspace_ui_new();
    GtkWidget *root = tab->workspace.root; tab->content = root;
    GtkWidget *toolbar = tab->workspace.toolbar;
    /* The session's own controls, parented into its expander further down. */
    build_session_settings(tab);

    tab->profile_button = GTK_MENU_BUTTON(gtk_menu_button_new());
    gtk_menu_button_set_label(tab->profile_button, _("Profiles"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->profile_button), _("Connection profiles"));
    tab->profile_popover = GTK_POPOVER(gtk_popover_new());
    gtk_popover_set_position(tab->profile_popover, GTK_POS_BOTTOM);
    gtk_widget_set_halign(GTK_WIDGET(tab->profile_popover), GTK_ALIGN_START);
    gtk_popover_set_offset(tab->profile_popover, 8, 0);
    gtk_popover_set_child(tab->profile_popover, build_profile_popover(tab));
    gtk_menu_button_set_popover(tab->profile_button, GTK_WIDGET(tab->profile_popover));
    gtk_widget_set_hexpand(GTK_WIDGET(tab->profile_button), TRUE);
    gtk_box_append(tab->connection_settings_box, GTK_WIDGET(tab->profile_button));

    TioConnectionUi connection = tio_connection_ui_new(toolbar);
    tab->device_label = connection.device_label; tab->device_dropdown = connection.device;
    tab->refresh_button = GTK_WIDGET(connection.refresh); tab->baud_label = connection.baud_label;
    tab->baud_dropdown = connection.baud; tab->custom_baud_entry = connection.custom_baud;
    tab->connect_button = connection.connect;
    GtkListItemFactory *device_factory = gtk_signal_list_item_factory_new();
    g_signal_connect(device_factory, "setup", G_CALLBACK(on_device_item_setup), tab);
    g_signal_connect(device_factory, "bind", G_CALLBACK(on_device_item_bind), tab);
    gtk_drop_down_set_list_factory(tab->device_dropdown, device_factory); g_object_unref(device_factory);
    /* Keep only frequently used switches on the main workspace. */
    GtkWidget *options = tab->workspace.options;

    tab->timestamp_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Timestamps")));
    gtk_box_append(GTK_BOX(options), GTK_WIDGET(tab->timestamp_check));

    tab->log_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Log session")));
    gtk_box_append(GTK_BOX(options), GTK_WIDGET(tab->log_check));
    tab->highlight_toggle =
        GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Highlight view")));
    gtk_check_button_set_active(tab->highlight_toggle, TRUE);
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->highlight_toggle),
                                _("Show a semantic view of the raw serial log"));
    gtk_box_append(GTK_BOX(options), GTK_WIDGET(tab->highlight_toggle));

    tab->log_directory_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(tab->log_directory_entry, _("Log directory"));
    gtk_widget_set_hexpand(GTK_WIDGET(tab->log_directory_entry), TRUE);
    tab->choose_log_directory_button =
        GTK_BUTTON(gtk_button_new_from_icon_name("folder-open-symbolic"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->choose_log_directory_button),
                                _("Choose log directory"));
    GtkWidget *advanced_box = GTK_WIDGET(tab->connection_settings_box);
    gtk_widget_add_css_class(advanced_box, "compact-controls");

    tab->data_bits_dropdown = make_string_dropdown(data_bits_values, 3);
    tab->stop_bits_dropdown = make_string_dropdown(stop_bits_values, 0);
    tab->parity_dropdown = make_string_dropdown(parity_values, 0);
    tab->flow_dropdown = make_string_dropdown(flow_values, 0);
    tab->local_echo_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Local echo")));
    tab->output_delay_spin = make_spin_button(0, 10000.0, 1.0);
    tab->output_line_delay_spin = make_spin_button(0, 10000.0, 1.0);
    tab->log_append_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Append")));
    tab->log_strip_check =
        GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Strip control characters")));
    tab->open_log_directory_button = GTK_BUTTON(gtk_button_new_with_label(_("Open folder")));

    tab->data_bits_label = GTK_LABEL(make_label(_("Data bits")));
    tab->stop_bits_label = GTK_LABEL(make_label(_("Stop bits")));
    tab->parity_label = GTK_LABEL(make_label(_("Parity")));
    tab->flow_label = GTK_LABEL(make_label(_("Flow control")));
    tab->output_delay_label = GTK_LABEL(make_label(_("Character delay (ms)")));
    tab->output_line_delay_label = GTK_LABEL(make_label(_("Line delay (ms)")));

    GtkWidget *framing_row = make_settings_row(advanced_box);
    append_labelled(framing_row, tab->data_bits_label, GTK_WIDGET(tab->data_bits_dropdown));
    append_labelled(framing_row, tab->stop_bits_label, GTK_WIDGET(tab->stop_bits_dropdown));

    GtkWidget *protocol_row = make_settings_row(advanced_box);
    append_labelled(protocol_row, tab->parity_label, GTK_WIDGET(tab->parity_dropdown));
    append_labelled(protocol_row, tab->flow_label, GTK_WIDGET(tab->flow_dropdown));

    GtkWidget *behaviour_row = make_settings_row(advanced_box);
    gtk_box_append(GTK_BOX(behaviour_row), GTK_WIDGET(tab->local_echo_check));

    GtkWidget *delay_row = make_settings_row(advanced_box);
    append_labelled(delay_row, tab->output_delay_label, GTK_WIDGET(tab->output_delay_spin));
    append_labelled(delay_row,
                    tab->output_line_delay_label,
                    GTK_WIDGET(tab->output_line_delay_spin));

    GtkWidget *log_directory_row = make_settings_row(advanced_box);
    gtk_box_append(GTK_BOX(log_directory_row), GTK_WIDGET(tab->log_directory_entry));
    gtk_box_append(GTK_BOX(log_directory_row), GTK_WIDGET(tab->choose_log_directory_button));

    GtkWidget *log_option_row = make_settings_row(advanced_box);
    gtk_box_append(GTK_BOX(log_option_row), GTK_WIDGET(tab->log_append_check));
    gtk_box_append(GTK_BOX(log_option_row), GTK_WIDGET(tab->log_strip_check));

    GtkWidget *log_limit_row = make_settings_row(advanced_box);
    gtk_box_append(GTK_BOX(log_limit_row), GTK_WIDGET(tab->open_log_directory_button));

    /* One collapsed place for everything that belongs to this session only. */
    tab->session_settings_expander = gtk_expander_new(NULL);
    gtk_expander_set_label_widget(GTK_EXPANDER(tab->session_settings_expander),
                                  GTK_WIDGET(tab->connection_section_label));
    GtkWidget *session_settings = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(session_settings, 6);
    gtk_box_append(GTK_BOX(session_settings), GTK_WIDGET(tab->session_section_label));
    gtk_box_append(GTK_BOX(session_settings), tab->session_settings_card);
    gtk_box_append(GTK_BOX(session_settings), GTK_WIDGET(tab->connection_settings_box));
    GtkWidget *line_expander = gtk_expander_new(_("Serial lines / RS-485"));
    gtk_expander_set_child(GTK_EXPANDER(line_expander), line_controls_new(tab));
    gtk_box_append(GTK_BOX(session_settings), line_expander);
    GtkWidget *reconnect_expander = gtk_expander_new(_("Reconnect strategy"));
    gtk_expander_set_child(GTK_EXPANDER(reconnect_expander), reconnect_controls_new(tab));
    gtk_box_append(GTK_BOX(session_settings), reconnect_expander);
    GtkWidget *modbus_rtu = gtk_button_new_with_label(_("Modbus RTU…"));
    g_signal_connect(modbus_rtu, "clicked", G_CALLBACK(on_modbus_rtu), tab);
    gtk_box_append(GTK_BOX(session_settings), modbus_rtu);
    GtkWidget *transfer_expander = gtk_expander_new(_("File transfer"));
    gtk_expander_set_child(GTK_EXPANDER(transfer_expander), transfer_controls_new(tab));
    gtk_box_append(GTK_BOX(session_settings), transfer_expander);
    GtkWidget *capture_expander = gtk_expander_new(_("Recording / safe rotation"));
    gtk_expander_set_child(GTK_EXPANDER(capture_expander), capture_controls_new(tab));
    gtk_box_append(GTK_BOX(session_settings), capture_expander);
    GtkWidget *settings_scroll = tio_ui_advanced_scroll(session_settings);
    /* Keep the disclosure in the compact row, with its full-width panel below. */
    g_object_bind_property(tab->session_settings_expander, "expanded",
                           tab->workspace.advanced, "visible",
                           G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
    gtk_expander_set_expanded(GTK_EXPANDER(tab->session_settings_expander),
                              app->settings.advanced_expanded);
    gtk_widget_set_valign(tab->session_settings_expander, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(options), tab->session_settings_expander);
    gtk_box_append(GTK_BOX(tab->workspace.advanced), settings_scroll);

    /* Status and actions share the same row as the display switches. */
    GtkWidget *status_bar = options;
    tab->status_led = tio_ui_status_led_new(status_bar);
    tab->status_label = GTK_LABEL(gtk_label_new(_("Ready")));
    gtk_label_set_xalign(tab->status_label, 0.0F);
    gtk_label_set_ellipsize(tab->status_label, PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(GTK_WIDGET(tab->status_label), TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(tab->status_label), "dim-label");
    gtk_widget_add_css_class(GTK_WIDGET(tab->status_label), "session-status");
    gtk_box_append(GTK_BOX(status_bar), GTK_WIDGET(tab->status_label));

    tab->session_label = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_xalign(tab->session_label, 1.0F);
    gtk_label_set_ellipsize(tab->session_label, PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(GTK_WIDGET(tab->session_label), FALSE);
    gtk_widget_add_css_class(GTK_WIDGET(tab->session_label), "dim-label");
    gtk_widget_add_css_class(GTK_WIDGET(tab->session_label), "session-status");
    gtk_box_append(GTK_BOX(status_bar), GTK_WIDGET(tab->session_label));

    tab->clear_terminal_button = GTK_BUTTON(gtk_button_new_with_label(_("Clear")));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->clear_terminal_button),
                                _("Clear the terminal and its scrollback history"));
    gtk_box_append(GTK_BOX(status_bar), GTK_WIDGET(tab->clear_terminal_button));

    gtk_box_append(GTK_BOX(tab->workspace.search), build_search_bar(tab));
    g_object_bind_property(tab->search_bar, "search-mode-enabled", tab->workspace.search, "visible", G_BINDING_SYNC_CREATE);

    /* Terminal. */
    tab->terminal = VTE_TERMINAL(vte_terminal_new());
    GdkRGBA vte_fg = {234.f / 255.f, 230.f / 255.f, 221.f / 255.f, 1.0f};
    GdkRGBA vte_bg = {16.f / 255.f, 18.f / 255.f, 21.f / 255.f, 1.0f};
    vte_terminal_set_colors(tab->terminal, &vte_fg, &vte_bg, NULL, 0);
    vte_terminal_set_cursor_blink_mode(tab->terminal, VTE_CURSOR_BLINK_ON);
    vte_terminal_set_cursor_shape(tab->terminal, VTE_CURSOR_SHAPE_BLOCK);
    vte_terminal_set_scrollback_lines(tab->terminal, 10000);
    vte_terminal_set_mouse_autohide(tab->terminal, TRUE);
    vte_terminal_set_scroll_on_output(tab->terminal, FALSE);
    gtk_widget_set_hexpand(GTK_WIDGET(tab->terminal), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(tab->terminal), TRUE);

    GtkWidget *terminal_frame = tio_ui_console_frame(NULL);
    GtkWidget *terminal_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(terminal_scroll),
                                   GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(terminal_scroll),
                                  GTK_WIDGET(tab->terminal));

    GtkWidget *terminal_overlay = gtk_overlay_new();
    tab->scroll_bottom_button =
        GTK_BUTTON(gtk_button_new_with_label(_("Back to bottom ↓")));
    gtk_widget_add_css_class(GTK_WIDGET(tab->scroll_bottom_button), "scroll-bottom");
    gtk_widget_add_css_class(GTK_WIDGET(tab->scroll_bottom_button), "suggested-action");
    gtk_widget_set_halign(GTK_WIDGET(tab->scroll_bottom_button), GTK_ALIGN_END);
    gtk_widget_set_valign(GTK_WIDGET(tab->scroll_bottom_button), GTK_ALIGN_END);
    gtk_widget_set_visible(GTK_WIDGET(tab->scroll_bottom_button), FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(terminal_overlay),
                            GTK_WIDGET(tab->scroll_bottom_button));

    tab->highlight_view = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_widget_add_css_class(GTK_WIDGET(tab->highlight_view), "highlight-view");
    g_signal_connect(tab->highlight_view, "unmap", G_CALLBACK(on_highlight_unmap), tab);
    g_signal_connect(tab->highlight_view, "map", G_CALLBACK(on_highlight_map), tab);
    g_signal_connect(tab->highlight_view, "notify::has-focus", G_CALLBACK(on_highlight_focus_changed), tab);
    tio_ui_console_text(tab->highlight_view);
    tab->highlighter =
        tio_highlighter_new(gtk_text_view_get_buffer(tab->highlight_view));
    tio_highlighter_rules(tab->highlighter, app->settings.highlight_rules ? app->settings.highlight_rules : "", NULL);
    GtkWidget *highlight_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(highlight_scroll),
                                   GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(highlight_scroll),
                                  GTK_WIDGET(tab->highlight_view));
    GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(wheel, GTK_PHASE_CAPTURE);
    g_signal_connect(wheel, "scroll", G_CALLBACK(on_highlight_wheel), tab);
    gtk_widget_add_controller(highlight_scroll, wheel);
    GtkGesture *pointer = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(pointer), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(pointer), GTK_PHASE_CAPTURE);
    g_signal_connect(pointer, "pressed", G_CALLBACK(on_highlight_pointer_pressed), tab);
    g_signal_connect(pointer, "released", G_CALLBACK(on_highlight_pointer_released), tab);
    g_signal_connect(pointer, "stopped", G_CALLBACK(on_highlight_pointer_stopped), tab);
    gtk_widget_add_controller(highlight_scroll, GTK_EVENT_CONTROLLER(pointer));

    tab->terminal_stack = GTK_STACK(gtk_stack_new());
    gtk_stack_add_named(tab->terminal_stack, terminal_scroll, "terminal");
    gtk_stack_add_named(tab->terminal_stack, highlight_scroll, "highlight");
    gtk_stack_set_visible_child_name(tab->terminal_stack, "highlight");
    gtk_overlay_set_child(GTK_OVERLAY(terminal_overlay), GTK_WIDGET(tab->terminal_stack));
    gtk_frame_set_child(GTK_FRAME(terminal_frame), terminal_overlay);
    gtk_widget_set_hexpand(terminal_frame, TRUE);
    gtk_widget_set_vexpand(terminal_frame, TRUE);
    gtk_box_append(GTK_BOX(tab->workspace.console), terminal_frame);

    TioSendUi send = tio_send_ui_new(tab->workspace.send, TRUE);
    tab->history_button = send.history; tab->send_entry = send.entry;
    tab->line_ending_dropdown = send.ending; tab->send_button = send.send;
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->send_entry), _("Press Up and Down to browse the send history"));
    tab->history_popover = GTK_POPOVER(gtk_popover_new());
    gtk_popover_set_position(tab->history_popover, GTK_POS_TOP);
    gtk_widget_set_halign(GTK_WIDGET(tab->history_popover), GTK_ALIGN_START);
    gtk_popover_set_offset(tab->history_popover, 8, 0);
    gtk_popover_set_child(tab->history_popover, build_history_popover(tab));
    gtk_menu_button_set_popover(tab->history_button, GTK_WIDGET(tab->history_popover));
    TioQuickUi quick = tio_quick_ui_new(tab->workspace.quick, TRUE, TRUE);
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        tab->quick_buttons[index] = quick.buttons[index];
        g_object_set_data(G_OBJECT(tab->quick_buttons[index]), "quick-button-index", GUINT_TO_POINTER(index + 1));
        g_signal_connect(tab->quick_buttons[index], "clicked", G_CALLBACK(on_quick_button_clicked), tab);
    }
    tab->customize_quick_buttons = quick.customize; tab->hex_toggle = quick.hex;
    g_signal_connect(quick.sequences, "clicked", G_CALLBACK(on_sequences_clicked), tab);
    g_signal_connect(quick.analyze, "clicked", G_CALLBACK(on_analyzer_clicked), tab);

    /* Signals. */
    g_signal_connect(tab->refresh_button, "clicked", G_CALLBACK(on_refresh_clicked), tab);
    g_signal_connect(tab->baud_dropdown, "notify::selected", G_CALLBACK(on_baud_changed), tab);
    g_signal_connect_swapped(tab->custom_baud_entry,
                             "changed",
                             G_CALLBACK(update_session_label),
                             tab);
    g_signal_connect(tab->device_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_serial_setting_changed),
                     tab);
    g_signal_connect(tab->data_bits_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_serial_setting_changed),
                     tab);
    g_signal_connect(tab->stop_bits_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_serial_setting_changed),
                     tab);
    g_signal_connect(tab->parity_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_serial_setting_changed),
                     tab);
    g_signal_connect(tab->flow_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_serial_setting_changed),
                     tab);
    g_signal_connect(tab->clear_terminal_button,
                     "clicked",
                     G_CALLBACK(on_clear_terminal_clicked),
                     tab);
    g_signal_connect(tab->connect_button, "clicked", G_CALLBACK(on_connect_clicked), tab);
    g_signal_connect(tab->log_check, "toggled", G_CALLBACK(on_log_toggled), tab);
    g_signal_connect(tab->highlight_toggle,
                     "toggled",
                     G_CALLBACK(on_highlight_toggled),
                     tab);
    g_signal_connect(tab->open_log_directory_button,
                     "clicked",
                     G_CALLBACK(on_open_log_directory),
                     tab);
    g_signal_connect(tab->choose_log_directory_button,
                     "clicked",
                     G_CALLBACK(on_choose_log_directory),
                     tab);
    g_signal_connect(app->show_all_ttys_check,
                     "toggled",
                     G_CALLBACK(on_show_all_ttys_toggled),
                     tab);
    g_signal_connect(tab->terminal, "child-exited", G_CALLBACK(on_child_exited), tab);
    g_signal_connect(tab->terminal, "commit", G_CALLBACK(on_terminal_commit), tab);
    g_signal_connect(tab->terminal, "selection-changed", G_CALLBACK(on_terminal_selection_changed), tab);
    g_signal_connect(gtk_text_view_get_buffer(tab->highlight_view), "changed", G_CALLBACK(on_search_buffer_changed), tab);
    g_signal_connect(gtk_text_view_get_buffer(tab->highlight_view), "notify::has-selection",
                     G_CALLBACK(on_highlight_selection_changed), tab);
    GtkAdjustment *highlight_adjustment =
        gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->highlight_view));
    g_signal_connect(highlight_adjustment, "value-changed", G_CALLBACK(on_highlight_scrolled), tab);
    g_signal_connect(highlight_adjustment, "changed", G_CALLBACK(on_highlight_content_changed), tab);
    g_signal_connect(tab->send_button, "clicked", G_CALLBACK(on_send_clicked), tab);
    g_signal_connect(tab->send_entry, "activate", G_CALLBACK(on_send_activate), tab);
    g_signal_connect(tab->send_entry, "changed", G_CALLBACK(on_send_entry_changed), tab);
    g_signal_connect(tab->customize_quick_buttons,
                     "clicked",
                     G_CALLBACK(on_customize_quick_buttons),
                     tab);
    g_signal_connect(tab->scroll_bottom_button,
                     "clicked",
                     G_CALLBACK(on_scroll_bottom_clicked),
                     tab);
    GtkEventControllerKey *send_keys = GTK_EVENT_CONTROLLER_KEY(gtk_event_controller_key_new());
    GtkEventController *highlight_keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(highlight_keys, GTK_PHASE_CAPTURE);
    g_signal_connect(highlight_keys, "key-pressed", G_CALLBACK(on_highlight_key_pressed), tab);
    g_signal_connect(highlight_keys, "key-released", G_CALLBACK(on_highlight_key_released), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->highlight_view), highlight_keys);
    GtkWidget *return_targets[] = {GTK_WIDGET(tab->terminal), GTK_WIDGET(tab->send_entry)};
    for (guint i = 0; i < G_N_ELEMENTS(return_targets); ++i) {
        GtkEventController *keys = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
        g_signal_connect(keys, "key-pressed", G_CALLBACK(on_log_return_pressed), tab);
        gtk_widget_add_controller(return_targets[i], keys);
    }
    g_signal_connect(send_keys, "key-pressed", G_CALLBACK(on_send_entry_key), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->send_entry),
                              GTK_EVENT_CONTROLLER(send_keys));

    GtkAdjustment *adjustment = terminal_adjustment(tab);
    if (adjustment != NULL) {
        g_signal_connect(adjustment, "value-changed", G_CALLBACK(on_terminal_scrolled), tab);
        g_signal_connect(adjustment, "changed", G_CALLBACK(on_terminal_content_changed), tab);
    }

    apply_session_config(tab, &tab->config);
    update_quick_buttons(tab);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->log_directory_entry),
                             tab->config.logging);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->choose_log_directory_button),
                             tab->config.logging);
    refresh_profile_ui(tab);
    refresh_history_ui(tab);
    refresh_devices(tab);

    return tab;
}

/* ------------------------------------------------------ tab management */
