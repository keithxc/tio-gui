/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "dialog_layout.h"
#include <sys/utsname.h>

typedef struct {
    GtkWindow *window;
    GSubprocess *process;
    guint timeout;
} AboutVersion;

void on_github_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    GtkUriLauncher *launcher =
        gtk_uri_launcher_new("https://github.com/keithxc/tio-gui");
    gtk_uri_launcher_launch(launcher, GTK_WINDOW(tab->app->window), NULL, NULL, NULL);
    g_object_unref(launcher);
}

/* -------------------------------------------------------------- diagnostics */
static gchar *build_diagnostics(const char *tio_version)
{
    struct utsname system = {0};
    (void)uname(&system);
    return g_strdup_printf("tio-gui %s\n%s\nGTK %u.%u.%u\nVTE %u.%u.%u\n%s %s (%s)\nLicense: GPL-3.0-only\n",
        TIO_GUI_VERSION, tio_version, gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version(),
        vte_get_major_version(), vte_get_minor_version(), vte_get_micro_version(),
        system.sysname, system.release, system.machine);
}

static void about_set_diagnostics(GtkWindow *window, const char *version)
{
    GtkTextBuffer *buffer = g_object_get_data(G_OBJECT(window), "diagnostic-buffer");
    g_autofree gchar *text = build_diagnostics(version);
    gtk_text_buffer_set_text(buffer, text, -1);
}

static gboolean about_version_timeout(gpointer data)
{
    AboutVersion *check = data;
    check->timeout = 0;
    g_subprocess_force_exit(check->process);
    return G_SOURCE_REMOVE;
}

static void about_version_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    AboutVersion *check = data;
    g_autofree gchar *output = NULL;
    g_autofree gchar *errors = NULL;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &output, &errors, &error);
    if (check->timeout) g_source_remove(check->timeout);
    if (gtk_widget_get_visible(GTK_WIDGET(check->window))) {
        if (ok && g_subprocess_get_successful(check->process) && output && strlen(output) < 1024)
            about_set_diagnostics(check->window, g_strstrip(output));
        else about_set_diagnostics(check->window, _("tio version unavailable"));
    }
    g_object_unref(check->process);
    g_object_unref(check->window);
    g_free(check);
}

static void copy_diagnostics(GtkButton *button, gpointer data)
{
    (void)button;
    GtkWindow *window = data;
    GtkTextBuffer *buffer = g_object_get_data(G_OBJECT(window), "diagnostic-buffer");
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    g_autofree gchar *text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(window)), text);
}

void on_about_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    TioApp *app = data;
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), _("About tio-gui"));
    gtk_window_set_transient_for(GTK_WINDOW(window), GTK_WINDOW(app->window));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 560, 340);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(box, 16); gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16); gtk_widget_set_margin_end(box, 16);
    gtk_window_set_child(GTK_WINDOW(window), box);
    GtkWidget *title = gtk_label_new("tio-gui");
    gtk_widget_add_css_class(title, "title-1");
    gtk_box_append(GTK_BOX(box), title);
    GtkWidget *description = gtk_label_new(_("Serial debugging for embedded development"));
    tio_dialog_wrap(GTK_LABEL(description));
    gtk_box_append(GTK_BOX(box), description);
    GtkWidget *view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    g_object_set_data(G_OBJECT(window), "diagnostic-buffer", buffer);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
    gtk_box_append(GTK_BOX(box), scroll);
    GtkWidget *links = tio_dialog_bank();
    tio_dialog_bank_append(links, gtk_link_button_new_with_label("https://github.com/keithxc/tio-gui", _("GitHub project")));
    tio_dialog_bank_append(links, gtk_link_button_new_with_label("https://www.gnu.org/licenses/gpl-3.0.html", "GPL-3.0-only"));
    GtkWidget *copy = gtk_button_new_with_label(_("Copy diagnostics"));
    tio_dialog_bank_append(links, copy);
    g_signal_connect(copy, "clicked", G_CALLBACK(copy_diagnostics), window);
    gtk_box_append(GTK_BOX(box), links);
    about_set_diagnostics(GTK_WINDOW(window), _("Checking tio version…"));
    tio_adaptive_window_clamp_min(GTK_WINDOW(window));
    gtk_window_present(GTK_WINDOW(window));
    g_autoptr(GError) error = NULL;
    GSubprocess *process = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
                                          &error, "tio", "--version", NULL);
    if (!process) { about_set_diagnostics(GTK_WINDOW(window), _("tio was not found in PATH")); return; }
    AboutVersion *check = g_new0(AboutVersion, 1);
    check->window = g_object_ref(GTK_WINDOW(window));
    check->process = process;
    check->timeout = g_timeout_add_seconds(5, about_version_timeout, check);
    g_subprocess_communicate_utf8_async(process, NULL, NULL, about_version_finished, check);
}
