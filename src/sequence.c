/* SPDX-License-Identifier: GPL-3.0-only */
#include "sequence.h"
#include "payload.h"
#include "sequence_expect.h"
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif
#include <string.h>
#define SEQUENCE_BYTES (20 * 1024 * 1024)
#define SEQUENCE_LINES 4096

static void step_free(gpointer data)
{
    TioSequenceStep *step = data;
    g_free(step->payload);
    g_free(step->expect);
    g_free(step);
}

TioSequence *tio_sequence_new(const char *name)
{
    TioSequence *sequence = g_new0(TioSequence, 1);
    sequence->name = g_strdup(name);
    sequence->repeat_count = 1;
    sequence->steps = g_ptr_array_new_with_free_func(step_free);
    return sequence;
}

void tio_sequence_free(TioSequence *sequence)
{
    if (!sequence) return;
    g_free(sequence->name);
    g_ptr_array_unref(sequence->steps);
    g_free(sequence);
}

void tio_sequence_add(TioSequence *sequence, const char *payload, guint mode,
                      guint ending, guint crc, guint delay_ms)
{
    TioSequenceStep *step = g_new0(TioSequenceStep, 1);
    *step = (TioSequenceStep){.payload = g_strdup(payload), .mode = mode,
        .ending = ending, .crc = crc, .delay_ms = delay_ms};
    g_ptr_array_add(sequence->steps, step);
}

gboolean tio_sequence_validate(const TioSequence *sequence, GError **error)
{
    if (!sequence || !sequence->name || !*sequence->name ||
        !g_utf8_validate(sequence->name, -1, NULL) ||
        !sequence->steps || sequence->repeat_count > 1000000 ||
        strlen(sequence->name) > 4096 || sequence->steps->len == 0 || sequence->steps->len > 256) {
        g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                            _("A sequence needs a name and 1–256 steps"));
        return FALSE;
    }
    for (guint i = 0; i < sequence->steps->len; ++i) {
        TioSequenceStep *step = g_ptr_array_index(sequence->steps, i);
        if (!step || step->mode > 1 || step->delay_ms > 60000) {
            g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                        _("Invalid mode or delay at step %u"), i + 1);
            return FALSE;
        }
        if (!tio_sequence_expect_validate(step, error)) return FALSE;
        g_autoptr(GByteArray) bytes = tio_payload_build(step->payload, step->mode != 0,
                                                       step->ending, step->crc, error);
        if (!bytes) { g_prefix_error(error, _("Step %u: "), i + 1); return FALSE; }
    }
    return TRUE;
}

gchar *tio_sequence_encode(const TioSequence *sequence, gsize *length)
{
    if (length) *length = 0;
    if (!tio_sequence_validate(sequence, NULL)) return NULL;
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_key_file_set_integer(file, "sequence", "version", 2);
    g_key_file_set_string(file, "sequence", "name", sequence->name);
    g_key_file_set_integer(file, "sequence", "repeat", (gint)sequence->repeat_count);
    g_key_file_set_integer(file, "sequence", "count", (gint)sequence->steps->len);
    for (guint i = 0; i < sequence->steps->len; ++i) {
        TioSequenceStep *step = g_ptr_array_index(sequence->steps, i);
        g_autofree gchar *group = g_strdup_printf("step-%u", i + 1);
        g_key_file_set_string(file, group, "payload", step->payload);
        g_key_file_set_integer(file, group, "mode", (gint)step->mode);
        g_key_file_set_integer(file, group, "ending", (gint)step->ending);
        g_key_file_set_integer(file, group, "crc", (gint)step->crc);
        g_key_file_set_integer(file, group, "delay", (gint)step->delay_ms);
        if (step->expect_mode) {
            g_key_file_set_string(file, group, "expect", step->expect);
            g_key_file_set_integer(file, group, "expect-mode", (gint)step->expect_mode);
            g_key_file_set_integer(file, group, "timeout", (gint)step->timeout_ms);
            g_key_file_set_integer(file, group, "timeout-continue", step->timeout_continue);
        }
    }
    gsize size = 0;
    gchar *text = g_key_file_to_data(file, &size, NULL);
    if (size > SEQUENCE_BYTES) { g_free(text); return NULL; }
    if (length) *length = size;
    return text;
}

TioSequence *tio_sequence_decode(const char *text, gsize length, GError **error)
{
    guint lines = 1;
    if (text && length <= SEQUENCE_BYTES)
        for (gsize i = 0; i < length; ++i) if (text[i] == '\n') ++lines;
    if (!text || length > SEQUENCE_BYTES || lines > SEQUENCE_LINES || memchr(text, 0, length)) {
        g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, _("Sequence exceeds byte or structural limits"));
        return NULL;
    }
    g_autoptr(GKeyFile) file = g_key_file_new();
    if (!g_key_file_load_from_data(file, text, length, G_KEY_FILE_NONE, error)) return NULL;
    gint version = g_key_file_get_integer(file, "sequence", "version", NULL);
    if (version != 1 && version != 2) {
        g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, _("Unsupported sequence version"));
        return NULL;
    }
    g_autofree gchar *name = g_key_file_get_string(file, "sequence", "name", error);
    if (!name) return NULL;
    gint count = g_key_file_get_integer(file, "sequence", "count", NULL);
    if (count < 1 || count > 256) {
        g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, _("Sequence needs 1–256 steps"));
        return NULL;
    }
    TioSequence *sequence = tio_sequence_new(name);
    if (g_key_file_has_key(file, "sequence", "repeat", NULL)) {
        g_autoptr(GError) local = NULL;
        gint repeat = g_key_file_get_integer(file, "sequence", "repeat", &local);
        if (local || repeat < 0 || repeat > 1000000) {
            g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, _("Invalid repeat count"));
            goto invalid;
        }
        sequence->repeat_count = (guint)repeat;
    }
    for (gint i = 0; i < count; ++i) {
        g_autofree gchar *group = g_strdup_printf("step-%d", i + 1);
        g_autofree gchar *payload = g_key_file_get_string(file, group, "payload", error);
        if (!payload) goto invalid;
        const char *keys[] = {"mode", "ending", "crc", "delay"};
        guint values[4];
        for (guint k = 0; k < 4; ++k) {
            g_autoptr(GError) local = NULL;
            gint value = g_key_file_get_integer(file, group, keys[k], &local);
            if (local) { g_propagate_error(error, g_steal_pointer(&local)); goto invalid; }
            if (value < 0) {
                g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, _("Negative %s"), keys[k]);
                goto invalid;
            }
            values[k] = (guint)value;
        }
        tio_sequence_add(sequence, payload, values[0], values[1], values[2], values[3]);
        TioSequenceStep *step = g_ptr_array_index(sequence->steps, i);
        if (g_key_file_has_key(file, group, "expect-mode", NULL)) {
            const char *extra[] = {"expect-mode", "timeout", "timeout-continue"};
            guint parsed[3];
            for (guint k = 0; k < 3; ++k) {
                g_autoptr(GError) local = NULL;
                gint v = g_key_file_get_integer(file, group, extra[k], &local);
                if (local || v < 0 || (k == 2 && v > 1)) {
                    g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                                        _("Invalid expect options"));
                    goto invalid;
                }
                parsed[k] = (guint)v;
            }
            step->expect_mode = parsed[0]; step->timeout_ms = parsed[1];
            step->timeout_continue = parsed[2] != 0;
            step->expect = g_key_file_get_string(file, group, "expect", error);
            if (!step->expect) goto invalid;
        }
    }
    if (!tio_sequence_validate(sequence, error)) goto invalid;
    return sequence;
invalid:
    tio_sequence_free(sequence);
    return NULL;
}
