/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* Instructions stay visible after typing and can wrap independently of the
 * single-line entry. Source IDs also support live translation in both UIs. */
static void sequence_entry_hint(GtkWidget *box, GtkEntry *entry, const char *text, const char *id)
{
    GtkWidget *hint = gtk_label_new(text);
    g_object_set_data(G_OBJECT(hint), "i18n-label", (gpointer)id);
    tio_dialog_wrap(GTK_LABEL(hint));
    gtk_label_set_wrap_mode(GTK_LABEL(hint), PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_accessible_update_relation(GTK_ACCESSIBLE(entry),
        GTK_ACCESSIBLE_RELATION_LABELLED_BY, hint, NULL,
        GTK_ACCESSIBLE_RELATION_DESCRIBED_BY, hint, NULL, -1);
    gtk_box_append(GTK_BOX(box), hint);
}

static void sequence_row_action(GtkButton *button, gpointer data)
{
    SequenceEditor *editor = data;
    SequenceRow *row = g_object_get_data(G_OBJECT(button), "row");
    gint direction = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "direction"));
    guint index;
    if (!g_ptr_array_find(editor->rows, row, &index)) return;
    if (!direction) {
        gtk_box_remove(editor->rows_box, row->box);
        g_ptr_array_remove_index(editor->rows, index);
        return;
    }
    if ((direction < 0 && index == 0) || (direction > 0 && index + 1 == editor->rows->len)) return;
    guint other = direction < 0 ? index - 1 : index + 1;
    gpointer temporary = g_ptr_array_index(editor->rows, other);
    g_ptr_array_index(editor->rows, other) = row;
    g_ptr_array_index(editor->rows, index) = temporary;
    GtkWidget *previous = NULL;
    for (guint i = 0; i < editor->rows->len; ++i) {
        SequenceRow *item = g_ptr_array_index(editor->rows, i);
        gtk_box_reorder_child_after(editor->rows_box, item->box, previous);
        previous = item->box;
    }
}

static void sequence_add_row(SequenceEditor *editor, const TioSequenceStep *step)
{
    if (editor->rows->len >= 256) return;
    SequenceRow *row = g_new0(SequenceRow, 1);
    row->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(row->box, "tio-panel-strip");
    GtkWidget *options = tio_adaptive_wrap_box_new(6);
    row->payload = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(row->payload), TRUE);
    const char *modes[] = {_("Text"), _("HEX"), NULL};
    const char *endings[] = {_("None"), _("LF"), _("CR"), _("CRLF"), NULL};
    const char *crcs[] = {_("None"), _("CRC-8"), _("CRC-16/MODBUS"), _("CRC-32"), _("Sum8"), _("XOR"), NULL};
    row->mode = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(modes));
    tio_adaptive_dropdown_configure(row->mode, FALSE);
    row->ending = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(endings));
    tio_adaptive_dropdown_configure(row->ending, FALSE);
    row->crc = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(crcs));
    tio_adaptive_dropdown_configure(row->crc, FALSE);
    row->delay = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0, 60000, 10));
    gtk_editable_set_width_chars(GTK_EDITABLE(row->delay), 5);
    gtk_widget_set_tooltip_text(GTK_WIDGET(row->delay), _("Delay after sending (ms)"));
    sequence_entry_hint(row->box, row->payload, _("Payload (text escapes or HEX)"), "Payload (text escapes or HEX)");
    gtk_box_append(GTK_BOX(row->box), GTK_WIDGET(row->payload));
    gtk_box_append(GTK_BOX(row->box), options);
    tio_adaptive_wrap_box_append(options, GTK_WIDGET(row->mode));
    tio_adaptive_wrap_box_append(options, GTK_WIDGET(row->ending));
    tio_adaptive_wrap_box_append(options, GTK_WIDGET(row->crc));
    tio_adaptive_wrap_box_append(options, GTK_WIDGET(row->delay));
    const char *icons[] = {"go-up-symbolic", "go-down-symbolic", "edit-delete-symbolic"};
    const char *tips[] = {_("Move step up"), _("Move step down"), _("Remove step")};
    const gint directions[] = {-1, 1, 0};
    for (guint i = 0; i < 3; ++i) {
        GtkWidget *action = gtk_button_new_from_icon_name(icons[i]);
        gtk_widget_set_tooltip_text(action, tips[i]);
        g_object_set_data(G_OBJECT(action), "row", row);
        g_object_set_data(G_OBJECT(action), "direction", GINT_TO_POINTER(directions[i]));
        g_signal_connect(action, "clicked", G_CALLBACK(sequence_row_action), editor);
        tio_adaptive_wrap_box_append(options, action);
    }
    row->expect = GTK_ENTRY(gtk_entry_new());
    gtk_widget_set_hexpand(GTK_WIDGET(row->expect), TRUE);
    sequence_entry_hint(row->box, row->expect, _("Expect pattern (optional)"), "Expect pattern (optional)");
    gtk_box_append(GTK_BOX(row->box), GTK_WIDGET(row->expect));
    GtkWidget *wait = tio_adaptive_wrap_box_new(6);
    const char *expects[] = {_("No expect"), _("Literal"), _("Regex"), NULL};
    const char *timeouts[] = {_("Abort on timeout"), _("Continue on timeout"), NULL};
    row->expect_mode = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(expects));
    tio_adaptive_dropdown_configure(row->expect_mode, FALSE);
    row->timeout_action = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(timeouts));
    tio_adaptive_dropdown_configure(row->timeout_action, FALSE);
    row->timeout = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(1, 60000, 100));
    gtk_spin_button_set_value(row->timeout, 1000);
    gtk_widget_set_tooltip_text(GTK_WIDGET(row->timeout), _("Expect timeout (ms)"));
    tio_adaptive_wrap_box_append(wait, GTK_WIDGET(row->expect_mode));
    tio_adaptive_wrap_box_append(wait, GTK_WIDGET(row->timeout));
    tio_adaptive_wrap_box_append(wait, GTK_WIDGET(row->timeout_action));
    gtk_box_append(GTK_BOX(row->box), wait);
    if (step) {
        gtk_editable_set_text(GTK_EDITABLE(row->payload), step->payload);
        gtk_drop_down_set_selected(row->mode, step->mode);
        gtk_drop_down_set_selected(row->ending, step->ending);
        gtk_drop_down_set_selected(row->crc, step->crc);
        gtk_spin_button_set_value(row->delay, step->delay_ms);
        gtk_editable_set_text(GTK_EDITABLE(row->expect), step->expect ? step->expect : "");
        gtk_drop_down_set_selected(row->expect_mode, step->expect_mode);
        gtk_spin_button_set_value(row->timeout, step->timeout_ms ? step->timeout_ms : 1000);
        gtk_drop_down_set_selected(row->timeout_action, step->timeout_continue);
    } else gtk_spin_button_set_value(row->delay, 100);
    gtk_box_append(editor->rows_box, row->box);
    g_ptr_array_add(editor->rows, row);
}

static TioSequence *sequence_capture(SequenceEditor *editor)
{
    TioSequence *sequence = tio_sequence_new(gtk_editable_get_text(GTK_EDITABLE(editor->name)));
    sequence->repeat_count = gtk_check_button_get_active(editor->loop) ? 0 :
        (guint)gtk_spin_button_get_value_as_int(editor->repeat);
    for (guint i = 0; i < editor->rows->len; ++i) {
        SequenceRow *row = g_ptr_array_index(editor->rows, i);
        tio_sequence_add(sequence, gtk_editable_get_text(GTK_EDITABLE(row->payload)),
            gtk_drop_down_get_selected(row->mode), gtk_drop_down_get_selected(row->ending),
            gtk_drop_down_get_selected(row->crc), (guint)gtk_spin_button_get_value_as_int(row->delay));
        TioSequenceStep *step = g_ptr_array_index(sequence->steps, i);
        step->expect = g_strdup(gtk_editable_get_text(GTK_EDITABLE(row->expect)));
        step->expect_mode = gtk_drop_down_get_selected(row->expect_mode);
        step->timeout_ms = (guint)gtk_spin_button_get_value_as_int(row->timeout);
        step->timeout_continue = gtk_drop_down_get_selected(row->timeout_action) != 0;
    }
    g_autoptr(GError) error = NULL;
    if (!tio_sequence_validate(sequence, &error)) {
        gtk_label_set_text(editor->status, error->message);
        tio_sequence_free(sequence);
        return NULL;
    }
    return sequence;
}
