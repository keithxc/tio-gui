/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
/* Private implementation: the shared display's fixed 16-byte row format.
 * Read the complete row, then intersect selection with byte cells. This also
 * works for frozen views and does not need the live frame's lifetime. */
static gboolean row_bytes(const char *row, gsize length, guint8 raw[16], guint *count, guint *hex, guint *ascii)
{
    const char *p = row;
    while ((gsize)(p - row) < length && *p == ' ') ++p;
    if (*p == '[') {
        p = strchr(p, ']'); if (!p) return FALSE;
        ++p; while (*p == ' ') ++p;
    }
    if (strncmp(p, "RX  ", 4) && strncmp(p, "TX  ", 4)) return FALSE;
    p += 4; *hex = p - row; *count = 0; gboolean padding = FALSE;
    if (length < *hex + 48) return FALSE;
    for (guint i = 0; i < 16; ++i, p += 3) {
        if (p[0] == ' ' && p[1] == ' ' && p[2] == ' ') { padding = TRUE; continue; }
        int a = g_ascii_xdigit_value(p[0]), b = g_ascii_xdigit_value(p[1]);
        if (padding || a < 0 || b < 0 || p[2] != ' ') return FALSE;
        raw[(*count)++] = (a << 4) | b;
    }
    *ascii = 0;
    if (*p) {
        if (strlen(p) != 20 || strncmp(p, " | ", 3) || p[19] != '|') return FALSE;
        *ascii = p - row + 3;
        for (guint i = 0; i < 16; ++i) {
            char expected = i >= *count ? ' ' : raw[i] >= 32 && raw[i] <= 126 ? (char)raw[i] : '.';
            if (p[3+i] != expected) return FALSE;
        }
    }
    return *count > 0;
}
GBytes *tio_crt_mouse_selected_bytes(GtkTextView *view, gboolean formatted)
{
    if (!view) return NULL;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view); GtkTextIter a, b;
    if (!gtk_text_buffer_get_selection_bounds(buffer, &a, &b)) return NULL;
    if (!formatted) {
        g_autofree gchar *text = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
        return g_bytes_new(text, strlen(text));
    }
    g_autoptr(GByteArray) bytes = g_byte_array_new();
    gint first = gtk_text_iter_get_line(&a), last = gtk_text_iter_get_line(&b);
    for (gint line = first; line <= last; ++line) {
        guint from = line == first ? gtk_text_iter_get_line_offset(&a) : 0;
        guint to = line == last ? gtk_text_iter_get_line_offset(&b) : G_MAXUINT;
        if (from == to) continue;
        GtkTextIter start, end; gtk_text_buffer_get_iter_at_line(buffer, &start, line);
        end = start; gtk_text_iter_forward_to_line_end(&end);
        g_autofree gchar *row = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
        guint8 raw[16]; guint count, hex, ascii;
        if (!row_bytes(row, strlen(row), raw, &count, &hex, &ascii)) return NULL;
        for (guint i = 0; i < count; ++i) {
            guint h = hex + i * 3;
            gboolean intersects = from < h + 2 && to > h;
            if (intersects && !(from <= h && to >= h + 2)) return NULL;
            if (intersects || (ascii && from <= ascii + i && to > ascii + i))
                g_byte_array_append(bytes, raw + i, 1);
        }
    }
    return bytes->len ? g_byte_array_free_to_bytes(g_steal_pointer(&bytes)) : NULL;
}
