/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_plotter_core.h"
#include <float.h>
#include <math.h>
#include <string.h>

struct _TioPlotterModel {
    TioPlotterSample *samples;
    guint capacity, head, count, channels, used;
    char names[TIO_PLOTTER_CHANNELS][TIO_PLOTTER_NAME_BYTES];
    char pending[TIO_PLOTTER_MAX_LINE + 1];
    gboolean dropping, frozen, has_origin;
    gint64 origin;
    double last_seconds;
    guint64 accepted, rejected, overlong;
};

TioPlotterModel *tio_plotter_model_new(guint capacity)
{
    TioPlotterModel *m = g_new0(TioPlotterModel, 1);
    m->capacity = CLAMP(capacity, 1, TIO_PLOTTER_MAX_POINTS);
    m->samples = g_new0(TioPlotterSample, m->capacity);
    return m;
}

void tio_plotter_model_free(TioPlotterModel *m)
{
    if (!m) return;
    g_free(m->samples);
    g_free(m);
}

void tio_plotter_model_discard_pending(TioPlotterModel *m)
{
    g_return_if_fail(m != NULL);
    m->used = 0;
    m->dropping = FALSE;
}

void tio_plotter_model_clear(TioPlotterModel *m)
{
    g_return_if_fail(m != NULL);
    m->head = m->count = m->channels = 0;
    m->accepted = m->rejected = m->overlong = 0;
    m->has_origin = FALSE;
    m->last_seconds = 0;
    memset(m->names, 0, sizeof m->names);
    tio_plotter_model_discard_pending(m);
}

void tio_plotter_model_freeze(TioPlotterModel *m, gboolean frozen)
{
    g_return_if_fail(m != NULL);
    /* Preserve record alignment across a pause. Frozen RX still tracks line
     * boundaries so a suffix on resume cannot become a new numeric sample. */
    if (frozen && !m->frozen) {
        m->dropping |= m->used != 0;
        m->used = 0;
    }
    m->frozen = !!frozen;
}

static gboolean space(char c)
{
    return c == ' ' || c == '\t' || c == '\v' || c == '\f';
}

static gboolean separator(char c)
{
    return space(c) || c == ',' || c == ';';
}

static gboolean number(const char *p, char **end, double *value)
{
    const char *s = p;
    if (*s == '+' || *s == '-') ++s;
    gboolean digits = FALSE;
    gboolean nonzero = FALSE;
    while (g_ascii_isdigit(*s)) { digits = TRUE; nonzero |= *s != '0'; ++s; }
    if (*s == '.') {
        ++s;
        while (g_ascii_isdigit(*s)) { digits = TRUE; nonzero |= *s != '0'; ++s; }
    }
    if (!digits) return FALSE;
    if (*s == 'e' || *s == 'E') {
        ++s;
        if (*s == '+' || *s == '-') ++s;
        const char *exponent = s;
        while (g_ascii_isdigit(*s)) ++s;
        if (s == exponent) return FALSE;
    }
    *value = g_ascii_strtod(p, end);
    /* Keep representable subnormals, but reject nonzero literals rounded to
     * zero rather than silently plotting an invented zero measurement. */
    return *end == s && isfinite(*value) && (*value != 0 || !nonzero);
}

/* Parse into scratch first: neither names nor samples change on failure. */
static gboolean parse(TioPlotterModel *m, gint64 arrival_us)
{
    char names[TIO_PLOTTER_CHANNELS][TIO_PLOTTER_NAME_BYTES];
    memcpy(names, m->names, sizeof names);
    guint channels = m->channels, fields = 0;
    gboolean named = FALSE;
    TioPlotterSample sample = {0};
    char *p = m->pending;
    while (space(*p)) ++p;
    if (!*p) return FALSE;
    while (*p) {
        if (fields == TIO_PLOTTER_CHANNELS) return FALSE;
        char *start = p, *label_end = p;
        while (*label_end && !separator(*label_end) && *label_end != ':' && *label_end != '=') ++label_end;
        char *mark = label_end;
        while (space(*mark)) ++mark;
        gboolean labeled = *mark == ':' || *mark == '=';
        if (fields && labeled != named) return FALSE;
        named = labeled;
        guint slot = fields;
        if (labeled) {
            gsize size = (gsize)(label_end - start);
            if (!size || size >= TIO_PLOTTER_NAME_BYTES || !g_utf8_validate(start, (gssize)size, NULL)) return FALSE;
            char label[TIO_PLOTTER_NAME_BYTES] = {0};
            memcpy(label, start, size);
            gboolean visible = FALSE;
            for (const char *q = label; *q; q = g_utf8_next_char(q)) {
                gunichar ch = g_utf8_get_char(q);
                visible |= g_unichar_isgraph(ch) && g_unichar_type(ch) != G_UNICODE_FORMAT;
            }
            if (!visible) return FALSE;
            for (slot = 0; slot < channels; ++slot)
                if (!strcmp(names[slot], label)) break;
            if (slot == channels) {
                if (channels == TIO_PLOTTER_CHANNELS) return FALSE;
                g_strlcpy(names[channels++], label, TIO_PLOTTER_NAME_BYTES);
            }
            p = mark + 1;
            while (space(*p)) ++p;
        } else if (slot >= channels) {
            g_snprintf(names[slot], TIO_PLOTTER_NAME_BYTES, "Channel %u", slot + 1);
            channels = slot + 1;
        }
        if (sample.mask & (1u << slot)) return FALSE;
        char *end;
        if (!number(p, &end, &sample.value[slot])) return FALSE;
        sample.mask |= 1u << slot;
        ++fields;
        p = end;
        if (*p && !separator(*p)) return FALSE;
        while (space(*p)) ++p;
        if (*p == ',' || *p == ';') {
            ++p;
            while (space(*p)) ++p;
            if (!*p || *p == ',' || *p == ';') return FALSE;
        }
    }
    if (!m->has_origin) { m->origin = arrival_us; m->has_origin = TRUE; }
    long double elapsed = ((long double)arrival_us - (long double)m->origin) / 1000000.0L;
    sample.seconds = MAX(m->last_seconds, (double)elapsed);
    m->last_seconds = sample.seconds;
    sample.sequence = ++m->accepted;
    memcpy(m->names, names, sizeof names);
    m->channels = channels;
    guint slot = (m->head + m->count) % m->capacity;
    if (m->count == m->capacity) m->head = (m->head + 1) % m->capacity;
    else ++m->count;
    m->samples[slot] = sample;
    return TRUE;
}

guint tio_plotter_model_feed(TioPlotterModel *m, const guint8 *data, gsize len, gint64 arrival_us)
{
    g_return_val_if_fail(m != NULL && (data != NULL || !len), 0);
    if (m->frozen) {
        for (gsize i = 0; i < len; ++i)
            m->dropping = data[i] != '\r' && data[i] != '\n';
        return 0;
    }
    guint added = 0;
    for (gsize i = 0; i < len; ++i) {
        guint8 c = data[i];
        if (c == '\r' || c == '\n') {
            if (!m->dropping && m->used) {
                m->pending[m->used] = 0;
                gboolean blank = TRUE;
                for (guint j = 0; j < m->used; ++j) blank &= space(m->pending[j]);
                if (!blank) {
                    if (parse(m, arrival_us)) ++added;
                    else ++m->rejected;
                }
            }
            tio_plotter_model_discard_pending(m);
        } else if (!m->dropping) {
            if (m->used == TIO_PLOTTER_MAX_LINE || c == 0 || (c < 32 && !space((char)c)) || c == 127) {
                ++m->rejected;
                if (m->used == TIO_PLOTTER_MAX_LINE) ++m->overlong;
                m->dropping = TRUE;
                m->used = 0;
            } else m->pending[m->used++] = (char)c;
        }
    }
    return added;
}

TioPlotterStats tio_plotter_model_stats(const TioPlotterModel *m)
{
    g_return_val_if_fail(m != NULL, ((TioPlotterStats){0}));
    return (TioPlotterStats){m->accepted, m->rejected, m->overlong, m->count,
                             m->channels, m->used, m->frozen};
}

const char *tio_plotter_model_name(const TioPlotterModel *m, guint channel)
{
    g_return_val_if_fail(m != NULL, "");
    return channel < m->channels ? m->names[channel] : "";
}

gboolean tio_plotter_model_get(const TioPlotterModel *m, guint index, TioPlotterSample *sample)
{
    g_return_val_if_fail(m != NULL && sample != NULL, FALSE);
    if (index >= m->count) return FALSE;
    *sample = m->samples[(m->head + index) % m->capacity];
    return TRUE;
}

gboolean tio_plotter_model_range(const TioPlotterModel *m, guint mask, guint limit, double *low, double *high)
{
    g_return_val_if_fail(m != NULL && low != NULL && high != NULL, FALSE);
    double lo = INFINITY, hi = -INFINITY;
    for (guint i = m->count - MIN(m->count, limit); i < m->count; ++i) {
        TioPlotterSample s;
        tio_plotter_model_get(m, i, &s);
        for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
            if (!(mask & s.mask & (1u << c))) continue;
            lo = MIN(lo, s.value[c]); hi = MAX(hi, s.value[c]);
        }
    }
    if (!isfinite(lo)) { *low = -1; *high = 1; return FALSE; }
    /* arm64 macOS has no wider long double. Normalize before subtraction so
     * opposite DBL_MAX values cannot overflow during autoscaling. */
    double scale = MAX(1.0, MAX(fabs(lo), fabs(hi)));
    double a = lo / scale, b = hi / scale;
    double pad = lo == hi ? MAX(1.0 / scale, fabs(a) * .05) : (b - a) * .05;
    double bound = DBL_MAX / scale;
    *low = MAX(-bound, a - pad) * scale;
    *high = MIN(bound, b + pad) * scale;
    if (!isfinite(*low)) *low = -DBL_MAX;
    if (!isfinite(*high)) *high = DBL_MAX;
    return TRUE;
}

double tio_plotter_fraction(double value, double low, double high)
{
    if (!isfinite(value) || !isfinite(low) || !isfinite(high) || low >= high) return .5;
    if (value <= low) return 0;
    if (value >= high) return 1;
    double span = high - low;
    /* Direct subtraction retains subnormals and adjacent finite values. Only
     * halve when opposite extremes overflow; no wider long double required. */
    if (isfinite(span)) return (value - low) / span;
    return (value * .5 - low * .5) / (high * .5 - low * .5);
}

static void csv_number(GString *csv, double value)
{
    char buffer[G_ASCII_DTOSTR_BUF_SIZE];
    g_string_append(csv, g_ascii_dtostr(buffer, sizeof buffer, value));
}

gchar *tio_plotter_model_csv(const TioPlotterModel *m)
{
    g_return_val_if_fail(m != NULL, NULL);
    GString *csv = g_string_new("sample,time_s");
    for (guint c = 0; c < m->channels; ++c) {
        g_string_append(csv, ",\"");
        const char *heading = m->names[c];
        /* Importers may trim Unicode spaces or a BOM before interpreting a
         * formula. Prefix the original heading, including those characters. */
        while (*heading && (g_unichar_isspace(g_utf8_get_char(heading)) ||
                            g_unichar_type(g_utf8_get_char(heading)) == G_UNICODE_FORMAT))
            heading = g_utf8_next_char(heading);
        if (*heading && strchr("=+-@", *heading)) g_string_append_c(csv, '\'');
        for (const char *p = m->names[c]; *p; ++p) {
            if (*p == '"') g_string_append_c(csv, '"');
            g_string_append_c(csv, *p);
        }
        g_string_append_c(csv, '"');
    }
    g_string_append(csv, "\r\n");
    for (guint i = 0; i < m->count; ++i) {
        TioPlotterSample s;
        tio_plotter_model_get(m, i, &s);
        g_string_append_printf(csv, "%" G_GUINT64_FORMAT ",", s.sequence);
        csv_number(csv, s.seconds);
        for (guint c = 0; c < m->channels; ++c) {
            g_string_append_c(csv, ',');
            if (s.mask & (1u << c)) csv_number(csv, s.value[c]);
        }
        g_string_append(csv, "\r\n");
    }
    return g_string_free(csv, FALSE);
}
