/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
/* Resolve the tab again at completion: retaining its page does not retain the
 * serial connection or authorize an operation on a later connection. */
typedef struct { GtkWidget *page; guint64 generation; } TioSessionRequest;
static inline TioSessionRequest *tio_session_request_new(GtkWidget *page, guint64 generation)
{
    TioSessionRequest *request = g_new(TioSessionRequest, 1);
    request->page = g_object_ref(page); request->generation = generation; return request;
}
static inline void tio_session_request_free(TioSessionRequest *request)
{ g_object_unref(request->page); g_free(request); }
G_DEFINE_AUTOPTR_CLEANUP_FUNC(TioSessionRequest, tio_session_request_free)
