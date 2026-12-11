/* SPDX-License-Identifier: GPL-3.0-only */
#include "../src/modbus_ui.c"
#include <stdlib.h>
#include <string.h>
#include "native_ui_wait.h"
int main(void)
{
    gtk_init();const char *endpoint=g_getenv("TIO_TEST_MODBUS_ENDPOINT");
    g_assert_nonnull(endpoint);
    GtkWidget *parent=gtk_window_new(),*window=tio_modbus_window(GTK_WINDOW(parent),endpoint);
    View *view=g_object_get_data(G_OBJECT(window),"modbus-view");
    g_assert_false(gtk_widget_get_visible(view->echo_options));
    for (guint function = 4; function <= 5; function++) {
        gtk_drop_down_set_selected(view->function, function);
        g_assert_true(gtk_widget_get_visible(view->echo_options));
        g_assert_cmpuint(request(view).function,==,function+1);
        for (guint policy = 0; policy <= 2; policy++) {
            gtk_drop_down_set_selected(view->echo_policy, policy);
            g_assert_cmpuint(request(view).echo_policy,==,policy);
            g_assert_cmpstr(gtk_label_get_text(view->echo_hint),!=,"");
            TioModbusRequest write_request=request(view);
            g_autoptr(GBytes) reply=tio_modbus_frame(&write_request,NULL);
            g_autofree gchar *evidence=tio_modbus_decode(&write_request,reply,NULL);
            g_assert_nonnull(evidence);
            g_assert_nonnull(strstr(evidence,policy ? "Write acknowledged" : "write unconfirmed"));
        }
    }
    gtk_drop_down_set_selected(view->function, 2);
    g_assert_false(gtk_widget_get_visible(view->echo_options));
    g_assert_cmpuint(request(view).echo_policy,==,0);
    wait_window_drawn(GTK_WINDOW(window));
    /* Completion must restore a hidden, still-live editor before it reopens. */
    view->cancel=g_cancellable_new(); gtk_widget_set_sensitive(view->run,FALSE);
    gtk_widget_set_visible(window,FALSE);
    GWeakRef *weak=g_new0(GWeakRef,1);g_weak_ref_init(weak,window);
    g_autoptr(GTask) result=g_task_new(NULL,NULL,NULL,NULL);
    g_task_return_pointer(result,g_strdup("hidden completion"),g_free);
    completed(NULL,G_ASYNC_RESULT(result),weak);
    g_assert_null(view->cancel);g_assert_true(gtk_widget_get_sensitive(view->run));
    g_assert_false(gtk_widget_get_visible(window));
    gint64 hidden_until=g_get_monotonic_time()+100000;
    while(g_get_monotonic_time()<hidden_until){g_main_context_iteration(NULL,FALSE);g_usleep(1000);}
    gtk_window_present(GTK_WINDOW(window));
    wait_window_drawn(GTK_WINDOW(window));
    run(NULL,view);gint64 until=g_get_monotonic_time()+5000000;
    while(view->cancel && g_get_monotonic_time()<until){g_main_context_iteration(NULL,FALSE);g_usleep(1000);}
    g_assert_null(view->cancel);
    GtkTextBuffer *buffer=gtk_text_view_get_buffer(view->output);GtkTextIter begin,end;gtk_text_buffer_get_bounds(buffer,&begin,&end);
    g_autofree gchar *text=gtk_text_buffer_get_text(buffer,&begin,&end,FALSE);
    g_assert_nonnull(strstr(text,"4660"));g_assert_nonnull(strstr(text,"43981"));
    gtk_window_destroy(GTK_WINDOW(window));gtk_window_destroy(GTK_WINDOW(parent));return 0;
}
