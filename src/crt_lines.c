/* SPDX-License-Identifier: GPL-3.0-only */
#include "crt_lines.h"
#include "ui_wrap_layout.h"
typedef struct {
    GWeakRef host;
    TioCrtLinesAdapter a;
    GtkWidget *buttons[3], *leds[6], *inputs[4];
    GtkLabel *values[6];
    TioCrtLinesState previous;
    gboolean sampled;
    gchar *words[9];
    gchar *accessible[6], *descriptions[6];
} Lines;
static const char *const ids[] = {
    "Asserted", "Released", "Unavailable", "Break", "Send Break",
    "Connect before controlling serial lines",
    "Configured or driver-acknowledged output; electrical level not measured",
    "Hardware support varies by adapter.", "Serial lines"
};
static const char *const names[] = {"DTR", "RTS", "CTS", "DSR", "DCD", "RI"};
static void sensitive(GtkWidget *w, gboolean value)
{ if (gtk_widget_get_sensitive(w) != value) gtk_widget_set_sensitive(w, value); }
static void visible(GtkWidget *w, gboolean value)
{ if (gtk_widget_get_visible(w) != value) gtk_widget_set_visible(w, value); }
static void label(GtkLabel *w, const char *text)
{ if (g_strcmp0(gtk_label_get_text(w), text)) gtk_label_set_text(w, text); }
static void tooltip(GtkWidget *w, const char *text)
{ if (g_strcmp0(gtk_widget_get_tooltip_text(w), text)) gtk_widget_set_tooltip_text(w, text); }
static void css(GtkWidget *w, const char *name, gboolean value)
{
    if (gtk_widget_has_css_class(w, name) == value) return;
    if (value) gtk_widget_add_css_class(w, name); else gtk_widget_remove_css_class(w, name);
}
static void accessible(Lines *l, guint i, GtkWidget *w, const char *value, const char *description)
{
    g_autofree gchar *text = g_strdup_printf("%s · %s", names[i], value);
    if (g_strcmp0(l->accessible[i], text)) {
        gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
        g_free(l->accessible[i]); l->accessible[i] = g_steal_pointer(&text);
    }
    if (g_strcmp0(l->descriptions[i], description)) {
        gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description, -1);
        g_free(l->descriptions[i]); l->descriptions[i] = g_strdup(description);
    }
}
static void command(Lines *l, guint line)
{
    g_autoptr(GtkWidget) host = g_weak_ref_get(&l->host); if (!host) return;
    TioCrtLinesState s = l->a.state(host);
    if (!s.connected || s.busy || (line < 2 && !(s.supported & (1u << line)))) return;
    l->a.command(host, line, !(s.high & (1u << line)));
}
static void clicked(GtkButton *button, gpointer data)
{
    Lines *l = g_object_get_data(G_OBJECT(data), "crt-lines");
    if (l) command(l, GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "crt-line")));
}
void tio_crt_lines_refresh(GtkWidget *controls)
{
    Lines *l = g_object_get_data(G_OBJECT(controls), "crt-lines"); if (!l) return;
    g_autoptr(GtkWidget) host = g_weak_ref_get(&l->host); if (!host) return;
    TioCrtLinesState s = l->a.state(host);
    /* No language-generation callback exists in this adapter. Compare borrowed
     * translations without allocating; copy only when the language changes. */
    gboolean language_changed = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(ids); ++i) {
        const char *word = l->a.translate ? l->a.translate(ids[i]) : ids[i];
        if (g_strcmp0(l->words[i], word)) {
            g_free(l->words[i]); l->words[i] = g_strdup(word); language_changed = TRUE;
        }
    }
    TioCrtLinesState p = l->previous;
    if (l->sampled && !language_changed && s.supported == p.supported && s.high == p.high &&
        s.connected == p.connected && s.busy == p.busy && s.acknowledged == p.acknowledged) return;
    l->previous = s; l->sampled = TRUE;
    for (guint i = 0; i < 6; ++i) {
        gboolean supported = s.connected && (s.supported & (1u << i));
        gboolean high = supported && (s.high & (1u << i));
        const char *value = l->words[!supported ? 2 : high ? 0 : 1];
        const char *description = l->words[!s.connected ? 5 : !supported ? 7 :
            i < 2 && (s.acknowledged & (1u << i)) ? 6 : 8];
        GtkWidget *w = i < 2 ? l->buttons[i] : l->inputs[i - 2];
        if (i < 2) sensitive(w, supported && !s.busy);
        else visible(w, supported);
        /* The physical lamp is decorative; text and accessible description
         * carry the same state, including the Windows driver-ack marker. */
        css(l->leds[i], "is-live", high);
        css(l->leds[i], "is-reconnecting", supported && !high);
        label(l->values[i], supported ? value : "—");
        tooltip(w, description);
        accessible(l, i, w, value, description);
    }
    sensitive(l->buttons[2], s.connected && !s.busy);
    if (g_strcmp0(gtk_button_get_label(GTK_BUTTON(l->buttons[2])), l->words[3]))
        gtk_button_set_label(GTK_BUTTON(l->buttons[2]), l->words[3]);
    tooltip(l->buttons[2], s.connected ? l->words[4] : l->words[5]);
}
static void lines_free(gpointer data)
{
    Lines *l = data; g_weak_ref_clear(&l->host);
    for (guint i = 0; i < G_N_ELEMENTS(l->words); ++i) g_free(l->words[i]);
    for (guint i = 0; i < 6; ++i) { g_free(l->accessible[i]); g_free(l->descriptions[i]); }
    g_free(l);
}
static GtkWidget *line_face(Lines *l, guint i)
{
    GtkWidget *face = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_widget_set_valign(face, GTK_ALIGN_CENTER);
    l->leds[i] = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(l->leds[i], "tio-status-led");
    gtk_widget_set_valign(l->leds[i], GTK_ALIGN_CENTER);
    gtk_accessible_update_state(GTK_ACCESSIBLE(l->leds[i]), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
    gtk_box_append(GTK_BOX(face), l->leds[i]);
    gtk_box_append(GTK_BOX(face), gtk_label_new(names[i]));
    l->values[i] = GTK_LABEL(gtk_label_new(""));
    gtk_widget_add_css_class(GTK_WIDGET(l->values[i]), "dim-label");
    gtk_box_append(GTK_BOX(face), GTK_WIDGET(l->values[i]));
    return face;
}
GtkWidget *tio_crt_lines_new(GtkWidget *host, const TioCrtLinesAdapter *a)
{
    GtkWidget *row = tio_ui_wrap_row(12); Lines *l = g_new0(Lines, 1); l->a = *a; g_weak_ref_init(&l->host, host);
    g_object_set_data_full(G_OBJECT(row), "crt-lines", l, lines_free);
    for (guint i = 0; i < 3; i++) {
        l->buttons[i] = gtk_button_new(); g_object_set_data(G_OBJECT(l->buttons[i]), "crt-line", GUINT_TO_POINTER(i));
        if (i < 2) gtk_button_set_child(GTK_BUTTON(l->buttons[i]), line_face(l, i));
        g_signal_connect_object(l->buttons[i], "clicked", G_CALLBACK(clicked), row, 0); gtk_box_append(GTK_BOX(row), l->buttons[i]);
    }
    for (guint i = 2; i < 6; ++i) {
        l->inputs[i - 2] = line_face(l, i);
        gtk_widget_add_css_class(l->inputs[i - 2], "session-status");
        gtk_box_append(GTK_BOX(row), l->inputs[i - 2]);
    }
    tio_crt_lines_refresh(row); return row;
}
static gboolean key(GtkEventControllerKey *c, guint keyval, guint code, GdkModifierType state, gpointer data)
{
    (void)c; (void)code;
    if ((state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_ALT_MASK | GDK_META_MASK)) != (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) return FALSE;
    if (keyval < GDK_KEY_F7 || keyval > GDK_KEY_F9) return FALSE;
    Lines *l = g_object_get_data(G_OBJECT(data), "crt-lines"); if (l) command(l, keyval - GDK_KEY_F7);
    return TRUE;
}
void tio_crt_lines_keys(GtkWidget *view, GtkWidget *controls)
{
    GtkEventController *keys = gtk_event_controller_key_new(); gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    /* Controller retains controls, which contains no reference back to view. */
    g_object_set_data_full(G_OBJECT(keys), "controls", g_object_ref(controls), g_object_unref);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(key), controls); gtk_widget_add_controller(view, keys);
}
