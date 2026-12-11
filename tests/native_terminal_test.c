/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_terminal.h"
static void output(const char *bytes, gsize length, gpointer data) { g_string_append_len(data, bytes, length); }
static void spin(void) { gint64 end = g_get_monotonic_time()+100000; while(g_get_monotonic_time()<end) { while(g_main_context_iteration(NULL,FALSE)) {} g_usleep(1000); } }
static gchar *contents(TioNativeTerminal *t)
{
    tio_terminal_render(t, TRUE); spin(); GtkTextBuffer *b=gtk_text_view_get_buffer(tio_terminal_view(t)); GtkTextIter a,z;
    gtk_text_buffer_get_bounds(b,&a,&z); return gtk_text_buffer_get_text(b,&a,&z,FALSE);
}
static void feed(TioNativeTerminal *t,const char *text) { tio_terminal_feed(t,(const guint8 *)text,strlen(text)); }
static GtkWidget *paste_button(GtkWidget *widget)
{
    if (GTK_IS_BUTTON(widget) && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(widget)), "Paste")) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *button = paste_button(child); if (button) return button;
    }
    return NULL;
}
static void confirm_paste(GtkWindow *parent)
{
    spin(); GListModel *windows = gtk_window_get_toplevels();
    g_autoptr(GtkWidget) button = NULL;
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        g_autoptr(GtkWindow) window = g_list_model_get_item(windows, i);
        if (gtk_window_get_transient_for(window) != parent) continue;
        GtkWidget *found = paste_button(GTK_WIDGET(window));
        if (found) { button = g_object_ref(found); break; }
    }
    g_assert_nonnull(button); g_signal_emit_by_name(button, "clicked"); spin();
}
static guint64 connection_generation = 1;
static gboolean connected = TRUE;
static gboolean paste_current(guint64 generation, gpointer data)
{ (void)data; return connected && generation == connection_generation; }
int main(int argc,char **argv)
{
    g_test_init(&argc,&argv,NULL); gtk_init();
    GString *sent=g_string_new(NULL); TioNativeTerminal *t=tio_terminal_new(output,sent);
    /* Without a parent for confirmation, a non-bracketed multiline paste sends nothing. */
    tio_terminal_paste(t,"first\nsecond"); g_assert_cmpuint(sent->len,==,0);
    GtkWindow *window=GTK_WINDOW(gtk_window_new()); gtk_window_set_default_size(window,800,400);
    GtkWidget *scroll=gtk_scrolled_window_new(); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),GTK_WIDGET(tio_terminal_view(t)));
    gtk_window_set_child(window,scroll); gtk_window_present(window); spin(); tio_terminal_render(t,TRUE);
    feed(t,"\033[2J\033[Hmain\033[2;4H\033[31mRED\033[0m");
    g_autofree gchar *normal=contents(t); g_assert_true(g_str_has_prefix(normal,"main"));g_assert_nonnull(strstr(normal,"   RED"));
    feed(t,"\033[?1049h\033[2J\033[HALT 中文");
    g_autofree gchar *alternate=contents(t);g_assert_true(g_str_has_prefix(alternate,"ALT 中文"));g_assert_null(strstr(alternate,"main"));
    feed(t,"\033[?1049l");g_autofree gchar *restored=contents(t);g_assert_true(g_str_has_prefix(restored,"main"));g_assert_nonnull(strstr(restored,"RED"));
    g_string_truncate(sent,0);feed(t,"\033[?1h");tio_terminal_key(t,GDK_KEY_Up,0);g_assert_cmpstr(sent->str,==,"\033OA");
    g_string_truncate(sent,0);feed(t,"\033[?2004h");tio_terminal_paste(t,"hello 中文");g_assert_cmpstr(sent->str,==,"\033[200~hello 中文\033[201~");
    g_string_truncate(sent,0); tio_terminal_paste(t,"first\nsecond");
    g_assert_cmpstr(sent->str,==,"\033[200~first\nsecond\033[201~");
    /* Ordinary invalid text is rejected before any paste delimiter is emitted. */
    g_string_truncate(sent,0); tio_terminal_paste(t,"invalid\001text"); g_assert_cmpuint(sent->len,==,0);
    tio_terminal_paste(t,"invalid\302\205text"); g_assert_cmpuint(sent->len,==,0);
    /* Exercise the actual alert callback after the target connection changes. */
    feed(t,"\033[?2004l");
    tio_terminal_paste_checked(t,"old\nconfirmation",connection_generation,paste_current);
    ++connection_generation; confirm_paste(window); g_assert_cmpuint(sent->len,==,0);
    tio_terminal_paste_checked(t,"disconnected\nconfirmation",connection_generation,paste_current);
    connected=FALSE; confirm_paste(window); g_assert_cmpuint(sent->len,==,0);
    connected=TRUE;
    tio_terminal_paste_checked(t,"new\nconfirmation",connection_generation,paste_current);
    confirm_paste(window); g_assert_cmpstr(sent->str,==,"new\nconfirmation");
    g_test_message("Multiline confirmations reject old or disconnected targets and preserve normal paste");
    tio_terminal_clear(t); feed(t,"\033[8mprivate\033[0m public");
    g_autofree gchar *concealed=contents(t); g_assert_null(strstr(concealed,"private")); g_assert_nonnull(strstr(concealed,"public"));
    for(guint i=0;i<100;i++) feed(t,"\r\n");
    g_autofree gchar *concealed_history=contents(t); g_assert_null(strstr(concealed_history,"private"));
    /* A public text-view buffer replacement and explicit tag removal stay valid. */
    g_autoptr(GtkTextBuffer) replacement=gtk_text_buffer_new(NULL);
    gtk_text_view_set_buffer(tio_terminal_view(t),replacement); feed(t,"\033[31mnew buffer");
    g_autofree gchar *replaced=contents(t); g_assert_nonnull(strstr(replaced,"new buffer"));
    GtkTextIter tag_iter; gtk_text_buffer_get_end_iter(replacement,&tag_iter);
    gtk_text_iter_backward_char(&tag_iter);
    GSList *tags=gtk_text_iter_get_tags(&tag_iter);
    for(GSList *item=tags;item;item=item->next) gtk_text_tag_table_remove(gtk_text_buffer_get_tag_table(replacement),item->data);
    g_slist_free(tags); feed(t,"x"); tio_terminal_render(t,TRUE);
    tio_terminal_clear(t);
    for(guint i=0;i<1100;i++) {
        g_autofree gchar *style=g_strdup_printf("\033[38;2;%u;%u;0mX",i/256,i%256); feed(t,style);
    }
    feed(t,"\033[8mhidden\033[0m");
    g_autofree gchar *styles=contents(t); g_assert_null(strstr(styles,"hidden"));
    g_assert_cmpint(gtk_text_tag_table_get_size(gtk_text_buffer_get_tag_table(replacement)),<=,1024);
    feed(t,"\033[2J\033[H");for(guint i=0;i<100;i++)feed(t,"scrollback\r\n");
    g_autofree gchar *history=contents(t);g_assert_nonnull(strstr(history,"scrollback"));
    tio_terminal_clear(t);g_autofree gchar *clear=contents(t);g_assert_null(strstr(clear,"scrollback"));
    gtk_window_destroy(window);tio_terminal_free(t);g_string_free(sent,TRUE);
    g_test_message("Terminal cursor, color, alternate screen, UTF-8, scrollback, application keys and bracketed paste passed");return 0;
}
