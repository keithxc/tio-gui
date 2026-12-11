/* SPDX-License-Identifier: GPL-3.0-only */
#define _DEFAULT_SOURCE
#include <gio/gio.h>
#include <gtk/gtk.h>
#ifndef G_OS_WIN32
#include <sys/ioctl.h>
#include <errno.h>
#include <stdarg.h>
#include "native_serial_lines_private.h"
static gboolean supported = TRUE, write_ok = TRUE;
static int actual, calls, breaks;
static int fake_ioctl(int fd, unsigned long request, ...)
{
    g_assert_cmpint(fd, ==, 42); ++calls;
    if (!supported) { errno = ENOTTY; return -1; }
    if (request == TIOCSBRK) { ++breaks; return 0; }
    if (request == TIOCCBRK) { --breaks; return 0; }
    va_list args; va_start(args, request); int *value = va_arg(args, int *); va_end(args);
    if (request == TIOCMGET) *value = actual;
    else if (!write_ok) { errno = EIO; return -1; }
    else if (request == TIOCMBIS) actual |= *value;
    else if (request == TIOCMBIC) actual &= ~*value;
    else g_assert_not_reached();
    return 0;
}
#define ioctl fake_ioctl
#include "../src/native_serial_lines.c"
#undef ioctl
/* Compile and exercise the actual Windows branch on POSIX with a minimal
 * driver double. GLib and the private struct were included above: only this
 * module's Win32 calls are substituted, no real ports are opened. */
typedef guint DWORD;
typedef struct { guint DCBlength, fDtrControl, fRtsControl; } DCB;
enum { MS_CTS_ON=16, MS_DSR_ON=32, MS_RLSD_ON=128, MS_RING_ON=64,
       SETDTR=5, CLRDTR=6, SETRTS=3, CLRRTS=4, ERROR_INVALID_PARAMETER=87 };
static DCB configured;
static DWORD modem_bits, win_error;
static gboolean get_state_ok = TRUE, get_modem_ok = TRUE, escape_ok = TRUE;
static guint escape_calls;
static gboolean GetCommState(int port, DCB *dcb)
{ g_assert_cmpint(port, ==, 42); if (!get_state_ok) return FALSE; *dcb = configured; return TRUE; }
static gboolean GetCommModemStatus(int port, DWORD *bits)
{ g_assert_cmpint(port, ==, 42); *bits = modem_bits; return get_modem_ok; }
static gboolean EscapeCommFunction(int port, guint command)
{ g_assert_cmpint(port, ==, 42); g_assert_true(command >= 3 && command <= 6); ++escape_calls; return escape_ok; }
static gboolean SetCommBreak(int port) { g_assert_cmpint(port, ==, 42); return TRUE; }
static gboolean ClearCommBreak(int port) { g_assert_cmpint(port, ==, 42); return TRUE; }
static void SetLastError(DWORD error) { win_error = error; }
#define G_OS_WIN32
#define tio_native_lines win_lines
#define tio_native_lines_refresh win_refresh
#define tio_native_lines_set win_set
#define tio_native_lines_pulse_start win_pulse_start
#define line_acknowledged win_line_acknowledged
#include "../src/native_serial_lines.c"
#undef G_OS_WIN32
#undef tio_native_lines
#undef tio_native_lines_refresh
#undef tio_native_lines_set
#undef tio_native_lines_pulse_start
#undef line_acknowledged
static void actual_state(void)
{
    TioNativeSerial s = {0}; s.port = 42; s.connected = TRUE; g_mutex_init(&s.mutex);
    actual = TIOCM_DTR | TIOCM_CTS; supported = write_ok = TRUE; calls = 0;
    tio_native_lines_refresh(&s); TioNativeLines state = tio_native_lines(&s);
    g_assert_cmpuint(state.supported, ==, 63); g_assert_cmpuint(state.high, ==, TIO_LINE_DTR | TIO_LINE_CTS);
    g_assert_cmpuint(state.acknowledged, ==, 0);
    g_assert_true(tio_native_lines_set(&s, 0, FALSE));
    state = tio_native_lines(&s); g_assert_false(state.high & TIO_LINE_DTR);
    g_assert_cmpint(calls, ==, 3);
    gboolean restore = FALSE; actual |= TIOCM_DTR;
    g_assert_true(tio_native_lines_pulse_start(&s, 0, &restore)); g_assert_true(restore);
    g_assert_false(actual & TIOCM_DTR); g_assert_true(tio_native_lines_set(&s, 0, restore));
    g_assert_true(actual & TIOCM_DTR); actual &= ~TIOCM_DTR; tio_native_lines_refresh(&s);
    write_ok = FALSE; g_assert_false(tio_native_lines_set(&s, 0, TRUE));
    g_assert_false(tio_native_lines(&s).high & TIO_LINE_DTR); write_ok = TRUE;
    s.config.flow = 1; tio_native_lines_refresh(&s); state = tio_native_lines(&s);
    g_assert_false(state.supported & TIO_LINE_RTS);
    int before = calls; g_assert_false(tio_native_lines_set(&s, 1, TRUE)); g_assert_cmpint(calls, ==, before);
    g_assert_false(tio_native_lines_set(&s, 3, TRUE));
    s.stop = TRUE; breaks = 0; g_assert_true(tio_native_lines_set(&s, 2, TRUE)); g_assert_cmpint(breaks, ==, 0);
    s.connected = FALSE; state = tio_native_lines(&s);
    g_assert_false(state.connected); g_assert_cmpuint(state.supported, ==, 0); g_mutex_clear(&s.mutex);
}
static void unsupported_state(void)
{
    TioNativeSerial s = {0}; s.port = 42; s.connected = TRUE; g_mutex_init(&s.mutex);
    actual = TIOCM_DTR; supported = FALSE; tio_native_lines_refresh(&s);
    TioNativeLines state = tio_native_lines(&s); g_assert_true(state.connected);
    g_assert_cmpuint(state.supported, ==, 0); g_assert_cmpuint(state.high, ==, 0);
    s.stop = TRUE; g_assert_false(tio_native_lines(&s).connected); g_mutex_clear(&s.mutex);
    g_assert_false(tio_native_lines(NULL).connected); supported = TRUE;
}
static void windows_manual(void)
{
    TioNativeSerial s = {0}; s.port = 42; s.connected = TRUE; g_mutex_init(&s.mutex);
    configured = (DCB){sizeof(DCB), 1, 0}; modem_bits = MS_CTS_ON | MS_RING_ON;
    get_state_ok = get_modem_ok = escape_ok = TRUE; escape_calls = 0;
    win_refresh(&s); TioNativeLines state = win_lines(&s);
    g_assert_cmpuint(state.supported, ==, 63);
    g_assert_cmpuint(state.high, ==, TIO_LINE_DTR | TIO_LINE_CTS | TIO_LINE_RI);
    g_assert_cmpuint(state.acknowledged, ==, 3);
    g_assert_true(win_set(&s, 0, FALSE));
    /* DCB remains ENABLE. The driver acknowledged CLR; do not turn it high
     * again just because subsequent GetCommState returns initial config. */
    win_refresh(&s); g_assert_false(win_lines(&s).high & TIO_LINE_DTR);
    g_assert_true(win_set(&s, 1, TRUE)); g_assert_true(win_lines(&s).high & TIO_LINE_RTS);
    escape_ok = FALSE; g_assert_false(win_set(&s, 1, FALSE)); g_assert_true(win_lines(&s).high & TIO_LINE_RTS);
    get_modem_ok = FALSE; get_state_ok = FALSE; win_refresh(&s);
    state = win_lines(&s); g_assert_cmpuint(state.supported, ==, 3); g_assert_cmpuint(state.high, ==, 2);
    get_state_ok = get_modem_ok = escape_ok = TRUE;
    configured.fDtrControl = 2; configured.fRtsControl = 2; win_refresh(&s);
    g_assert_cmpuint(win_lines(&s).supported & 3, ==, 0);
    guint before = escape_calls; g_assert_false(win_set(&s, 0, TRUE));
    g_assert_cmpuint(escape_calls, ==, before); g_assert_cmpuint(win_error, ==, ERROR_INVALID_PARAMETER);
    configured.fDtrControl = 1; configured.fRtsControl = 1; s.config.flow = 1; win_refresh(&s);
    g_assert_false(win_lines(&s).supported & TIO_LINE_RTS);
    g_assert_false(win_set(&s, 1, TRUE));
    /* The real worker clears lines on status(FALSE). New session starts from
     * its own DCB rather than any previous successful command. */
    s.connected = FALSE; s.lines = (TioNativeLines){0}; s.config.flow = 0;
    win_refresh(&s); s.connected = TRUE; state = win_lines(&s);
    g_assert_cmpuint(state.high & 3, ==, 3);
    s.stop = TRUE; g_assert_false(win_lines(&s).connected); g_mutex_clear(&s.mutex);
}
static void success_feedback(void)
{
    TioNativeSerial s = {0}; s.port = 42; s.connected = TRUE; s.events = g_async_queue_new(); g_mutex_init(&s.mutex);
    supported = write_ok = TRUE; actual = 0;
    g_assert_true(tio_native_lines_set(&s, 0, TRUE));
    TioNativeEvent *e = g_async_queue_try_pop(s.events); g_assert_nonnull(e);
    g_assert_cmpint(e->kind, ==, TIO_NATIVE_STATUS); g_assert_true(e->connected);
    g_assert_nonnull(strstr(e->message, "DTR High")); g_assert_nonnull(strstr(e->message, "driver acknowledged"));
    g_free(e->message); g_free(e->device); g_free(e);
    write_ok = FALSE; g_assert_false(tio_native_lines_set(&s, 0, FALSE));
    g_assert_null(g_async_queue_try_pop(s.events)); write_ok = TRUE;
    g_async_queue_unref(s.events); g_mutex_clear(&s.mutex);
}
/* Compile the real widget with instrumented GTK mutation calls. This catches
 * setters even when GTK itself suppresses a same-value notify signal. */
static guint ui_setters;
static void counted_label(GtkLabel *w, const char *v) { ++ui_setters; gtk_label_set_text(w, v); }
static void counted_button(GtkButton *w, const char *v) { ++ui_setters; gtk_button_set_label(w, v); }
static void counted_sensitive(GtkWidget *w, gboolean v) { ++ui_setters; gtk_widget_set_sensitive(w, v); }
static void counted_visible(GtkWidget *w, gboolean v) { ++ui_setters; gtk_widget_set_visible(w, v); }
static void counted_tooltip(GtkWidget *w, const char *v) { ++ui_setters; gtk_widget_set_tooltip_text(w, v); }
static void counted_add(GtkWidget *w, const char *v) { ++ui_setters; gtk_widget_add_css_class(w, v); }
static void counted_remove(GtkWidget *w, const char *v) { ++ui_setters; gtk_widget_remove_css_class(w, v); }
#define gtk_accessible_update_property(...) (++ui_setters, gtk_accessible_update_property(__VA_ARGS__))
#define gtk_accessible_update_state(...) (++ui_setters, gtk_accessible_update_state(__VA_ARGS__))
#define gtk_label_set_text counted_label
#define gtk_button_set_label counted_button
#define gtk_widget_set_sensitive counted_sensitive
#define gtk_widget_set_visible counted_visible
#define gtk_widget_set_tooltip_text counted_tooltip
#define gtk_widget_add_css_class counted_add
#define gtk_widget_remove_css_class counted_remove
#include "../src/crt_lines.c"
#undef gtk_accessible_update_property
#undef gtk_accessible_update_state
#undef gtk_label_set_text
#undef gtk_button_set_label
#undef gtk_widget_set_sensitive
#undef gtk_widget_set_visible
#undef gtk_widget_set_tooltip_text
#undef gtk_widget_add_css_class
#undef gtk_widget_remove_css_class
static TioCrtLinesState sample;
static gboolean alternate_language, gtk_ready;
static guint command_calls, last_line;
static gboolean last_high;
static const char *ui_translate(const char *id)
{
    /* The provider reuses the same addresses across language changes. */
    static char high[16], break_label[16];
    if (!strcmp(id, "Asserted")) { g_strlcpy(high, alternate_language ? "Gesetzt" : "Asserted", sizeof high); return high; }
    if (!strcmp(id, "Break")) { g_strlcpy(break_label, alternate_language ? "Pause" : "Break", sizeof break_label); return break_label; }
    return id;
}
static TioCrtLinesState ui_state(GtkWidget *host) { (void)host; return sample; }
static void ui_command(GtkWidget *host, guint line, gboolean high)
{ (void)host; ++command_calls; last_line = line; last_high = high; }
static GtkWidget *new_controls(GtkWidget **host)
{
    *host = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    const TioCrtLinesAdapter adapter = {ui_translate, ui_state, ui_command};
    return g_object_ref_sink(tio_crt_lines_new(*host, &adapter));
}
static guint notifications;
static void notified(GObject *object, GParamSpec *spec, gpointer data)
{ (void)object; (void)spec; (void)data; ++notifications; }
static void watch_tree(GtkWidget *w)
{
    g_signal_connect(w, "notify", G_CALLBACK(notified), NULL);
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) watch_tree(c);
}
static void idle_samples(GtkWidget *row)
{
    ui_setters = notifications = 0;
    for (guint i = 0; i < 120; ++i) tio_crt_lines_refresh(row);
    g_assert_cmpuint(ui_setters, ==, 0); g_assert_cmpuint(notifications, ==, 0);
}
static void keycaps_and_idle(void)
{
    if (!gtk_ready) { g_test_skip("GTK display unavailable"); return; }
    alternate_language = FALSE;
    sample = (TioCrtLinesState){.connected=TRUE, .supported=63, .high=1};
    GtkWidget *host; GtkWidget *row = new_controls(&host);
    Lines *l = g_object_get_data(G_OBJECT(row), "crt-lines"); watch_tree(row);
    g_assert_true(gtk_widget_has_css_class(l->leds[0], "tio-status-led"));
    g_assert_true(gtk_widget_has_css_class(l->leds[0], "is-live"));
    g_assert_false(gtk_widget_has_css_class(l->leds[0], "is-reconnecting"));
    g_assert_true(gtk_widget_has_css_class(l->leds[1], "is-reconnecting"));
    g_assert_cmpstr(gtk_label_get_text(l->values[0]), ==, "Asserted");
    g_assert_cmpstr(l->accessible[0], ==, "DTR · Asserted");
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(l->buttons[2])), ==, "Break");
    int minimum, natural;
    gtk_widget_measure(row, GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural, NULL, NULL);
    g_assert_cmpint(natural, <, 960); g_assert_cmpint(tio_wrap_spacing(row), >=, 10);
    idle_samples(row);
    /* An actual low readback changes both text and the real built-in lamp. */
    sample.high = 0; tio_crt_lines_refresh(row);
    g_assert_cmpuint(ui_setters, >, 0);
    g_assert_false(gtk_widget_has_css_class(l->leds[0], "is-live"));
    g_assert_true(gtk_widget_has_css_class(l->leds[0], "is-reconnecting"));
    g_assert_cmpstr(gtk_label_get_text(l->values[0]), ==, "Released"); idle_samples(row);
    /* Configured/driver-acknowledged output must retain the existing marker. */
    sample.acknowledged = 3; tio_crt_lines_refresh(row);
    g_assert_nonnull(strstr(gtk_widget_get_tooltip_text(l->buttons[0]), "electrical level not measured"));
    g_assert_nonnull(strstr(l->descriptions[0], "driver-acknowledged")); idle_samples(row);
    sample.high = 1; tio_crt_lines_refresh(row); alternate_language = TRUE; tio_crt_lines_refresh(row);
    g_assert_cmpstr(gtk_label_get_text(l->values[0]), ==, "Gesetzt");
    g_assert_cmpstr(l->accessible[0], ==, "DTR · Gesetzt");
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(l->buttons[2])), ==, "Pause"); idle_samples(row);
    alternate_language = FALSE; g_object_unref(row); g_object_unref(host);
}
static void compact_unknown_and_commands(void)
{
    if (!gtk_ready) { g_test_skip("GTK display unavailable"); return; }
    alternate_language = FALSE; command_calls = 0; sample = (TioCrtLinesState){0};
    GtkWidget *host; GtkWidget *row = new_controls(&host);
    Lines *l = g_object_get_data(G_OBJECT(row), "crt-lines"); watch_tree(row);
    for (guint i = 0; i < 2; ++i) {
        g_assert_false(gtk_widget_get_sensitive(l->buttons[i]));
        g_assert_cmpstr(gtk_label_get_text(l->values[i]), ==, "—");
        g_assert_false(gtk_widget_has_css_class(l->leds[i], "is-live"));
        g_assert_false(gtk_widget_has_css_class(l->leds[i], "is-reconnecting"));
        g_assert_nonnull(strstr(l->accessible[i], "Unavailable"));
    }
    for (guint i = 0; i < 4; ++i) g_assert_false(gtk_widget_get_visible(l->inputs[i]));
    g_signal_emit_by_name(l->buttons[0], "clicked"); g_assert_cmpuint(command_calls, ==, 0); idle_samples(row);
    sample = (TioCrtLinesState){.connected=TRUE, .supported=1 | 4}; tio_crt_lines_refresh(row);
    g_assert_true(gtk_widget_get_visible(l->inputs[0]));
    g_assert_false(gtk_widget_get_visible(l->inputs[1]));
    g_signal_emit_by_name(l->buttons[0], "clicked");
    g_assert_cmpuint(command_calls, ==, 1); g_assert_cmpuint(last_line, ==, 0); g_assert_true(last_high);
    g_signal_emit_by_name(l->buttons[1], "clicked"); g_assert_cmpuint(command_calls, ==, 1);
    GdkModifierType mods = GDK_CONTROL_MASK | GDK_SHIFT_MASK;
    g_assert_true(key(NULL, GDK_KEY_F9, 0, mods, row));
    g_assert_cmpuint(command_calls, ==, 2); g_assert_cmpuint(last_line, ==, 2);
    g_assert_false(key(NULL, GDK_KEY_F7, 0, GDK_CONTROL_MASK, row));
    sample.busy = TRUE; tio_crt_lines_refresh(row);
    g_assert_true(key(NULL, GDK_KEY_F7, 0, mods, row));
    g_signal_emit_by_name(l->buttons[2], "clicked"); g_assert_cmpuint(command_calls, ==, 2); idle_samples(row);
    sample.connected = FALSE; tio_crt_lines_refresh(row);
    g_assert_false(gtk_widget_get_visible(l->inputs[0])); idle_samples(row);
    g_object_unref(host); tio_crt_lines_refresh(row); g_object_unref(row);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); gtk_ready = gtk_init_check();
    g_test_add_func("/w6/instrument/actual-state", actual_state);
    g_test_add_func("/w6/instrument/unsupported-disconnected", unsupported_state);
    g_test_add_func("/w6/instrument/windows-manual-config-and-ack", windows_manual);
    g_test_add_func("/w6/instrument/acknowledged-success-feedback", success_feedback);
    g_test_add_func("/w6/instrument/keycaps-led-language-idle", keycaps_and_idle);
    g_test_add_func("/w6/instrument/compact-unknown-and-commands", compact_unknown_and_commands);
    return g_test_run();
}
#else
int main(void) { return 77; }
#endif
