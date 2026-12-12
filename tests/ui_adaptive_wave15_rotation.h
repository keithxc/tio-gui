/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

static GtkWidget *matrix_w15_pair(GtkWidget *controls, const char *label, GType type)
{
    GtkWidget *caption = matrix_w15_label(controls, label);
    GtkWidget *control = matrix_w15_type(gtk_widget_get_parent(caption), type);
    g_assert_nonnull(control);
    return control;
}

static void matrix_w15_choice(GtkDropDown *control, guint index, const char *text)
{
    GtkStringList *model = GTK_STRING_LIST(gtk_drop_down_get_model(control));
    g_assert_true(GTK_IS_STRING_LIST(model));
    g_assert_cmpstr(gtk_string_list_get_string(model, index), ==, text);
    gtk_drop_down_set_selected(control, index);
    g_assert_cmpuint(gtk_drop_down_get_selected(control), ==, index);
}

static void matrix_w15_rotation(GtkWidget *page, GtkWidget *surface, TioSessionConfig *config,
                                MatrixInspect inspect, gpointer data)
{
    GtkWidget *controls = g_object_get_data(G_OBJECT(page), "log-rotation-controls");
    g_assert_true(GTK_IS_WIDGET(controls));
    /* This marker belongs to Receive log policy, never capture_part_spin or
     * the unrelated capture JSONL controls in the same Recording section. */
    g_assert_nonnull(g_object_get_data(G_OBJECT(controls), "log-rotation-policy"));
    GtkDropDown *size = GTK_DROP_DOWN(matrix_w15_pair(controls, "Rotate log at", GTK_TYPE_DROP_DOWN));
    GtkDropDown *time = GTK_DROP_DOWN(matrix_w15_pair(controls, "Rotate log every", GTK_TYPE_DROP_DOWN));
    GtkSpinButton *keep = GTK_SPIN_BUTTON(matrix_w15_pair(controls, "Keep log files (0=all)", GTK_TYPE_SPIN_BUTTON));
    guint old_size = gtk_drop_down_get_selected(size), old_time = gtk_drop_down_get_selected(time);
    int old_keep = gtk_spin_button_get_value_as_int(keep);
    guint capture_mb = config->capture_part_mb, capture_seconds = config->capture_part_seconds;
    guint capture_keep = config->capture_keep_files, capture_disk = config->capture_disk_mb;
    const char *sizes[] = {_("Off"), "1 MiB", "5 MiB", "10 MiB", "50 MiB"};
    const guint values[] = {0, 1, 5, 10, 50};
    const char *times[] = {_("Off"), _("Hourly"), _("Daily")};
    const guint seconds[] = {0, 3600, 86400};
    for (guint i = 0; i < G_N_ELEMENTS(sizes); ++i) {
        matrix_w15_reveal(GTK_WIDGET(size));
        matrix_w15_choice(size, i, sizes[i]);
        g_assert_cmpuint(config->log_rotate_mb, ==, values[i]);
    }
    for (guint i = 0; i < G_N_ELEMENTS(times); ++i) {
        matrix_w15_reveal(GTK_WIDGET(time));
        matrix_w15_choice(time, i, times[i]);
        g_assert_cmpuint(config->log_rotate_seconds, ==, seconds[i]);
    }
    const guint keeps[] = {0, 1, 1000, 5};
    for (guint i = 0; i < G_N_ELEMENTS(keeps); ++i) {
        matrix_w15_reveal(GTK_WIDGET(keep));
        gtk_spin_button_set_value(keep, keeps[i]);
        g_assert_cmpuint(config->log_keep_files, ==, keeps[i]);
    }
    g_assert_cmpuint(config->capture_part_mb, ==, capture_mb);
    g_assert_cmpuint(config->capture_part_seconds, ==, capture_seconds);
    g_assert_cmpuint(config->capture_keep_files, ==, capture_keep);
    g_assert_cmpuint(config->capture_disk_mb, ==, capture_disk);
    /* Save the actual parent surface so the screenshot proves where these
     * controls live, including at widths where the row wraps. */
    matrix_inspect(surface, "wave15-receive-log-rotation", inspect, data);
    gtk_drop_down_set_selected(size, old_size);
    gtk_drop_down_set_selected(time, old_time);
    gtk_spin_button_set_value(keep, old_keep);
    g_assert_cmpuint(config->log_rotate_mb, ==, values[old_size]);
    g_assert_cmpuint(config->log_rotate_seconds, ==, seconds[old_time]);
    g_assert_cmpuint(config->log_keep_files, ==, (guint)old_keep);
}
