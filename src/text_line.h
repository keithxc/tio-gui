/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>
#include <string.h>

/* Bounded, streaming line editing shared by the highlight and analysis views.
 * This is not a screen emulator: horizontal positions count Unicode characters,
 * not terminal cells. Full-screen applications belong in VTE. */
typedef struct {
    guint cursor, parameter;
    gboolean esc, csi, osc, osc_esc, unsupported;
    gboolean private, cursor_hidden;
    guint continuation, pending_len, escape_length;
    guint8 pending[4];
} TioTextLine;

static inline guint tio_text_line_next(GByteArray *line, guint position)
{
    if (position < line->len) ++position;
    while (position < line->len && (line->data[position] & 0xc0) == 0x80) ++position;
    return position;
}

static inline guint tio_text_line_previous(GByteArray *line, guint position)
{
    if (position) --position;
    while (position && position < line->len && (line->data[position] & 0xc0) == 0x80) --position;
    return position;
}

static inline void tio_text_line_right(TioTextLine *state, GByteArray *line,
                                      guint count, guint limit)
{
    while (count-- && state->cursor < limit)
        state->cursor = state->cursor < line->len
            ? tio_text_line_next(line, state->cursor) : state->cursor + 1;
}

/* Commit only a complete validated character; a full line is unchanged if the
 * whole replacement does not fit. Pending UTF-8 never enters the edit buffer. */
static inline void tio_text_line_character(TioTextLine *state, GByteArray *line,
                                            const guint8 *bytes, guint size, guint limit)
{
    guint start = state->cursor;
    if (start >= limit) return;
    guint end = start < line->len ? tio_text_line_next(line, start) : line->len;
    guint tail = start < line->len ? line->len - end : 0;
    if (size > limit - start || tail > limit - start - size) return;
    guint old = line->len, length = start + size + tail;
    if (length > old) g_byte_array_set_size(line, length);
    if (tail) memmove(line->data + start + size, line->data + end, tail);
    if (start > old) memset(line->data + old, ' ', start - old);
    memcpy(line->data + start, bytes, size);
    g_byte_array_set_size(line, length);
    state->cursor += size;
}

/* Returns TRUE only for LF; callers publish the line and clear its bytes.
 * CR moves to column one without committing a new log entry. */
static inline gboolean tio_text_line_feed(TioTextLine *state, GByteArray *line,
                                          guint8 byte, guint limit)
{
    /* LF always commits a record, including an incomplete control sequence. */
    if (byte == '\n') {
        gboolean hidden = state->cursor_hidden;
        *state = (TioTextLine){.cursor_hidden = hidden};
        return TRUE;
    }
    if (byte == 24 || byte == 26 ||
        ((state->esc || state->csi || state->osc) && ++state->escape_length > 1024)) {
        state->esc = state->csi = state->osc = state->osc_esc = FALSE;
        state->escape_length = 0;
        state->continuation = state->pending_len = 0;
        if (byte == 24 || byte == 26) return FALSE;
    }
    if (state->osc) {
        if (byte == 7 || (state->osc_esc && byte == '\\')) state->osc = FALSE;
        state->osc_esc = byte == 27;
        return FALSE;
    }
    if (byte == 27) {
        state->esc = TRUE;
        state->escape_length = 0;
        state->csi = FALSE;
        state->continuation = state->pending_len = 0;
        return FALSE;
    }
    if (state->csi) {
        if (byte >= '0' && byte <= '9')
            state->parameter = MIN(limit, state->parameter * 10 + byte - '0');
        else if (byte >= 0x40 && byte <= 0x7e) {
            guint count = MAX(1u, state->parameter);
            if (!state->unsupported && state->private && state->parameter == 25) {
                if (byte == 'l') state->cursor_hidden = TRUE;
                if (byte == 'h') state->cursor_hidden = FALSE;
            }
            if (!state->unsupported && !state->private) switch (byte) {
            case 'P': case 'X': {
                /* DCH shifts the suffix left; ECH replaces cells with blanks.
                 * Neither moves the cursor. BS alone must remain non-destructive. */
                guint start = MIN(state->cursor, line->len), end = start, cells = 0;
                while (cells < count && end < line->len) {
                    end = tio_text_line_next(line, end);
                    ++cells;
                }
                if (byte == 'P') cells = 0;
                if (end > start) {
                    memmove(line->data + start + cells, line->data + end, line->len - end);
                    if (cells) memset(line->data + start, ' ', cells);
                    g_byte_array_set_size(line, line->len - (end - start) + cells);
                }
                break;
            }
            case '@': {
                /* ICH inserts blanks, retaining only complete UTF-8 characters
                 * if the shifted suffix meets the bounded line capacity. */
                guint start = state->cursor;
                if (start >= line->len || start >= limit) break;
                guint blanks = MIN(count, limit - start);
                guint tail = MIN(line->len - start, limit - start - blanks);
                while (tail && start + tail < line->len &&
                       (line->data[start + tail] & 0xc0) == 0x80) --tail;
                guint size = start + blanks + tail;
                if (size > line->len) g_byte_array_set_size(line, size);
                memmove(line->data + start + blanks, line->data + start, tail);
                memset(line->data + start, ' ', blanks);
                g_byte_array_set_size(line, size);
                break;
            }
            case 'J':
                /* ED0 also erases this line's suffix. Completed log records
                 * remain history; this model deliberately has no screen rows. */
                if (state->parameter == 0)
                    g_byte_array_set_size(line, MIN(state->cursor, line->len));
                break;
            case 'K':
                if (state->parameter == 0)
                    g_byte_array_set_size(line, MIN(state->cursor, line->len));
                else if (state->parameter == 2) {
                    guint cells = state->cursor > line->len ? state->cursor - line->len : 0;
                    for (guint p = 0; p < MIN(state->cursor, line->len);
                         p = tio_text_line_next(line, p)) ++cells;
                    g_byte_array_set_size(line, 0);
                    state->cursor = cells;
                }
                else if (state->parameter == 1) {
                    /* Erasing preserves the cursor and characters to its right. */
                    guint end = tio_text_line_next(line, MIN(state->cursor, line->len));
                    guint cells = 0;
                    for (guint p = 0; p < end; p = tio_text_line_next(line, p)) ++cells;
                    guint tail = line->len - end;
                    guint cursor = state->cursor >= line->len
                        ? cells + state->cursor - line->len : cells - 1;
                    if (tail) memmove(line->data + cells, line->data + end, tail);
                    if (cells) memset(line->data, ' ', cells);
                    g_byte_array_set_size(line, cells + tail);
                    state->cursor = cursor;
                }
                break;
            case 'G': case '`':
                state->cursor = 0;
                tio_text_line_right(state, line, count - 1, limit);
                break;
            case 'C':
                tio_text_line_right(state, line, count, limit);
                break;
            case 'D':
                while (count-- && state->cursor)
                    state->cursor = tio_text_line_previous(line, state->cursor);
                break;
            default: break; /* SGR and screen controls do not become log text. */
            }
            state->csi = FALSE;
        } else if (byte == '?' && !state->private && !state->parameter)
            state->private = TRUE;
        else state->unsupported = TRUE; /* Multiple/intermediate parameters. */
        return FALSE;
    }
    if (state->esc) {
        state->esc = FALSE;
        state->csi = byte == '[';
        state->osc = byte == ']';
        state->osc_esc = FALSE;
        state->parameter = 0;
        state->unsupported = FALSE;
        state->private = FALSE;
        return FALSE;
    }
    if (byte < 32) state->continuation = state->pending_len = 0;
    if (byte == '\r') { state->cursor = 0; return FALSE; }
    if (byte == '\b') {
        state->cursor = tio_text_line_previous(line, state->cursor);
        return FALSE;
    }
    if ((byte < 32 && byte != '\t') || byte == 127) return FALSE;
    if (state->continuation && (byte & 0xc0) == 0x80) {
        state->pending[state->pending_len++] = byte;
        if (--state->continuation == 0) {
            if (g_utf8_validate((const char *)state->pending, state->pending_len, NULL))
                tio_text_line_character(state, line, state->pending, state->pending_len, limit);
            state->pending_len = 0;
        }
        return FALSE;
    }
    state->continuation = byte >= 0xc2 && byte <= 0xdf ? 1 :
        byte >= 0xe0 && byte <= 0xef ? 2 : byte >= 0xf0 && byte <= 0xf4 ? 3 : 0;
    state->pending_len = 0;
    if (state->continuation) {
        state->pending[0] = byte; state->pending_len = 1;
    } else if (byte < 128) tio_text_line_character(state, line, &byte, 1, limit);
    return FALSE;
}
