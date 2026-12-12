/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>

G_BEGIN_DECLS
#define TIO_PLOTTER_CHANNELS 6
#define TIO_PLOTTER_MAX_POINTS 4096
#define TIO_PLOTTER_MAX_LINE 2048
#define TIO_PLOTTER_NAME_BYTES 64

typedef struct _TioPlotterModel TioPlotterModel;
typedef struct {
    guint64 sequence;
    double seconds;
    guint mask;
    double value[TIO_PLOTTER_CHANNELS];
} TioPlotterSample;
typedef struct {
    guint64 accepted, rejected, overlong;
    guint count, channels, pending;
    gboolean frozen;
} TioPlotterStats;

/* No GTK/display dependency. Capacity is clamped to [1,4096]. Input accepts
 * decimal/exponent finite values separated by commas, semicolons or ASCII
 * whitespace; alternatively name:value or name=value pairs (UTF-8 names,
 * no spaces). Named channels retain their first-seen slot across reordering.
 * A record cannot mix named and positional values or repeat a name. Unknown
 * seventh channels, malformed/binary/oversized lines are rejected atomically.
 * CR, LF and CRLF delimit records; arbitrary chunk boundaries are supported.
 * Representable subnormals are retained; nonzero literals underflowing to zero
 * are rejected. Frozen input tracks delimiters, discarding partial records on
 * resume. arrival_us is monotonic; elapsed time never moves backwards. */
TioPlotterModel *tio_plotter_model_new(guint capacity);
void tio_plotter_model_free(TioPlotterModel *model);
void tio_plotter_model_clear(TioPlotterModel *model);
void tio_plotter_model_discard_pending(TioPlotterModel *model);
void tio_plotter_model_freeze(TioPlotterModel *model, gboolean frozen);
guint tio_plotter_model_feed(TioPlotterModel *model, const guint8 *data,
                            gsize len, gint64 arrival_us);
TioPlotterStats tio_plotter_model_stats(const TioPlotterModel *model);
const char *tio_plotter_model_name(const TioPlotterModel *model, guint channel);
gboolean tio_plotter_model_get(const TioPlotterModel *model, guint index,
                              TioPlotterSample *sample);
/* Visible-channel range over the last limit samples, padded for flat signals.
 * FALSE means no visible data. Outputs are always finite and strictly ordered. */
gboolean tio_plotter_model_range(const TioPlotterModel *model, guint mask,
                                 guint limit, double *low, double *high);
double tio_plotter_fraction(double value, double low, double high);
/* CSV snapshot of all retained samples/channels; empty values denote gaps.
 * Locale independent numbers, RFC4180 escaped user-supplied channel headings.
 * Formula-like headings receive an apostrophe for safe spreadsheet import. */
gchar *tio_plotter_model_csv(const TioPlotterModel *model);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(TioPlotterModel, tio_plotter_model_free)
G_END_DECLS
