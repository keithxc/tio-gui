/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "sequence.h"
#include "payload.h"
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>
#include <string.h>

#define TIO_SEQUENCE_REGEX_BYTES 8192u
/* Explicit byte mode: incoming NUL and invalid UTF-8 are ordinary bytes.
 * Disable pattern-directed UTF/UCP and cap compiler work as well as matching. */
static inline void *tio_sequence_regex_alloc(PCRE2_SIZE size, void *data)
{
    (void)data;
    return size <= 256 * 1024 ? g_try_malloc(size) : NULL;
}
static inline void tio_sequence_regex_free(void *pointer, void *data)
{ (void)data; g_free(pointer); }
static inline pcre2_code *tio_sequence_regex_compile(const char *pattern)
{
    int error; PCRE2_SIZE offset;
    pcre2_general_context *general = pcre2_general_context_create(
        tio_sequence_regex_alloc, tio_sequence_regex_free, NULL);
    if (!general) return NULL;
    pcre2_compile_context *context = pcre2_compile_context_create(general);
    pcre2_general_context_free(general);
    if (!context) return NULL;
    pcre2_set_parens_nest_limit(context, 32);
    pcre2_set_max_pattern_length(context, 1024);
    pcre2_code *code = pcre2_compile((PCRE2_SPTR)pattern, PCRE2_ZERO_TERMINATED,
        PCRE2_NEVER_UTF | PCRE2_NEVER_UCP | PCRE2_AUTO_CALLOUT, &error, &offset, context);
    pcre2_compile_context_free(context);
    PCRE2_SIZE compiled_size = 0;
    if (code && (pcre2_pattern_info(code, PCRE2_INFO_SIZE, &compiled_size) || compiled_size > 65536)) {
        pcre2_code_free(code); code = NULL;
    }
    return code;
}

static inline gboolean tio_sequence_expect_validate(const TioSequenceStep *step, GError **error)
{
    if (!step->expect_mode) return TRUE;
    gboolean valid = step->expect_mode <= 2 && step->expect && *step->expect &&
        strlen(step->expect) <= 1024 && step->timeout_ms >= 1 && step->timeout_ms <= 60000;
    if (valid && step->expect_mode == 1) {
        g_autoptr(GByteArray) bytes = tio_payload_build(step->expect, FALSE, 0, 0, NULL);
        valid = bytes && bytes->len;
    } else if (valid) {
        pcre2_code *code = tio_sequence_regex_compile(step->expect);
        valid = code != NULL;
        pcre2_code_free(code);
    }
    if (!valid) g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                                    _("Invalid expect pattern or timeout (1–60000 ms)"));
    return valid;
}
