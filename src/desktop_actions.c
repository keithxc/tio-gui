/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"

static void action_clear_terminal(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    if (tab == NULL) {
        return;
    }
    vte_terminal_reset(tab->terminal, TRUE, TRUE);
    stop_highlight_scroll(tab);
    tio_highlighter_clear(tab->highlighter);
}

static void action_copy(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    if (tab == NULL) {
        return;
    }
    if (gtk_check_button_get_active(tab->highlight_toggle)) {
        gtk_text_buffer_copy_clipboard(gtk_text_view_get_buffer(tab->highlight_view),
                                       gtk_widget_get_clipboard(GTK_WIDGET(tab->highlight_view)));
    } else {
        vte_terminal_copy_clipboard_format(tab->terminal, VTE_FORMAT_TEXT);
    }
}

static void action_paste(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    if (tab == NULL) {
        return;
    }
    vte_terminal_paste_clipboard(tab->terminal);
}

static void action_connect(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    if (tab == NULL) {
        return;
    }
    if (tab->child_pid <= 0) {
        connect_tio(tab);
    }
}

static void action_disconnect(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    if (app->active != NULL) {
        disconnect_tio(app->active);
    }
}

static void action_search(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    if (tab == NULL) {
        return;
    }

    gtk_search_bar_set_search_mode(tab->search_bar, TRUE);
    gtk_widget_grab_focus(GTK_WIDGET(tab->search_entry));
    gtk_editable_select_region(GTK_EDITABLE(tab->search_entry), 0, -1);
    search_run(tab, TRUE, TRUE);
}

static void action_search_direction(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)parameter; TioApp *app = data;
    if (!app->active) return;
    gtk_search_bar_set_search_mode(app->active->search_bar, TRUE);
    search_step(app->active, g_str_equal(g_action_get_name(G_ACTION(action)), "search-next"));
}

static void action_select_tab(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    (void)action;
    TioApp *app = data;
    gint page = g_variant_get_int32(parameter);
    if (page >= 0 && page < gtk_notebook_get_n_pages(app->notebook))
        gtk_notebook_set_current_page(app->notebook, page);
}

void install_shortcuts(GtkApplication *application, TioApp *app)
{
    static const GActionEntry entries[] = {
        {.name = "clear-terminal", .activate = action_clear_terminal},
        {.name = "copy", .activate = action_copy},
        {.name = "paste", .activate = action_paste},
        {.name = "connect", .activate = action_connect},
        {.name = "disconnect", .activate = action_disconnect},
        {.name = "search", .activate = action_search},
        {.name = "search-next", .activate = action_search_direction},
        {.name = "search-previous", .activate = action_search_direction},
        {.name = "select-tab", .activate = action_select_tab, .parameter_type = "i"},
        {.name = "new-tab", .activate = action_new_tab},
        {.name = "close-tab", .activate = action_close_tab},
        {.name = "next-tab", .activate = action_next_tab},
        {.name = "previous-tab", .activate = action_previous_tab},
    };
    g_action_map_add_action_entries(G_ACTION_MAP(app->window),
                                    entries,
                                    G_N_ELEMENTS(entries),
                                    app);

    for (guint i = 0; i < 9; ++i) {
        g_autofree gchar *action = g_strdup_printf("win.select-tab(%u)", i);
        g_autofree gchar *key = g_strdup_printf("<Alt>%u", i + 1);
        const char *keys[] = {key, NULL};
        gtk_application_set_accels_for_action(application, action, keys);
    }

    /* Only Shift-modified control combinations and the function keys are
       claimed, so plain Ctrl-C and friends still reach the serial device. */
    static const struct {
        const char *action;
        const char *accelerator;
    } accelerators[] = {
        {"win.clear-terminal", "<Control><Shift>l"},
        {"win.copy", "<Control><Shift>c"},
        {"win.paste", "<Control><Shift>v"},
        {"win.search", "<Control><Shift>f"},
        {"win.search-next", "F3"},
        {"win.search-previous", "<Shift>F3"},
        {"win.connect", "F5"},
        {"win.disconnect", "F6"},
        {"win.new-tab", "<Control>t"},
        {"win.close-tab", "<Control>w"},
        {"win.next-tab", "<Control>Page_Down"},
        {"win.previous-tab", "<Control>Page_Up"},
    };
    for (gsize index = 0; index < G_N_ELEMENTS(accelerators); ++index) {
        const char *keys[] = {accelerators[index].accelerator, NULL};
        gtk_application_set_accels_for_action(application, accelerators[index].action, keys);
    }
}

/* ------------------------------------------------------------------- exit */
