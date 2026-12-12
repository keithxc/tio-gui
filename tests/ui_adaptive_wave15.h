/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* Shared assertions for shipping widgets. No widget is constructed here. */
static void matrix_w15_reveal(GtkWidget *widget)
{
    g_assert_true(GTK_IS_WIDGET(widget));
    /* Reuse the existing absolute-position scroll assertion; adding relative
     * adjustment deltas can overshoot while GTK queues a new allocation. */
    matrix_reveal_control(widget);
}

static GtkWidget *matrix_w15_label(GtkWidget *root, const char *id)
{
    GtkWidget *widget = matrix_find(root, id, FALSE);
    g_assert_nonnull(widget);
    const char *label = GTK_IS_BUTTON(widget) ? gtk_button_get_label(GTK_BUTTON(widget)) :
        GTK_IS_CHECK_BUTTON(widget) ? gtk_check_button_get_label(GTK_CHECK_BUTTON(widget)) :
        GTK_IS_EXPANDER(widget) ? gtk_expander_get_label(GTK_EXPANDER(widget)) :
        GTK_IS_LABEL(widget) ? gtk_label_get_text(GTK_LABEL(widget)) : NULL;
    g_assert_cmpstr(label, ==, _(id));
    return widget;
}

static GtkWidget *matrix_w15_type(GtkWidget *root, GType type)
{
    if (g_type_is_a(G_OBJECT_TYPE(root), type)) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = matrix_w15_type(c, type);
        if (found) return found;
    }
    return NULL;
}

static void matrix_w15_span(GtkTextView *view, const char *needle, const char *name)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkTextIter begin, end, first, last;
    gtk_text_buffer_get_bounds(buffer, &begin, &end);
    /* The latest occurrence belongs to this cell's PTY write, not an earlier
     * width or the editor's example text. Offsets are UTF-8 characters. */
    g_autofree char *text = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
    const char *match = g_strrstr(text, needle);
    g_assert_nonnull(match);
    int offset = (int)g_utf8_pointer_to_offset(text, match);
    gtk_text_buffer_get_iter_at_offset(buffer, &first, offset);
    gtk_text_buffer_get_iter_at_offset(buffer, &last, offset + (int)g_utf8_strlen(needle, -1));
    GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), name);
    if (!tag) g_error("W15 missing tag '%s' for PTY keyword '%s' on %s", name, needle, G_OBJECT_TYPE_NAME(view));
    /* Rule recoloring can run in bounded idle batches. Do not read stale
     * iterators across main-loop turns: only retain offsets and the buffer. */
    gboolean applied;
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        applied = TRUE;
        gtk_text_buffer_get_iter_at_offset(buffer, &first, offset);
        gtk_text_buffer_get_iter_at_offset(buffer, &last, offset + (int)g_utf8_strlen(needle, -1));
        for (GtkTextIter p = first; gtk_text_iter_compare(&p, &last) < 0; gtk_text_iter_forward_char(&p))
            if (!gtk_text_iter_has_tag(&p, tag)) { applied = FALSE; break; }
        if (!applied) matrix_spin(5);
    } while (!applied && g_get_monotonic_time() < deadline);
    if (!applied) g_error("W15 tag '%s' not applied to PTY keyword '%s' at UTF-8 offset %d", name, needle, offset);
    /* A registered tag alone is insufficient: verify its real visual style. */
    gboolean foreground = FALSE;
    g_object_get(tag, "foreground-set", &foreground, NULL);
    g_assert_true(foreground);
}

static void matrix_w15_same_viewport(GtkWidget *terminal, GtkWindow *window,
                                      const graphene_rect_t *before)
{
    matrix_mapped(terminal);
    graphene_rect_t after;
    g_assert_true(gtk_widget_compute_bounds(terminal, GTK_WIDGET(window), &after));
    g_assert_cmpfloat(after.origin.x, ==, before->origin.x);
    g_assert_cmpfloat(after.origin.y, ==, before->origin.y);
    g_assert_cmpfloat(after.size.width, ==, before->size.width);
    g_assert_cmpfloat(after.size.height, ==, before->size.height);
}

static GtkWidget *matrix_w15_data_widget(GtkWidget *root, const char *key)
{
    if (g_object_get_data(G_OBJECT(root), key)) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = matrix_w15_data_widget(c, key);
        if (found) return found;
    }
    return NULL;
}

/* Save through the real structured editor callback. Presets are enabled by
 * their shipping action; an added row exercises mode, swatch and validation. */
static char *matrix_w15_highlight_editor(GtkWindow *window, TioSettings *settings,
                                         MatrixInspect inspect, gpointer data)
{
    GtkWidget *tools = matrix_find(GTK_WIDGET(window), "Tools", TRUE);
    GtkWidget *menu = matrix_open_menu(tools);
    GtkWidget *entry = matrix_w15_label(menu, "Custom highlight rules…");
    matrix_click(entry);
    matrix_close_popup(menu);
    GtkWidget *dialog = matrix_transient(window, "highlight-editor");
    g_assert_cmpstr(gtk_window_get_title(GTK_WINDOW(dialog)), ==, _("Custom highlight rules"));
    GtkWidget *editor = matrix_w15_data_widget(dialog, "highlight-editor-model");
    g_assert_nonnull(editor);
    GtkWidget *save = matrix_w15_label(dialog, "Validate and save");
    matrix_w15_reveal(matrix_w15_label(editor, "Clear custom rules"));
    matrix_click(matrix_w15_label(editor, "Clear custom rules"));
    matrix_click(matrix_w15_label(editor, "Error / Warning / Ready presets"));
    matrix_click(matrix_w15_label(editor, "Add rule"));
    /* The last real rule row is the one just added. No private Row struct or
     * test-only model injection is needed to edit its production controls. */
    GtkWidget *first = matrix_w15_data_widget(editor, "highlight-rule");
    g_assert_nonnull(first);
    GtkWidget *row = first;
    while (gtk_widget_get_next_sibling(row)) row = gtk_widget_get_next_sibling(row);
    g_assert_nonnull(g_object_get_data(G_OBJECT(row), "highlight-rule"));
    matrix_click(matrix_w15_label(editor, "Add rule"));
    GtkWidget *disposable = gtk_widget_get_next_sibling(row);
    g_assert_nonnull(disposable);
    GtkWidget *remove = matrix_w15_label(disposable, "Remove");
    matrix_w15_reveal(remove);
    matrix_click(remove);
    g_assert_null(gtk_widget_get_next_sibling(row));
    GtkWidget *pattern = matrix_find(row, "Receive keyword or pattern", FALSE);
    GtkWidget *mode = matrix_find(row, "Match mode", FALSE);
    GtkWidget *swatch = matrix_find(row, "Semantic color", FALSE);
    g_assert_true(GTK_IS_ENTRY(pattern));
    g_assert_true(GTK_IS_DROP_DOWN(mode));
    g_assert_true(GTK_IS_DROP_DOWN(swatch));
    GtkStringList *mode_names = GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(mode)));
    g_assert_cmpstr(gtk_string_list_get_string(mode_names, 0), ==, _("Literal substring"));
    g_assert_cmpstr(gtk_string_list_get_string(mode_names, 1), ==, _("Safe ERE"));
    g_assert_cmpstr(gtk_string_list_get_string(mode_names, 2), ==, _("Legacy regex"));
    GtkStringList *swatch_names = GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(swatch)));
    g_assert_cmpstr(gtk_string_list_get_string(swatch_names, 4), ==, _("Boot"));
    g_assert_cmpstr(gtk_entry_get_placeholder_text(GTK_ENTRY(pattern)), ==, _("Receive keyword or pattern"));
    GtkWidget *insensitive = matrix_w15_label(row, "Ignore case");
    GtkWidget *bold = matrix_w15_label(row, "Bold");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(insensitive), TRUE);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(bold), TRUE);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(swatch), 4);
    gtk_editable_set_text(GTK_EDITABLE(pattern), "W15_WATCHDOG");
    matrix_w15_reveal(pattern);
    matrix_dialog(dialog, window, "wave15-highlight-editor", inspect, data);
    g_autofree char *original = g_strdup(settings->highlight_rules);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(mode), 1);
    gtk_editable_set_text(GTK_EDITABLE(pattern), "(");
    matrix_w15_reveal(save);
    matrix_click(save);
    g_assert_cmpstr(settings->highlight_rules, ==, original);
    GtkWidget *feedback = gtk_widget_get_next_sibling(editor);
    g_assert_true(GTK_IS_LABEL(feedback));
    g_assert_cmpuint(strlen(gtk_label_get_text(GTK_LABEL(feedback))), >, 0);
    matrix_w15_reveal(feedback);
    matrix_dialog(dialog, window, "wave15-highlight-invalid", inspect, data);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(mode), 0);
    gtk_editable_set_text(GTK_EDITABLE(pattern), "W15_WATCHDOG");
    matrix_w15_reveal(save);
    matrix_click(save);
    g_autoptr(GKeyFile) rules = g_key_file_new();
    g_assert_true(g_key_file_load_from_data(rules, settings->highlight_rules, strlen(settings->highlight_rules), G_KEY_FILE_NONE, NULL));
    g_assert_true(g_key_file_has_group(rules, "rule:errors"));
    g_assert_true(g_key_file_has_group(rules, "rule:warnings"));
    g_assert_true(g_key_file_has_group(rules, "rule:ready"));
    gsize count;
    g_auto(GStrv) groups = g_key_file_get_groups(rules, &count);
    g_assert_cmpuint(count, ==, 4);
    char *custom = NULL;
    for (guint i = 0; i < count; ++i) {
        g_autofree char *value = g_key_file_get_string(rules, groups[i], "pattern", NULL);
        if (!g_strcmp0(value, "W15_WATCHDOG")) custom = g_strdup(groups[i]);
    }
    g_assert_nonnull(custom);
    GtkWidget *status = matrix_w15_label(dialog, "Saved for all sessions; current receive text is recolored");
    matrix_w15_reveal(status);
    matrix_dialog(dialog, window, "wave15-highlight-saved", inspect, data);
    matrix_close_popup(dialog);
    return custom;
}
