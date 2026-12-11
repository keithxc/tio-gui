/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "dialog_layout.h"

static void send_entry_contents(TioTab *tab)
{
    if (tab->child_pid <= 0) {
        return;
    }

    const char *text = gtk_editable_get_text(GTK_EDITABLE(tab->send_entry));
    if (text[0] == '\0') {
        return;
    }

    g_autofree gchar *payload = g_strdup(text);
    send_bytes(tab, payload, strlen(payload));
    const char *ending =
        line_ending_bytes(line_ending_values[gtk_drop_down_get_selected(tab->line_ending_dropdown)]);
    if (ending[0] != '\0') {
        send_bytes(tab, ending, strlen(ending));
    }

    tio_settings_push_history(&tab->app->settings, payload);
    if (tab->log_model) tio_log_model_command(tab->log_model, payload, g_get_real_time());
    refresh_history_ui(tab);
    tab->history_cursor = 0;
    g_clear_pointer(&tab->history_draft, g_free);

    tab->history_updating = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(tab->send_entry), "");
    tab->history_updating = FALSE;
}

void on_send_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    send_entry_contents(user_data);
}

void on_send_activate(GtkEntry *entry, gpointer user_data)
{
    (void)entry;
    send_entry_contents(user_data);
}

void on_send_entry_changed(GtkEditable *editable, gpointer user_data)
{
    (void)editable;
    TioTab *tab = user_data;
    if (!tab->history_updating) {
        tab->history_cursor = 0;
    }
}

/* Cursor 0 is the line being typed; 1 is the newest stored entry. */
static void history_navigate(TioTab *tab, gint direction)
{
    GPtrArray *history = tab->app->settings.history;
    if (history->len == 0) {
        return;
    }

    gint cursor = (gint)tab->history_cursor + direction;
    cursor = CLAMP(cursor, 0, (gint)history->len);
    if (cursor == (gint)tab->history_cursor) {
        return;
    }

    if (tab->history_cursor == 0) {
        g_free(tab->history_draft);
        tab->history_draft = g_strdup(gtk_editable_get_text(GTK_EDITABLE(tab->send_entry)));
    }

    const char *text = cursor == 0
                           ? (tab->history_draft != NULL ? tab->history_draft : "")
                           : g_ptr_array_index(history, history->len - (guint)cursor);

    tab->history_updating = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(tab->send_entry), text);
    gtk_editable_set_position(GTK_EDITABLE(tab->send_entry), -1);
    tab->history_updating = FALSE;
    tab->history_cursor = (guint)cursor;
}

gboolean on_send_entry_key(GtkEventControllerKey *controller,
                                  guint keyval,
                                  guint keycode,
                                  GdkModifierType state,
                                  gpointer user_data)
{
    (void)controller;
    (void)keycode;
    TioTab *tab = user_data;

    if ((state & (GDK_CONTROL_MASK | GDK_ALT_MASK)) != 0) {
        return GDK_EVENT_PROPAGATE;
    }
    if (keyval == GDK_KEY_Up) {
        history_navigate(tab, 1);
        return GDK_EVENT_STOP;
    }
    if (keyval == GDK_KEY_Down) {
        history_navigate(tab, -1);
        return GDK_EVENT_STOP;
    }
    return GDK_EVENT_PROPAGATE;
}

void on_history_row_activated(GtkListBox *list, GtkListBoxRow *row, gpointer user_data)
{
    (void)list;
    TioTab *tab = user_data;
    const char *text = g_object_get_data(G_OBJECT(row), "history-text");
    if (text == NULL) {
        return;
    }

    tab->history_updating = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(tab->send_entry), text);
    gtk_editable_set_position(GTK_EDITABLE(tab->send_entry), -1);
    tab->history_updating = FALSE;
    tab->history_cursor = 0;
    gtk_popover_popdown(tab->history_popover);
    gtk_widget_grab_focus(GTK_WIDGET(tab->send_entry));
}

void refresh_history_ui(TioTab *tab)
{
    GtkWidget *child = NULL;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(tab->history_list))) != NULL) {
        gtk_list_box_remove(tab->history_list, child);
    }

    GPtrArray *history = tab->app->settings.history;
    guint shown = MIN(history->len, TIO_GUI_HISTORY_MENU_LIMIT);
    for (guint index = 0; index < shown; ++index) {
        const char *text = g_ptr_array_index(history, history->len - 1 - index);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *label = gtk_label_new(text);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0F);
        tio_dialog_wrap(GTK_LABEL(label));
        gtk_label_set_width_chars(GTK_LABEL(label), 24);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 32);
        gtk_widget_set_margin_top(label, 3);
        gtk_widget_set_margin_bottom(label, 3);
        gtk_widget_set_margin_start(label, 6);
        gtk_widget_set_margin_end(label, 6);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
        g_object_set_data_full(G_OBJECT(row), "history-text", g_strdup(text), g_free);
        gtk_list_box_append(tab->history_list, row);
    }

    gboolean has_history = history->len > 0;
    gtk_widget_set_visible(GTK_WIDGET(tab->history_list), has_history);
    gtk_widget_set_visible(GTK_WIDGET(tab->history_empty_label), !has_history);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->history_clear_button), has_history);
}

void on_history_clear_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;

    tio_settings_clear_history(&tab->app->settings);
    tab->history_cursor = 0;
    g_clear_pointer(&tab->history_draft, g_free);
    refresh_history_ui(tab);
    gtk_popover_popdown(tab->history_popover);

    g_autoptr(GError) error = NULL;
    if (!tio_settings_save(&tab->app->settings, &error)) {
        g_warning("Could not save settings: %s", error->message);
    }
    set_status(tab, _("Send history cleared"));
}

/* ----------------------------------------------------------------- search */

gboolean quick_send_delayed(gpointer data)
{
    TioTab *tab = data;
    tab->quick_send_timer = 0;
    send_payload(tab, tab->quick_pending);
    g_clear_pointer(&tab->quick_pending, g_byte_array_unref);
    return G_SOURCE_REMOVE;
}

void on_quick_button_clicked(GtkButton *button, gpointer user_data)
{
    TioTab *tab = user_data;
    guint stored_index = GPOINTER_TO_UINT(
        g_object_get_data(G_OBJECT(button), "quick-button-index"));
    if (tab->child_pid <= 0 || stored_index == 0) {
        return;
    }

    guint index = stored_index - 1;
    g_autoptr(GError) error = NULL;
    g_autoptr(GByteArray) bytes = tio_payload_build(tab->config.quick_payloads[index],
        tab->config.quick_modes[index] != 0, tab->config.quick_endings[index],
        tab->config.quick_crcs[index], &error);
    if (!bytes) { set_status(tab, error->message); return; }
    if (tio_sequence_runner_active(tab->sequence_runner)) {
        set_status(tab, _("Stop the sequence before sending a quick command"));
        return;
    }
    if (tab->quick_send_timer) {
        set_status(tab, _("A delayed send is pending; disconnect to cancel"));
        return;
    }
    if (tab->config.quick_delays[index]) {
        tab->quick_pending = g_byte_array_ref(bytes);
        tab->quick_send_timer = g_timeout_add(tab->config.quick_delays[index], quick_send_delayed, tab);
        set_status(tab, _("Send scheduled; disconnect to cancel"));
    } else {
        send_payload(tab, bytes);
    }
}

void update_quick_buttons(TioTab *tab)
{
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        GtkButton *button = tab->quick_buttons[index];
        if (button == NULL) {
            continue;
        }
        gtk_button_set_label(button, tab->config.quick_labels[index]);
        gtk_widget_set_tooltip_text(GTK_WIDGET(button),
                                    tab->config.quick_payloads[index]);
        gtk_widget_set_sensitive(GTK_WIDGET(button),
                                 tab->child_pid > 0 &&
                                     (!tab->connection_checked || tab->observed_connected) &&
                                     tab->config.quick_payloads[index][0] != '\0');
    }
}

static void quick_editor_preview(QuickButtonEditor *editor)
{
    gboolean valid = TRUE;
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i) {
        g_autoptr(GError) error = NULL;
        g_autoptr(GByteArray) bytes = tio_payload_build(
            gtk_editable_get_text(GTK_EDITABLE(editor->payload_entries[i])),
            gtk_drop_down_get_selected(editor->modes[i]) == 1,
            gtk_drop_down_get_selected(editor->endings[i]),
            gtk_drop_down_get_selected(editor->crcs[i]), &error);
        g_autofree gchar *preview = bytes ? tio_payload_preview(bytes) : g_strdup(error->message);
        gtk_label_set_text(editor->previews[i], preview);
        if (!bytes) valid = FALSE;
    }
    gtk_widget_set_sensitive(editor->save, valid);
    if (editor->export_button) gtk_widget_set_sensitive(editor->export_button, valid);
}

static void quick_text_changed(GtkEditable *entry, gpointer data)
{
    (void)entry;
    quick_editor_preview(data);
}

static void quick_option_changed(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)object; (void)spec;
    quick_editor_preview(data);
}

static void quick_insert_control(GtkButton *button, gpointer data)
{
    QuickButtonEditor *editor = data;
    guint row = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "row"));
    const char *escaped = g_object_get_data(G_OBJECT(button), "escaped");
    const char *hex = g_object_get_data(G_OBJECT(button), "hex");
    GtkEditable *entry = GTK_EDITABLE(editor->payload_entries[row]);
    int start, end;
    if (gtk_editable_get_selection_bounds(entry, &start, &end))
        gtk_editable_delete_text(entry, start, end);
    int position = gtk_editable_get_position(entry);
    const char *insert = gtk_drop_down_get_selected(editor->modes[row]) ? hex : escaped;
    gtk_editable_insert_text(entry, insert, -1, &position);
    gtk_editable_set_position(entry, position);
    gtk_widget_grab_focus(GTK_WIDGET(entry));
}

static void quick_editor_capture(QuickButtonEditor *editor, TioSessionConfig *config)
{
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i) {
        g_free(config->quick_labels[i]);
        g_free(config->quick_payloads[i]);
        config->quick_labels[i] = g_strdup(gtk_editable_get_text(GTK_EDITABLE(editor->label_entries[i])));
        config->quick_payloads[i] = g_strdup(gtk_editable_get_text(GTK_EDITABLE(editor->payload_entries[i])));
        config->quick_modes[i] = gtk_drop_down_get_selected(editor->modes[i]);
        config->quick_endings[i] = gtk_drop_down_get_selected(editor->endings[i]);
        config->quick_crcs[i] = gtk_drop_down_get_selected(editor->crcs[i]);
        config->quick_delays[i] = (guint)gtk_spin_button_get_value_as_int(editor->delays[i]);
    }
}

static void quick_file_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWindow) window = data;
    QuickButtonEditor *editor = g_object_get_data(G_OBJECT(window), "quick-editor");
    gboolean exporting = GPOINTER_TO_INT(g_object_get_data(source, "exporting"));
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = exporting ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error)
                                    : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!gtk_widget_get_visible(GTK_WIDGET(window))) return;
    if (!file) {
        if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
            gtk_label_set_text(editor->file_status, error->message);
        return;
    }
    g_autofree gchar *path = g_file_get_path(file);
    if (!path) { gtk_label_set_text(editor->file_status, _("Choose a local file")); return; }
    TioSessionConfig config;
    tio_session_config_init(&config);
    if (exporting) {
        quick_editor_capture(editor, &config);
        gsize length = 0;
        g_autofree gchar *text = tio_quick_presets_encode(&config, &length);
        if (g_file_set_contents(path, text, (gssize)length, &error))
            gtk_label_set_text(editor->file_status, _("Button group exported"));
    } else {
        /* Bound the read before parsing even when the selected file is huge. */
        g_autoptr(GFileInputStream) stream = g_file_read(file, NULL, &error);
        g_autofree gchar *text = g_malloc(1024 * 1024 + 1);
        gsize length = 0;
        if (stream && g_input_stream_read_all(G_INPUT_STREAM(stream), text, 1024 * 1024 + 1,
                                             &length, NULL, &error) &&
            tio_quick_presets_decode(&config, text, length, &error)) {
            for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i) {
                gtk_editable_set_text(GTK_EDITABLE(editor->label_entries[i]), config.quick_labels[i]);
                gtk_editable_set_text(GTK_EDITABLE(editor->payload_entries[i]), config.quick_payloads[i]);
                gtk_drop_down_set_selected(editor->modes[i], config.quick_modes[i]);
                gtk_drop_down_set_selected(editor->endings[i], config.quick_endings[i]);
                gtk_drop_down_set_selected(editor->crcs[i], config.quick_crcs[i]);
                gtk_spin_button_set_value(editor->delays[i], config.quick_delays[i]);
            }
            gtk_label_set_text(editor->file_status, _("Button group loaded; Save to apply"));
        }
    }
    if (error) gtk_label_set_text(editor->file_status, error->message);
    tio_session_config_clear(&config);
}

static void quick_file_clicked(GtkButton *button, gpointer data)
{
    QuickButtonEditor *editor = data;
    gboolean exporting = GTK_WIDGET(button) == editor->export_button;
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    g_object_set_data(G_OBJECT(dialog), "exporting", GINT_TO_POINTER(exporting));
    if (exporting) {
        gtk_file_dialog_set_initial_name(dialog, "quick-buttons.ini");
        gtk_file_dialog_save(dialog, GTK_WINDOW(editor->window), NULL, quick_file_finished,
                             g_object_ref(editor->window));
    } else {
        gtk_file_dialog_open(dialog, GTK_WINDOW(editor->window), NULL, quick_file_finished,
                             g_object_ref(editor->window));
    }
}

static void on_quick_editor_save(GtkButton *button, gpointer user_data)
{
    (void)button;
    QuickButtonEditor *editor = user_data;
    TioSessionConfig *session = &editor->tab->config;

    quick_editor_capture(editor, session);
    capture_all_settings(editor->tab);
    update_quick_buttons(editor->tab);

    g_autoptr(GError) error = NULL;
    if (!tio_settings_save(&editor->tab->app->settings, &error)) {
        gtk_label_set_text(editor->file_status, error->message);
        return;
    }
    gtk_window_destroy(GTK_WINDOW(editor->window));
}

static void on_quick_editor_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    QuickButtonEditor *editor = user_data;
    gtk_window_destroy(GTK_WINDOW(editor->window));
}

void on_customize_quick_buttons(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;
    if (tab->quick_window) { gtk_window_present(GTK_WINDOW(tab->quick_window)); return; }
    QuickButtonEditor *editor = g_new0(QuickButtonEditor, 1);
    editor->tab = tab;
    editor->window = gtk_window_new();
    tab->quick_window = editor->window;
    g_object_add_weak_pointer(G_OBJECT(editor->window), (gpointer *)&tab->quick_window);
    gtk_window_set_title(GTK_WINDOW(editor->window), _("Customize quick buttons"));
    gtk_window_set_transient_for(GTK_WINDOW(editor->window), GTK_WINDOW(tab->app->window));
    gtk_window_set_modal(GTK_WINDOW(editor->window), TRUE);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(editor->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(editor->window), 980, 620);
    g_object_set_data_full(G_OBJECT(editor->window), "quick-editor", editor, g_free);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), root);
    gtk_window_set_child(GTK_WINDOW(editor->window), scroll);

    GtkWidget *hint = gtk_label_new(_("Payload supports \\r, \\n, \\t, \\e, and \\xNN escapes."));
    tio_dialog_wrap(GTK_LABEL(hint));
    gtk_widget_add_css_class(hint, "tio-caption");
    gtk_box_append(GTK_BOX(root), hint);

    GtkWidget *grid = tio_ui_quick_grid_new(TRUE); gtk_box_append(GTK_BOX(root), grid);
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        TioQuickFieldsUi fields = tio_ui_quick_fields_new(GTK_GRID(grid), index, tab->config.quick_labels[index],
            tab->config.quick_payloads[index], tab->config.quick_modes[index], tab->config.quick_endings[index]);
        editor->label_entries[index] = fields.label; editor->payload_entries[index] = fields.payload;
        editor->modes[index] = fields.mode; editor->endings[index] = fields.ending;
        const char *crcs[] = {_("None"), "CRC-8/SMBUS", "CRC-16/MODBUS (LE)", "CRC-32/ISO-HDLC (LE)", NULL};
        editor->crcs[index] = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(crcs));
        gtk_drop_down_set_selected(editor->modes[index], tab->config.quick_modes[index]);
        gtk_drop_down_set_selected(editor->endings[index], tab->config.quick_endings[index]);
        gtk_drop_down_set_selected(editor->crcs[index], tab->config.quick_crcs[index]);

        gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(editor->crcs[index]), 5, (gint)index * 3 + 1, 1, 1);
        editor->previews[index] = GTK_LABEL(gtk_label_new(""));
        gtk_label_set_xalign(editor->previews[index], 0);
        gtk_label_set_selectable(editor->previews[index], TRUE);
        tio_dialog_wrap(editor->previews[index]);
        gtk_label_set_max_width_chars(editor->previews[index], 48);
        gtk_widget_set_hexpand(GTK_WIDGET(editor->previews[index]), TRUE);
        gtk_widget_add_css_class(GTK_WIDGET(editor->previews[index]), "monospace");
        gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(editor->previews[index]), 1, (gint)index * 3 + 3, 5, 1);
        GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
        const char *names[] = {"CR", "LF", "Tab", "Esc"};
        const char *escapes[] = {"\\r", "\\n", "\\t", "\\e"};
        const char *hex_bytes[] = {" 0D ", " 0A ", " 09 ", " 1B "};
        for (guint k = 0; k < 4; ++k) {
            GtkWidget *insert = gtk_button_new_with_label(names[k]);
            gtk_widget_add_css_class(insert, "tio-macro-key");
            g_object_set_data(G_OBJECT(insert), "row", GUINT_TO_POINTER(index));
            g_object_set_data(G_OBJECT(insert), "escaped", (gpointer)escapes[k]);
            g_object_set_data(G_OBJECT(insert), "hex", (gpointer)hex_bytes[k]);
            g_signal_connect(insert, "clicked", G_CALLBACK(quick_insert_control), editor);
            gtk_box_append(GTK_BOX(controls), insert);
        }
        gtk_grid_attach(GTK_GRID(grid), controls, 2, (gint)index * 3 + 2, 2, 1);
        gtk_grid_attach(GTK_GRID(grid), make_label(_("Delay (ms)")), 4, (gint)index * 3 + 2, 1, 1);
        editor->delays[index] = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0, 60000, 10));
        gtk_editable_set_width_chars(GTK_EDITABLE(editor->delays[index]), 5);
        gtk_spin_button_set_value(editor->delays[index], tab->config.quick_delays[index]);
        gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(editor->delays[index]), 5, (gint)index * 3 + 2, 1, 1);
    }

    GtkWidget *actions = tio_dialog_bank();
    gtk_widget_set_halign(actions, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label(_("Cancel"));
    GtkWidget *save = gtk_button_new_with_label(_("Save"));
    gtk_widget_add_css_class(save, "suggested-action");
    tio_dialog_bank_append(actions, cancel);
    tio_dialog_bank_append(actions, save);
    gtk_box_append(GTK_BOX(root), actions);

    editor->file_status = GTK_LABEL(gtk_label_new(""));
    gtk_label_set_wrap(editor->file_status, TRUE);
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(editor->file_status));
    GtkWidget *import_button = gtk_button_new_with_label(_("Import button group…"));
    editor->export_button = gtk_button_new_with_label(_("Export button group…"));
    gtk_flow_box_insert(GTK_FLOW_BOX(actions), editor->export_button, 0);
    gtk_flow_box_insert(GTK_FLOW_BOX(actions), import_button, 0);
    g_signal_connect(import_button, "clicked", G_CALLBACK(quick_file_clicked), editor);
    g_signal_connect(editor->export_button, "clicked", G_CALLBACK(quick_file_clicked), editor);
    editor->save = save;
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i) {
        g_signal_connect(editor->payload_entries[i], "changed", G_CALLBACK(quick_text_changed), editor);
        g_signal_connect(editor->modes[i], "notify::selected", G_CALLBACK(quick_option_changed), editor);
        g_signal_connect(editor->endings[i], "notify::selected", G_CALLBACK(quick_option_changed), editor);
        g_signal_connect(editor->crcs[i], "notify::selected", G_CALLBACK(quick_option_changed), editor);
    }
    quick_editor_preview(editor);
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_quick_editor_cancel), editor);
    g_signal_connect(save, "clicked", G_CALLBACK(on_quick_editor_save), editor);
    gtk_window_present(GTK_WINDOW(editor->window));
}

/* ---------------------------------------------------------- send sequences */
