/* SPDX-License-Identifier: GPL-3.0-only */
/* Private implementation, included by analyzer.c after Analyzer and i18n. */
#include "analyzer_binary.h"
#include "serial_plotter.h"

typedef struct {
    GWeakRef owner;
    GWeakRef parent;
} AnalyzerPlotterAction;

static void analyzer_plotter_action_free(gpointer data)
{
    AnalyzerPlotterAction *action = data;
    g_weak_ref_clear(&action->owner);
    g_weak_ref_clear(&action->parent);
    g_free(action);
}

static void analyzer_plotter_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    AnalyzerPlotterAction *action = g_object_get_data(G_OBJECT(data), "analyzer-plotter-action");
    if (!action) return;
    g_autoptr(GtkWidget) owner = g_weak_ref_get(&action->owner);
    g_autoptr(GtkWindow) parent = g_weak_ref_get(&action->parent);
    /* A closed source must never fall back to another tab or the app window. */
    if (owner && parent) tio_plotter_open(owner, parent);
}

#define ANALYZER_FRAME_LIMIT 128u
#define ANALYZER_BYTE_LIMIT 4096u
typedef struct {
    guint64 id;
    gint64 time;
    gboolean received;
    gsize length;
    GBytes *bytes;
} AnalyzerFrame;
static void analyzer_frame_free(gpointer data)
{
    AnalyzerFrame *frame = data; g_bytes_unref(frame->bytes); g_free(frame);
}
static GPtrArray *analyzer_frames(GtkWidget *owner)
{
    GPtrArray *frames = g_object_get_data(G_OBJECT(owner), "analyzer-frames");
    if (!frames) {
        frames = g_ptr_array_new_with_free_func(analyzer_frame_free);
        g_object_set_data_full(G_OBJECT(owner), "analyzer-frames", frames, (GDestroyNotify)g_ptr_array_unref);
    }
    return frames;
}
void tio_analyzer_record_frame(GtkWidget *owner, gboolean received, const guint8 *bytes, gsize length, gint64 time)
{
    if (!owner || !bytes || !length) return;
    /* Feed original RX chunks before the binary inspector's retention limit. */
    if (received) tio_plotter_feed(owner, bytes, length);
    GPtrArray *frames = analyzer_frames(owner);
    AnalyzerFrame *frame = g_new0(AnalyzerFrame, 1);
    AnalyzerFrame *last = frames->len ? g_ptr_array_index(frames, frames->len - 1) : NULL;
    frame->id = last ? last->id + 1 : 1;
    frame->received = received; frame->time = time; frame->length = length;
    frame->bytes = g_bytes_new(bytes, MIN(length, ANALYZER_BYTE_LIMIT));
    if (frames->len == ANALYZER_FRAME_LIMIT) g_ptr_array_remove_index(frames, 0);
    g_ptr_array_add(frames, frame);
}
static void binary_show(Analyzer *view)
{
    gtk_widget_set_visible(GTK_WIDGET(view->binary_badge), FALSE);
    guint index = gtk_drop_down_get_selected(view->binary_choice);
    if (index >= view->binary_ids->len) return;
    guint64 id = g_array_index(view->binary_ids, guint64, index);
    AnalyzerFrame *frame = NULL;
    for (guint i = 0; i < view->frames->len; ++i) {
        AnalyzerFrame *candidate = g_ptr_array_index(view->frames, i);
        if (candidate->id == id) { frame = candidate; break; }
    }
    if (!frame) { gtk_label_set_text(view->binary_result, _("Selected frame expired; choose a recent frame")); return; }
    view->binary_selected = id;
    gsize n; const guint8 *p = g_bytes_get_data(frame->bytes, &n);
    g_autoptr(GString) text = g_string_new(NULL);
    g_string_append_printf(text, _("%s · %zu bytes · timestamp %lld µs\n"),
        frame->received ? "RX" : "TX", frame->length, (long long)frame->time);
    for (gsize i = 0; i < MIN(n, 64u); ++i) g_string_append_printf(text, "%02X%s", p[i], i + 1 == MIN(n, 64u) ? "" : " ");
    if (n > 64) g_string_append(text, " …");
    g_string_append_c(text, '\n');
    if (frame->length != n) {
        g_string_append(text, _("Frame exceeds 4096-byte inspection limit; checksums not evaluated"));
    } else {
        TioBinaryInspection r = tio_binary_inspect(p, n);
        const char *classification = n < 5 ? _("Too short for Modbus RTU") : r.plausible
            ? (r.crc_ok ? _("Plausible Modbus RTU · CRC valid") : _("Plausible Modbus RTU · bad CRC"))
            : _("Unclassified binary / noise; no supported Modbus shape");
        g_string_append_printf(text, "%s\n", classification);
        if (r.plausible) {
            const char *badge = r.crc_ok ? _("CRC OK") : _("CRC BAD");
            gtk_label_set_text(view->binary_badge, badge);
            gtk_accessible_update_property(GTK_ACCESSIBLE(view->binary_badge),
                GTK_ACCESSIBLE_PROPERTY_LABEL, badge, -1);
            gtk_widget_remove_css_class(GTK_WIDGET(view->binary_badge), r.crc_ok ? "crc-bad" : "crc-ok");
            gtk_widget_add_css_class(GTK_WIDGET(view->binary_badge), r.crc_ok ? "crc-ok" : "crc-bad");
            gtk_widget_set_visible(GTK_WIDGET(view->binary_badge), TRUE);
        }
        if (r.plausible) g_string_append_printf(text, _("RTU candidate: slave %u · function 0x%02X · payload %zu bytes\n"), r.slave, r.function, r.payload_length);
        if (r.plausible) g_string_append_printf(text, _("CRC16 LE expected %02X %02X · received %02X %02X\n"),
            r.crc_expected & 255, r.crc_expected >> 8, r.crc_received & 255, r.crc_received >> 8);
        g_string_append(text, _("Checksum matches: "));
        if (!r.matches) g_string_append(text, _("None"));
        const char *names[] = {"Modbus CRC16 LE", "CRC-16/CCITT-FALSE BE", "LRC", "XOR"};
        gboolean separator = FALSE;
        for (guint i = 0; i < G_N_ELEMENTS(names); ++i) if (r.matches & (1u << i)) {
            if (separator) g_string_append(text, ", ");
            g_string_append(text, names[i]); separator = TRUE;
        }
        if (r.match_count > 1) g_string_append(text, _(" · Ambiguous: multiple checksum matches"));
    }
    gtk_label_set_text(view->binary_result, text->str);
}
static void binary_changed(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)object; (void)spec; Analyzer *view = data;
    if (!view->binary_refreshing) { view->binary_live = FALSE; binary_show(view); }
}
static void binary_refresh(Analyzer *view)
{
    AnalyzerFrame *last = view->frames->len ? g_ptr_array_index(view->frames, view->frames->len - 1) : NULL;
    guint64 revision = last ? last->id : 0;
    if (view->binary_revision == revision) return;
    view->binary_revision = revision;
    guint64 selected = view->binary_selected;
    view->binary_refreshing = TRUE;
    GtkStringList *names = gtk_string_list_new(NULL);
    g_array_set_size(view->binary_ids, 0);
    guint next = GTK_INVALID_LIST_POSITION;
    for (guint i = 0; i < view->frames->len; ++i) {
        AnalyzerFrame *frame = g_ptr_array_index(view->frames, i);
        g_autofree gchar *name = g_strdup_printf("#%" G_GUINT64_FORMAT " %s · %zu B", frame->id, frame->received ? "RX" : "TX", frame->length);
        gtk_string_list_append(names, name); g_array_append_val(view->binary_ids, frame->id);
        if (selected == frame->id) next = i;
    }
    /* Live latest follows arrivals; an explicit dropdown choice stays pinned. */
    if (view->binary_live && view->frames->len) next = view->frames->len - 1;
    gtk_drop_down_set_model(view->binary_choice, G_LIST_MODEL(names)); g_object_unref(names);
    gtk_drop_down_set_selected(view->binary_choice, next);
    view->binary_refreshing = FALSE;
    gtk_widget_set_visible(GTK_WIDGET(view->binary_badge), FALSE);
    if (selected && last && next == GTK_INVALID_LIST_POSITION)
        gtk_label_set_text(view->binary_result, _("Selected frame expired; choose a recent frame"));
    else if (!last) gtk_label_set_text(view->binary_result, _("No retained RX/TX binary frames"));
    else binary_show(view);
}
static void binary_clear(Analyzer *view)
{
    g_ptr_array_set_size(view->frames, 0);
    g_array_set_size(view->binary_ids, 0);
    view->binary_selected = 0; view->binary_live = TRUE; view->binary_revision = G_MAXUINT64;
    binary_refresh(view);
}
static void binary_latest(GtkButton *button, gpointer data)
{
    (void)button; Analyzer *view = data;
    view->binary_live = TRUE; view->binary_revision = G_MAXUINT64;
    binary_refresh(view);
}
void tio_analyzer_set_frame_source(GtkWidget *window, GtkWidget *owner)
{
    Analyzer *view = g_object_get_data(G_OBJECT(window), "analyzer");
    if (!view || !owner) return;
    AnalyzerPlotterAction *action = g_object_get_data(G_OBJECT(window), "analyzer-plotter-action");
    if (action) g_weak_ref_set(&action->owner, owner);
    GPtrArray *frames = analyzer_frames(owner);
    if (frames == view->frames) return;
    g_ptr_array_unref(view->frames); view->frames = g_ptr_array_ref(frames);
    g_array_set_size(view->binary_ids, 0); view->binary_selected = 0; view->binary_live = TRUE; view->binary_revision = G_MAXUINT64;
    binary_refresh(view);
}
static void binary_expanded(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)spec;
    if (gtk_expander_get_expanded(GTK_EXPANDER(object))) binary_refresh(data);
}
static GtkWidget *binary_panel(Analyzer *view)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *plotter = gtk_button_new_with_label(_("Telemetry Plotter…"));
    gtk_widget_set_name(plotter, "telemetry-plotter-launch");
    gtk_widget_set_halign(plotter, GTK_ALIGN_START);
    gtk_widget_set_tooltip_text(plotter, _("Plot received telemetry from this source, including recording playback"));
    AnalyzerPlotterAction *action = g_new0(AnalyzerPlotterAction, 1);
    /* Replay uses this window as its independent, offline RX owner. Live
     * launchers replace only the owner through set_frame_source below. */
    g_weak_ref_init(&action->owner, view->window);
    g_weak_ref_init(&action->parent, view->window);
    g_object_set_data_full(G_OBJECT(view->window), "analyzer-plotter-action", action, analyzer_plotter_action_free);
    g_signal_connect_object(plotter, "clicked", G_CALLBACK(analyzer_plotter_clicked), view->window, 0);
    gtk_box_append(GTK_BOX(panel), plotter);
    GtkWidget *expander = gtk_expander_new(_("Binary frame inspector"));
    view->binary_expander = GTK_EXPANDER(expander);
    g_signal_connect(expander, "notify::expanded", G_CALLBACK(binary_expanded), view);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *actions = tio_adaptive_wrap_box_new(6);
    view->binary_choice = GTK_DROP_DOWN(gtk_drop_down_new(NULL, NULL));
    tio_adaptive_dropdown_configure(view->binary_choice, FALSE);
    gtk_widget_set_tooltip_text(GTK_WIDGET(view->binary_choice), _("Select a retained RX/TX transport chunk (latest 128)"));
    GtkWidget *latest = gtk_button_new_with_label(_("Inspect latest frame"));
    g_signal_connect(latest, "clicked", G_CALLBACK(binary_latest), view);
    g_signal_connect(view->binary_choice, "notify::selected", G_CALLBACK(binary_changed), view);
    tio_adaptive_wrap_box_append(actions, GTK_WIDGET(view->binary_choice));
    tio_adaptive_wrap_box_append(actions, latest); gtk_box_append(GTK_BOX(box), actions);
    view->binary_badge = GTK_LABEL(gtk_label_new(NULL));
    gtk_widget_set_halign(GTK_WIDGET(view->binary_badge), GTK_ALIGN_START);
    gtk_widget_add_css_class(GTK_WIDGET(view->binary_badge), "crc-badge");
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        ".crc-badge { padding: 4px 10px; border-radius: 999px; border: 1px solid; font-weight: 600; color: @theme_fg_color; }"
        ".crc-badge.crc-ok { border-color: @success_color; background: alpha(@success_color, 0.12); }"
        ".crc-badge.crc-bad { border-color: @error_color; background: alpha(@error_color, 0.12); }");
    gtk_style_context_add_provider(gtk_widget_get_style_context(GTK_WIDGET(view->binary_badge)),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    gtk_widget_set_visible(GTK_WIDGET(view->binary_badge), FALSE);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(view->binary_badge));
    gtk_widget_set_tooltip_text(latest, _("\nMatches are evidence only. Transport chunks may split or combine protocol frames. CRC excludes its final 2 bytes; LRC/XOR exclude the final byte. CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, xorout 0, big-endian trailer."));
    view->binary_result = GTK_LABEL(gtk_label_new(_("No retained RX/TX binary frames")));
    tio_dialog_wrap(view->binary_result); gtk_label_set_selectable(view->binary_result, TRUE);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(view->binary_result));
    gtk_expander_set_child(GTK_EXPANDER(expander), box);
    gtk_box_append(GTK_BOX(panel), expander);
    return panel;
}
