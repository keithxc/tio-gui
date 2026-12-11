/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
/* Private quick-command, sequence, capture/transfer and dialog contracts. */
#include "native_console_private.h"

void tio_native_console_cancel_sends(Tab *tab);
void tio_native_console_modbus_rtu(GtkButton *b, gpointer data);
void tio_native_console_on_capture_clicked(GtkButton *b, gpointer data);
void tio_native_console_quick_cancel(GtkButton *b, gpointer data);
void tio_native_console_quick_changed(GtkEditable *editable, gpointer data);
void tio_native_console_quick_clicked(GtkButton *b, gpointer data);
void tio_native_console_quick_edit(GtkButton *button_, gpointer data);
void tio_native_console_quick_edit_save(GtkButton *button_, gpointer data);
void tio_native_console_quick_export(GtkButton *b, gpointer data);
void tio_native_console_quick_import(GtkButton *b, gpointer data);
void tio_native_console_quick_insert(GtkButton *b, gpointer data);
void tio_native_console_quick_option(GObject *object, GParamSpec *spec, gpointer data);
gboolean tio_native_console_quick_validate(Tab *tab);
TioSequenceSendResult tio_native_console_sequence_send(TioSequenceOperation operation, const GByteArray *payload, gpointer data);
void tio_native_console_setup_history(Tab *tab, GtkMenuButton *menu);
gboolean tio_native_console_start_capture(Tab *tab, const char *path, GError **error);
GtkWidget *tio_native_console_tool_hint(GtkWidget *box, const char *message);
void tio_native_console_tools_controls(Tab *tab);
GtkWidget *tio_native_console_tools_menu(App *app);
void tio_native_console_tools_preferences(GtkWidget *box, App *app);
void tio_native_console_tools_snapshot(Tab *tab);
void tio_native_console_transfer_cancel(GtkButton *b, gpointer data);
void tio_native_console_transfer_choose(GtkButton *b, gpointer data);
void tio_native_console_on_sequences_clicked(GtkButton *button, gpointer data);
void tio_native_console_on_analyzer_clicked(GtkButton *button, gpointer data);

gboolean tio_native_console_start_transfer(Tab *tab, const char *path, gboolean receive, GError **error);
