/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "transfer.h"

/* Keep these indices aligned with the transport API and saved UI selections. */
static const char *const tio_transfer_protocols[] = {
    "XMODEM-CRC", "YMODEM", "ZMODEM", "XMODEM checksum", "XMODEM-1K CRC", NULL
};
static inline gboolean tio_transfer_is_xmodem(guint protocol)
{
    return protocol == 0 || protocol == 3 || protocol == 4;
}
static inline gboolean tio_transfer_ui_options(GtkEntry *entry, guint protocol, gboolean receive,
    guint baud, guint frame_bits, TioTransferXmodemOptions *options, GError **error)
{
    *options = (TioTransferXmodemOptions){.max_bytes = G_GUINT64_CONSTANT(1073741824),
        .block_timeout_ms = 1000, .max_retries = 10};
    if (!tio_transfer_is_xmodem(protocol)) return TRUE;
    if (!receive) {
        guint bytes = protocol == 4 ? 1029 : protocol == 3 ? 132 : 133;
        guint64 wire_ms = baud ? (G_GUINT64_CONSTANT(1200) * bytes * frame_bits + baud - 1) / baud : 60000;
        options->block_timeout_ms = (guint)CLAMP(2000 + wire_ms, 2000, 60000);
        return TRUE;
    }
    const char *text = entry ? gtk_editable_get_text(GTK_EDITABLE(entry)) : "";
    if (!*text) return TRUE; /* NULL controls preserve internal no-options callers. */
    guint64 size = 0;
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9' || size > (options->max_bytes - (guint)(*p - '0')) / 10) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                _("Enter a whole receive size from 0 to 1073741824 bytes, or leave it empty"));
            return FALSE;
        }
        size = size * 10 + (guint)(*p - '0');
    }
    options->known_receive_size = TRUE;
    options->receive_size = size;
    return TRUE;
}
static inline void tio_transfer_size_sensitive(GObject *source, GParamSpec *spec, gpointer data)
{
    (void)spec;
    gtk_widget_set_sensitive(GTK_WIDGET(data),
        tio_transfer_is_xmodem(gtk_drop_down_get_selected(GTK_DROP_DOWN(source))));
}
static inline GtkWidget *tio_transfer_size_control(GtkDropDown *protocol, GtkEntry **entry)
{
    gtk_accessible_update_property(GTK_ACCESSIBLE(protocol), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Transfer protocol"), -1);
    GtkWidget *fold = gtk_expander_new(_("XMODEM receive size (optional)"));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    *entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_input_purpose(*entry, GTK_INPUT_PURPOSE_DIGITS);
    gtk_editable_set_width_chars(GTK_EDITABLE(*entry), 12);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(*entry), 20);
    gtk_entry_set_placeholder_text(*entry, _("All bytes"));
    GtkWidget *label = gtk_label_new(_("Expected receive size (bytes)"));
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), GTK_WIDGET(*entry));
    gtk_accessible_update_property(GTK_ACCESSIBLE(*entry), GTK_ACCESSIBLE_PROPERTY_LABEL,
        _("Expected receive size (bytes)"), -1);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(*entry));
    const char *hint = _("Empty keeps all bytes, including padding. 0 means an empty file. Maximum: 1 GiB. XMODEM only; agree the size with the peer.");
    gtk_accessible_update_property(GTK_ACCESSIBLE(*entry), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, hint, -1);
    GtkWidget *help = gtk_label_new(hint);
    gtk_label_set_wrap(GTK_LABEL(help), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(help), 60);
    gtk_label_set_xalign(GTK_LABEL(help), 0);
    gtk_box_append(GTK_BOX(box), help);
    gtk_expander_set_child(GTK_EXPANDER(fold), box);
    g_signal_connect_object(protocol, "notify::selected", G_CALLBACK(tio_transfer_size_sensitive), box, 0);
    tio_transfer_size_sensitive(G_OBJECT(protocol), NULL, box);
    return fold;
}
