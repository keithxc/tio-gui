/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "desktop_state.h"

#define TIO_GUI_RAW_BUFFER_SIZE 4096

typedef struct { GWeakRef window; guint64 id; gchar *text; } TabRequest;

typedef struct {
    TioTab *tab;
    GtkWidget *window;
    GtkEntry *label_entries[TIO_GUI_QUICK_BUTTON_COUNT];
    GtkEntry *payload_entries[TIO_GUI_QUICK_BUTTON_COUNT];
    GtkSpinButton *delays[TIO_GUI_QUICK_BUTTON_COUNT];
    GtkDropDown *modes[TIO_GUI_QUICK_BUTTON_COUNT];
    GtkDropDown *endings[TIO_GUI_QUICK_BUTTON_COUNT];
    GtkDropDown *crcs[TIO_GUI_QUICK_BUTTON_COUNT];
    GtkLabel *previews[TIO_GUI_QUICK_BUTTON_COUNT];
    GtkWidget *save;
    GtkLabel *file_status;
    GtkWidget *export_button;
} QuickButtonEditor;

struct _TioRawTap {
    gint reference_count;
    TioTab *tab;
    GSocketConnection *connection;
    GCancellable *cancellable;
    guint8 buffer[TIO_GUI_RAW_BUFFER_SIZE];
    GBytes *sending;
    gboolean send_failed;
};

typedef struct {
    GWeakRef parent;
    GArray *ids;
    GtkPaned *paned;
    GtkDropDown *sessions[2];
    GtkTextView *views[2];
    GtkCheckButton *follow;
    GtkEntry *filter;
    guint timer, selected[2];
    guint64 revisions[2];
    gchar *last_filter;
} SessionCompare;

#include "sequence_ui_types.h"
