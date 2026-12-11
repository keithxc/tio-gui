/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_display.h"
#include "desktop_internal.h"
#include "console_search.h"
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

static void update_search_regex(TioTab *tab)
{
    const char *text = gtk_editable_get_text(GTK_EDITABLE(tab->search_entry));
    if (text == NULL || text[0] == '\0') {
        vte_terminal_search_set_regex(tab->terminal, NULL, 0);
        gtk_widget_remove_css_class(GTK_WIDGET(tab->search_entry), "error");
        g_clear_pointer(&tab->search_pattern, g_free);
        return;
    }

    g_autofree gchar *pattern = gtk_toggle_button_get_active(tab->search_regex_toggle)
                                    ? g_strdup(text)
                                    : g_regex_escape_string(text, -1);
    guint32 flags = PCRE2_MULTILINE | PCRE2_UTF | PCRE2_NO_UTF_CHECK;
    if (!gtk_toggle_button_get_active(tab->search_case_toggle)) {
        flags |= PCRE2_CASELESS;
    }

    /* Installing a regex restarts VTE's search from the current view, so an
       unchanged pattern has to be left alone for Find next to keep advancing. */
    if (flags == tab->search_flags && g_strcmp0(pattern, tab->search_pattern) == 0 &&
        vte_terminal_search_get_regex(tab->terminal) != NULL) {
        return;
    }

    g_autoptr(GError) error = NULL;
    g_autofree gchar *bounded = g_strconcat("(*LIMIT_MATCH=10000)(*LIMIT_DEPTH=100)", pattern, NULL);
    VteRegex *regex = strlen(pattern) <= 4096
        ? vte_regex_new_for_search(bounded, -1, flags, &error) : NULL;
    if (!regex && !error) g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                                             _("Search pattern is too long"));
    if (regex == NULL) {
        vte_terminal_search_set_regex(tab->terminal, NULL, 0);
        g_clear_pointer(&tab->search_pattern, g_free);
        gtk_widget_add_css_class(GTK_WIDGET(tab->search_entry), "error");
        g_autofree gchar *message =
            g_strdup_printf(_("Invalid search pattern: %s"), error->message);
        set_status(tab, message);
        return;
    }

    gtk_widget_remove_css_class(GTK_WIDGET(tab->search_entry), "error");
    vte_terminal_search_set_regex(tab->terminal, regex, 0);
    vte_terminal_search_set_wrap_around(tab->terminal, TRUE);
    vte_regex_unref(regex);
    g_free(tab->search_pattern);
    tab->search_pattern = g_steal_pointer(&pattern);
    tab->search_flags = flags;
}

void search_run(TioTab *tab, gboolean forward, gboolean reset)
{
    if (!tab->terminal || !tab->highlight_view) return;
    const char *query = gtk_editable_get_text(GTK_EDITABLE(tab->search_entry));
    g_autofree gchar *key = g_strdup_printf("%d:%d:%d:%s",
        gtk_check_button_get_active(tab->highlight_toggle),
        gtk_toggle_button_get_active(tab->search_case_toggle),
        gtk_toggle_button_get_active(tab->search_regex_toggle), query);
    if (!reset && g_strcmp0(key, tab->search_query_key)) reset = TRUE;
    g_free(tab->search_query_key); tab->search_query_key = g_strdup(key);
    gtk_label_set_text(tab->search_feedback, "");
    GtkTextView *display_view = desktop_display_active_view(tab);
    if (display_view) {
        if (*query) {
            tab->highlight_follow = FALSE;
            stop_highlight_scroll(tab);
            update_scroll_button(tab);
        }
        tio_console_search(display_view, query,
            gtk_toggle_button_get_active(tab->search_case_toggle),
            gtk_toggle_button_get_active(tab->search_regex_toggle), forward, reset,
            tab->search_feedback, GTK_WIDGET(tab->search_entry));
        return;
    }
    if (reset) {
        vte_terminal_search_set_regex(tab->terminal, NULL, 0);
        g_clear_pointer(&tab->search_pattern, g_free);
    }
    update_search_regex(tab);
    if (vte_terminal_search_get_regex(tab->terminal) == NULL) {
        if (*query) gtk_label_set_text(tab->search_feedback, _("Invalid search pattern"));
        return;
    }
    gboolean found = forward ? vte_terminal_search_find_next(tab->terminal)
                             : vte_terminal_search_find_previous(tab->terminal);
    gtk_label_set_text(tab->search_feedback, found ? _("Match found") : _("No matches"));
}

static gboolean refresh_search_matches(gpointer data)
{
    TioTab *tab = data; tab->search_refresh = 0;
    GtkTextView *view = desktop_display_active_view(tab);
    if (gtk_search_bar_get_search_mode(tab->search_bar) && view) {
        tio_console_search(view,
            gtk_editable_get_text(GTK_EDITABLE(tab->search_entry)),
            gtk_toggle_button_get_active(tab->search_case_toggle),
            gtk_toggle_button_get_active(tab->search_regex_toggle), TRUE, TIO_SEARCH_REFRESH,
            tab->search_feedback, GTK_WIDGET(tab->search_entry));
    }
    return G_SOURCE_REMOVE;
}

void on_search_buffer_changed(GtkTextBuffer *buffer, gpointer data)
{
    (void)buffer; TioTab *tab = data;
    if (!tab->search_disposed && !tab->search_refresh && gtk_search_bar_get_search_mode(tab->search_bar) &&
        *gtk_editable_get_text(GTK_EDITABLE(tab->search_entry)))
        tab->search_refresh = g_timeout_add(250, refresh_search_matches, tab);
}

void search_step(TioTab *tab, gboolean forward)
{
    search_run(tab, forward, FALSE);
}

void on_search_changed(GtkSearchEntry *entry, gpointer user_data)
{
    (void)entry;
    TioTab *tab = user_data;
    if (!gtk_search_bar_get_search_mode(tab->search_bar)) return;
    const char *query = gtk_editable_get_text(GTK_EDITABLE(tab->search_entry));
    g_autofree gchar *key = g_strdup_printf("%d:%d:%d:%s",
        gtk_check_button_get_active(tab->highlight_toggle),
        gtk_toggle_button_get_active(tab->search_case_toggle),
        gtk_toggle_button_get_active(tab->search_regex_toggle), query);
    if (g_strcmp0(key, tab->search_query_key)) search_run(tab, TRUE, TRUE);
}

gboolean on_search_key(GtkEventControllerKey *controller, guint key,
                              guint code, GdkModifierType state, gpointer data)
{
    (void)controller; (void)code;
    if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_F3) {
        search_step(data, !(state & GDK_SHIFT_MASK));
        return TRUE;
    }
    return FALSE;
}

void on_search_next(GtkButton *button, gpointer user_data)
{
    (void)button;
    search_step(user_data, TRUE);
}

void on_search_previous(GtkButton *button, gpointer user_data)
{
    (void)button;
    search_step(user_data, FALSE);
}

void on_search_activate(GtkSearchEntry *entry, gpointer user_data)
{
    (void)entry;
    search_step(user_data, TRUE);
}

void on_search_option_toggled(GtkToggleButton *button, gpointer user_data)
{
    (void)button;
    search_run(user_data, TRUE, TRUE);
}

void on_search_stopped(GtkSearchEntry *entry, gpointer user_data)
{
    (void)entry;
    TioTab *tab = user_data;
    gtk_search_bar_set_search_mode(tab->search_bar, FALSE);
    tio_console_search(tab->highlight_view, "", FALSE, FALSE, TRUE, TRUE,
                       tab->search_feedback, GTK_WIDGET(tab->search_entry));
    vte_terminal_search_set_regex(tab->terminal, NULL, 0);
    focus_log_view(tab);
}

void on_search_visibility(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)object; (void)spec; TioTab *tab = data;
    if (!gtk_search_bar_get_search_mode(tab->search_bar) && tab->highlight_view) {
        g_clear_handle_id(&tab->search_refresh, g_source_remove);
        tio_console_search(tab->highlight_view, "", FALSE, FALSE, TRUE, TRUE,
                           tab->search_feedback, GTK_WIDGET(tab->search_entry));
        vte_terminal_search_set_regex(tab->terminal, NULL, 0);
        g_clear_pointer(&tab->search_query_key, g_free);
        focus_log_view(tab);
    }
}

/* ------------------------------------------------------------- autoscroll */

void apply_console_fonts(TioApp *app)
{
    for (guint i = 0; i < app->tabs->len; i++) {
        TioTab *tab = g_ptr_array_index(app->tabs, i);
        guint size = CLAMP(app->settings.font_size, 6, 40);
        PangoFontDescription *font = pango_font_description_from_string("Monospace");
        pango_font_description_set_size(font, (gint)size * PANGO_SCALE);
        vte_terminal_set_font(tab->terminal, font);
        pango_font_description_free(font);
        tio_console_font(GTK_WIDGET(tab->highlight_view), size);
    }
}
