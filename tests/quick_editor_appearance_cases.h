/* SPDX-License-Identifier: GPL-3.0-only */
/* GTK settings and the selected catalog are process-wide. Closing the test
 * window also persists its tabs. Each child starts with its own config root. */
static gboolean in_appearance_subprocess(void)
{
    if (g_test_subprocess()) return TRUE;
    g_test_trap_subprocess(NULL, 60 * G_TIME_SPAN_SECOND, 0);
    g_test_trap_assert_passed();
    return FALSE;
}

/* A settings change must reach tabs that have not been selected again. */
static void check_live_retranslation(void)
{
    if (!in_appearance_subprocess()) return;
    g_assert_true(apply_language("en"));
    g_autoptr(GtkApplication) application = gtk_application_new("io.github.keithxc.tio_gui.translation.tests", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(application), NULL, NULL));
    activate(application, NULL);
    GtkWidget *window = g_object_get_data(G_OBJECT(application), "tio-gui-window");
    TioApp *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    TioTab *first = app->active, *second = tio_app_add_tab(app);
    TioTab *third = tio_app_add_tab(app);
    gtk_notebook_reorder_child(app->notebook, third->content, 0);
    gtk_notebook_set_current_page(app->notebook, 1);
    g_assert_true(app->active == first);
    gtk_drop_down_set_selected(app->language_dropdown, value_index(language_values, "en", 0));
    TioTab *tabs[] = {first, second, third};
    const char *bauds[] = {"12345", "24680", "34567"};
    const char *filenames[] = {"first-{date}.log", "second-{date}.log", "third-{date}.log"};
    for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i) {
        gtk_drop_down_set_selected(tabs[i]->baud_dropdown, TIO_GUI_CUSTOM_BAUD_INDEX);
        gtk_editable_set_text(GTK_EDITABLE(tabs[i]->custom_baud_entry), bauds[i]);
        gtk_drop_down_set_selected(tabs[i]->log_filename_dropdown, TIO_GUI_CUSTOM_LOG_FILENAME_INDEX);
        gtk_editable_set_text(GTK_EDITABLE(tabs[i]->log_file_entry), filenames[i]);
        gtk_drop_down_set_selected(tabs[i]->timestamp_format_dropdown, i ? 4 : 1);
    }
    gtk_drop_down_set_selected(app->theme_dropdown, 1);
    guint count = app->tabs->len;
    gint page = gtk_notebook_get_current_page(app->notebook);
    g_autofree gchar *language_env = g_strdup(g_getenv("LANGUAGE"));
    g_autofree gchar *locale_env = g_strdup(g_getenv("LC_ALL"));
    gtk_drop_down_set_selected(app->language_dropdown, value_index(language_values, "de", 0));
    g_assert_cmpstr(gtk_label_get_text(first->device_label), ==, "Gerät");
    g_assert_cmpstr(gtk_label_get_text(second->device_label), ==, "Gerät");
    g_assert_cmpstr(gtk_label_get_text(third->device_label), ==, "Gerät");
    g_assert_cmpstr(gtk_label_get_text(app->theme_label), ==, "Design");
    g_assert_cmpuint(gtk_drop_down_get_selected(app->theme_dropdown), ==, 1);
    g_assert_cmpuint(gtk_drop_down_get_selected(app->language_dropdown), ==, value_index(language_values, "de", 0));
    for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i) {
        g_assert_cmpuint(gtk_drop_down_get_selected(tabs[i]->baud_dropdown), ==, TIO_GUI_CUSTOM_BAUD_INDEX);
        g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(tabs[i]->custom_baud_entry)), ==, bauds[i]);
        g_assert_cmpuint(gtk_drop_down_get_selected(tabs[i]->log_filename_dropdown), ==, TIO_GUI_CUSTOM_LOG_FILENAME_INDEX);
        g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(tabs[i]->log_file_entry)), ==, filenames[i]);
        g_assert_cmpuint(gtk_drop_down_get_selected(tabs[i]->timestamp_format_dropdown), ==, i ? 4 : 1);
        g_assert_cmpstr(selected_string(tabs[i]->baud_dropdown), ==, "Benutzerdefiniert…");
    }
    g_assert_true(app->active == first);
    g_assert_cmpint(gtk_notebook_get_current_page(app->notebook), ==, page);
    g_assert_cmpuint(app->tabs->len, ==, count);
    g_assert_cmpint(gtk_notebook_get_n_pages(app->notebook), ==, count);
    g_assert_false(app->retranslating);
    g_assert_cmpstr(g_getenv("LANGUAGE"), ==, language_env);
    g_assert_cmpstr(g_getenv("LC_ALL"), ==, locale_env);
    gtk_drop_down_set_selected(app->language_dropdown, value_index(language_values, "en", 0));
    g_assert_cmpstr(gtk_label_get_text(first->device_label), ==, "Device");
    g_assert_cmpstr(gtk_label_get_text(second->device_label), ==, "Device");
    g_assert_cmpstr(gtk_label_get_text(third->device_label), ==, "Device");
    gtk_window_close(GTK_WINDOW(window));
}

static void assert_palette(gboolean dark)
{
    GdkDisplay *display = gdk_display_get_default();
    GtkCssProvider *palette = g_object_get_data(G_OBJECT(display), "tio-palette");
    g_assert_nonnull(palette);
    g_assert_cmpint(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(palette), "tio-mode")), ==, dark ? 2 : 1);
}

static void check_theme_notifications(void)
{
    if (!in_appearance_subprocess()) return;
    GtkSettings *settings = gtk_settings_get_default();
    gboolean prefer_dark;
    g_autofree gchar *theme_name = NULL;
    g_object_get(settings, "gtk-application-prefer-dark-theme", &prefer_dark, "gtk-theme-name", &theme_name, NULL);
    install_css();
    apply_theme("light");
    g_object_set(settings, "gtk-theme-name", "Adwaita-dark", "gtk-application-prefer-dark-theme", TRUE, NULL);
    assert_palette(FALSE);
    apply_theme("dark");
    g_object_set(settings, "gtk-theme-name", "Adwaita", "gtk-application-prefer-dark-theme", FALSE, NULL);
    assert_palette(TRUE);
    apply_theme("system");
    g_object_set(settings, "gtk-theme-name", "Adwaita", "gtk-application-prefer-dark-theme", FALSE, NULL);
    assert_palette(FALSE);
    g_object_set(settings, "gtk-theme-name", "Adwaita-dark", NULL);
    assert_palette(TRUE);
    g_object_set(settings, "gtk-theme-name", "Adwaita", NULL);
    assert_palette(FALSE);
    g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, NULL);
    assert_palette(TRUE);
    g_object_set(settings, "gtk-application-prefer-dark-theme", FALSE, NULL);
    assert_palette(FALSE);
    /* Native OS results stay authoritative even if GTK still reports a dark
       named theme; the next native poll can replace that result. */
    tio_retro_sync_native_palette(FALSE);
    g_object_set(settings, "gtk-theme-name", "Adwaita-dark", "gtk-application-prefer-dark-theme", TRUE, NULL);
    assert_palette(FALSE);
    tio_retro_sync_native_palette(TRUE);
    g_object_set(settings, "gtk-theme-name", "Adwaita", "gtk-application-prefer-dark-theme", FALSE, NULL);
    assert_palette(TRUE);
    apply_theme("system");
    g_object_set(settings, "gtk-theme-name", theme_name, "gtk-application-prefer-dark-theme", prefer_dark, NULL);
    apply_theme("system");
}
