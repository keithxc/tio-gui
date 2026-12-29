/* SPDX-License-Identifier: GPL-3.0-only */
#include "analyzer.h"
#include "capture.h"
#include "plugin_ui.h"
#include <math.h>
#include <string.h>
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif
#include "workspace_ui.h"
#include "dialog_layout.h"
#include "ui_adaptive_controls.h"

typedef struct { double x, y; } Point;
typedef struct {
    GtkWidget *window;
    TioLogModel *model;
    gboolean owns_model;
    TioReplay *replay;
    GtkWidget *replay_controls;
    GtkCheckButton *replay_pause, *replay_hex;
    GtkSpinButton *replay_speed;
    GtkLabel *replay_status, *replay_event_status;
    guint load_serial, rules_serial;
    gboolean replay_status_locked;
    GCancellable *rule_cancel;
    GtkEntry *filter_entry, *fields_entry, *extract_entry;
    GtkCheckButton *regex, *sensitive, *follow, *levels[TIO_LOG_LEVELS], *curves[3];
    GtkSpinButton *point_limit;
    GtkTextView *list;
    GtkBox *details;
    GPtrArray *frames;
    GArray *binary_ids;
    GtkDropDown *binary_choice;
    GtkLabel *binary_result, *binary_badge;
    GtkExpander *binary_expander;
    guint64 binary_revision, binary_selected;
    gboolean binary_refreshing, binary_live;
    GtkLabel *status;
    GtkDrawingArea *plot;
    GArray *ids, *points[3];
    TioLogFilter *filter, *extractor;
    guint timer;
    guint64 revision, level_counts[TIO_LOG_LEVELS];
    gboolean rebuild, updating;
    gchar *field_names[3];
} Analyzer;

#include "analyzer_frames.h"

static void plot_text(GtkWidget *widget, cairo_t *cr, double x, double y, const char *text)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(widget, text);
    int available = MAX(1, gtk_widget_get_width(widget) - (int)x - 6);
    pango_layout_set_width(layout, available * PANGO_SCALE);
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    int text_height;
    pango_layout_get_pixel_size(layout, NULL, &text_height);
    y = MIN(y, MAX(0, gtk_widget_get_height(widget) - text_height - 2));
    cairo_move_to(cr, x, y); pango_cairo_show_layout(cr, layout); g_object_unref(layout);
}

static void draw_plot(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    GtkWidget *widget = GTK_WIDGET(area);
    Analyzer *view = data;
    double minimum = INFINITY, maximum = -INFINITY, first = INFINITY, last = -INFINITY;
    for (guint k = 0; k < 3; ++k) {
        if (!gtk_check_button_get_active(view->curves[k])) continue;
        for (guint i = 0; i < view->points[k]->len; ++i) {
            Point p = g_array_index(view->points[k], Point, i);
            minimum = MIN(minimum, p.y); maximum = MAX(maximum, p.y);
            first = MIN(first, p.x); last = MAX(last, p.x);
        }
    }
    cairo_set_source_rgb(cr, 0.063, 0.071, 0.082); cairo_paint(cr);
    cairo_set_source_rgba(cr, 0.92, 0.90, 0.86, 0.08); cairo_set_line_width(cr, 1.0);
    for (int g = 1; g < 4; ++g) { double gy = 15 + g * (height - 45) / 4.0; cairo_move_to(cr, 65, gy); cairo_line_to(cr, width - 15, gy); }
    for (int g = 1; g < 6; ++g) { double gx = 65 + g * (width - 80) / 6.0; cairo_move_to(cr, gx, 15); cairo_line_to(cr, gx, height - 30); }
    cairo_stroke(cr); cairo_set_source_rgb(cr, 0.78, 0.76, 0.72);
    if (!isfinite(minimum)) { plot_text(widget, cr, 16, 16, _("Select numeric fields to plot")); return; }
    gboolean constant = maximum == minimum;
    if (last == first) last += 1;
    char label[80]; g_snprintf(label, sizeof label, "%.5g", maximum); plot_text(widget, cr, 6, 6, label);
    g_snprintf(label, sizeof label, "%.5g", minimum); plot_text(widget, cr, 6, height - 38, label);
    g_snprintf(label, sizeof label, "%.3g s", last - first); plot_text(widget, cr, MAX(80, width - 90), height - 20, label);
    const double colors[3][3] = {{0.95, 0.42, 0.21}, {0.26, 0.82, 0.51}, {0.95, 0.77, 0.32}};
    for (guint k = 0; k < 3; ++k) {
        if (!gtk_check_button_get_active(view->curves[k])) continue;
        cairo_set_source_rgb(cr, colors[k][0], colors[k][1], colors[k][2]); cairo_set_line_width(cr, 2.0); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        for (guint i = 0; i < view->points[k]->len; ++i) {
            Point p = g_array_index(view->points[k], Point, i);
            double x = 65 + (p.x - first) / (last - first) * MAX(1, width - 80);
            double span = maximum - minimum;
            double ratio = constant ? 0.5 : isfinite(span) ? (maximum - p.y) / span
                : (maximum / 2 - p.y / 2) / (maximum / 2 - minimum / 2);
            double y = 15 + ratio * MAX(1, height - 45);
            if (!i) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
        }
        cairo_stroke(cr);
    }
}

static void append_json(GtkBox *box, const char *name, JsonNode *node, guint depth, guint *budget)
{
    if (!*budget || depth > 16) return;
    --*budget;
    if (JSON_NODE_HOLDS_OBJECT(node) || JSON_NODE_HOLDS_ARRAY(node)) {
        GtkWidget *expander = gtk_expander_new(name);
        gtk_expander_set_expanded(GTK_EXPANDER(expander), depth < 2);
        GtkWidget *children = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
        gtk_widget_set_margin_start(children, 12);
        gtk_expander_set_child(GTK_EXPANDER(expander), children);
        gtk_box_append(box, expander);
        if (depth >= 16) return;
        if (JSON_NODE_HOLDS_OBJECT(node)) {
            JsonObject *object = json_node_get_object(node);
            JsonObjectIter iter; const char *key; JsonNode *value;
            json_object_iter_init(&iter, object);
            while (*budget && json_object_iter_next(&iter, &key, &value))
                append_json(GTK_BOX(children), key, value, depth + 1, budget);
        } else {
            JsonArray *array = json_node_get_array(node);
            for (guint i = 0; i < json_array_get_length(array) && *budget; ++i) {
                g_autofree gchar *index = g_strdup_printf("[%u]", i);
                append_json(GTK_BOX(children), index, json_array_get_element(array, i), depth + 1, budget);
            }
        }
        return;
    }
    g_autoptr(JsonGenerator) generator = json_generator_new();
    json_generator_set_root(generator, node);
    g_autofree gchar *json = json_generator_to_data(generator, NULL);
    char number[80];
    if (JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_DOUBLE) {
        g_ascii_formatd(number, sizeof number, "%.15g", json_node_get_double(node));
        g_free(json); json = g_strdup(number);
    }
    const char *value = JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING
        ? json_node_get_string(node) : json;
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *key = gtk_label_new(name);
    tio_dialog_wrap(GTK_LABEL(key));
    gtk_widget_add_css_class(key, "heading");
    GtkWidget *label = gtk_label_new(value);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    tio_dialog_wrap(GTK_LABEL(label));
    gtk_box_append(GTK_BOX(row), key); gtk_box_append(GTK_BOX(row), label);
    gtk_box_append(box, row);
}

static void select_entry(GtkGestureClick *gesture, int presses, double x, double y, gpointer data)
{
    (void)gesture; (void)presses; (void)x; (void)y;
    Analyzer *view = data;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view->list);
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(buffer, &iter, gtk_text_buffer_get_insert(buffer));
    gint line = gtk_text_iter_get_line(&iter);
    if (line < 0 || (guint)line >= view->ids->len) return;
    guint64 id = g_array_index(view->ids, guint64, (guint)line);
    const GQueue *entries = tio_log_model_entries(view->model);
    for (GList *item = entries->head; item; item = item->next) {
        TioLogEntry *entry = item->data;
        if (entry->id != id) continue;
        GtkWidget *child;
        while ((child = gtk_widget_get_first_child(GTK_WIDGET(view->details)))) gtk_box_remove(view->details, child);
        GtkWidget *raw = gtk_label_new(entry->text);
        tio_dialog_wrap(GTK_LABEL(raw)); gtk_label_set_selectable(GTK_LABEL(raw), TRUE);
        gtk_box_append(view->details, raw);
        g_autoptr(JsonNode) fields = tio_log_entry_fields(entry);
        guint budget = 256;
        append_json(view->details, _("Fields"), fields, 0, &budget);
        break;
    }
    gtk_check_button_set_active(view->follow, FALSE);
}

static void open_plugin(GtkButton *button, gpointer data)
{
    (void)button; Analyzer *view = data;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view->list); GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(buffer, &iter, gtk_text_buffer_get_insert(buffer));
    guint line = (guint)gtk_text_iter_get_line(&iter);
    if (line >= view->ids->len) { gtk_label_set_text(view->status, _("Select a retained log entry first")); return; }
    guint64 id = g_array_index(view->ids, guint64, line);
    const GQueue *entries = tio_log_model_entries(view->model);
    for (GList *item = entries->head; item; item = item->next) {
        TioLogEntry *entry = item->data;
        if (entry->id == id) { tio_plugin_window(GTK_WINDOW(view->window), entry->text); return; }
    }
}

static void rebuild(Analyzer *view)
{
    const GQueue *entries = tio_log_model_entries(view->model);
    g_autoptr(GPtrArray) matches = g_ptr_array_new();
    for (GList *item = entries->head; item; item = item->next)
        if (tio_log_filter_matches(view->filter, item->data)) g_ptr_array_add(matches, item->data);
    g_autoptr(GString) text = g_string_new(NULL);
    g_array_set_size(view->ids, 0);
    guint start = matches->len > 1000 ? matches->len - 1000 : 0;
    for (guint i = start; i < matches->len; ++i) {
        TioLogEntry *entry = g_ptr_array_index(matches, i);
        for (const char *p = entry->text; *p; ++p) {
            if (*p == '\n') g_string_append(text, "\\n");
            else if (*p == '\r') g_string_append(text, "\\r");
            else if ((guint8)p[0] == 0xe2 && (guint8)p[1] == 0x80 &&
                     ((guint8)p[2] == 0xa8 || (guint8)p[2] == 0xa9)) {
                g_string_append(text, (guint8)p[2] == 0xa8 ? "\\u2028" : "\\u2029"); p += 2;
            } else g_string_append_c(text, *p);
        }
        g_string_append_c(text, '\n');
        g_array_append_val(view->ids, entry->id);
    }
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view->list);
    view->updating = TRUE;
    gtk_text_buffer_set_text(buffer, text->str, (gint)text->len);
    if (gtk_check_button_get_active(view->follow)) tio_ui_scroll_text_to_bottom(view->list, NULL);
    view->updating = FALSE;
    guint limit = (guint)gtk_spin_button_get_value_as_int(view->point_limit);
    for (guint k = 0; k < 3; ++k) {
        g_array_set_size(view->points[k], 0);
        if (!view->field_names[k] || !*view->field_names[k]) continue;
        for (gint i = (gint)matches->len - 1; i >= 0 && view->points[k]->len < limit; --i) {
            TioLogEntry *entry = g_ptr_array_index(matches, (guint)i);
            double value;
            gboolean found = view->extractor ? tio_log_filter_number(view->extractor, entry, view->field_names[k], &value)
                : tio_log_entry_number(entry, view->field_names[k], &value);
            if (found) {
                Point point = {(double)entry->time_us / 1000000.0, value};
                g_array_append_val(view->points[k], point);
            }
        }
    }
    gtk_widget_queue_draw(GTK_WIDGET(view->plot));
    g_autofree gchar *status = g_strdup_printf(_("%u retained · %u matching · showing latest %u · regex limits: %llu"),
        entries->length, matches->len, view->ids->len, (unsigned long long)tio_log_filter_limited(view->filter));
    tio_ui_set_label_if_changed(view->status, status);
    view->revision = tio_log_model_revision(view->model);
    view->rebuild = FALSE;
}

static gboolean tick(gpointer data)
{
    Analyzer *view = data;
    if (gtk_expander_get_expanded(view->binary_expander)) binary_refresh(view);
    if (view->replay && !view->replay_status_locked) {
        g_autofree gchar *progress = g_strdup_printf(tio_replay_finished(view->replay)
            ? _("Replay complete: %u/%u events") : _("Replay: %u/%u events"),
            tio_replay_position(view->replay), tio_replay_count(view->replay));
        tio_ui_set_label_if_changed(view->replay_status, progress);
    }
    for (guint i = 0; i < TIO_LOG_LEVELS; ++i) {
        guint64 count = tio_log_model_count(view->model, (TioLogLevel)i);
        if (count == view->level_counts[i]) continue;
        view->level_counts[i] = count;
        g_autofree gchar *label = g_strdup_printf("%s: %" G_GUINT64_FORMAT, tio_log_level_name((TioLogLevel)i), count);
        gtk_check_button_set_label(view->levels[i], label);
    }
    if (view->rebuild || (gtk_check_button_get_active(view->follow) && view->revision != tio_log_model_revision(view->model))) rebuild(view);
    return G_SOURCE_CONTINUE;
}

static void apply_filter(GtkWidget *widget, gpointer data)
{
    (void)widget;
    Analyzer *view = data;
    if (view->updating) return;
    guint mask = 0;
    for (guint i = 0; i < TIO_LOG_LEVELS; ++i) if (gtk_check_button_get_active(view->levels[i])) mask |= 1u << i;
    g_autoptr(GError) error = NULL;
    TioLogFilter *filter = tio_log_filter_new(gtk_editable_get_text(GTK_EDITABLE(view->filter_entry)),
        gtk_check_button_get_active(view->regex), gtk_check_button_get_active(view->sensitive), mask, &error);
    if (!filter) { gtk_label_set_text(view->status, error->message); return; }
    TioLogFilter *extractor = NULL;
    const char *pattern = gtk_editable_get_text(GTK_EDITABLE(view->extract_entry));
    if (*pattern) {
        extractor = tio_log_filter_new(pattern, TRUE, TRUE, 127, &error);
        if (!extractor) { tio_log_filter_free(filter); gtk_label_set_text(view->status, error->message); return; }
    }
    tio_log_filter_free(view->filter); view->filter = filter;
    tio_log_filter_free(view->extractor); view->extractor = extractor;
    g_auto(GStrv) fields = g_strsplit(gtk_editable_get_text(GTK_EDITABLE(view->fields_entry)), ",", 4);
    guint count = g_strv_length(fields);
    for (guint i = 0; i < 3; ++i) {
        g_free(view->field_names[i]);
        view->field_names[i] = g_strdup(i < count ? g_strstrip(fields[i]) : "");
        gtk_check_button_set_label(view->curves[i], *view->field_names[i] ? view->field_names[i] : "—");
    }
    view->rebuild = TRUE;
}

#include "analyzer_rules.h"

static void curve_changed(GtkCheckButton *button, gpointer data)
{
    (void)button;
    gtk_widget_queue_draw(GTK_WIDGET(((Analyzer *)data)->plot));
}
static void selection_changed(GtkTextBuffer *buffer, const GParamSpec *spec, gpointer data)
{
    (void)spec;
    Analyzer *view = data;
    if (!view->updating && gtk_text_buffer_get_has_selection(buffer)) gtk_check_button_set_active(view->follow, FALSE);
}

static void export_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    GWeakRef *weak = data;
    g_autoptr(GObject) window = g_weak_ref_get(weak);
    g_weak_ref_clear(weak); g_free(weak);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window))) return;
    Analyzer *view = g_object_get_data(window, "analyzer");
    if (!file) return;
    g_autofree gchar *path = g_file_get_path(file);
    if (!path) { gtk_label_set_text(view->status, _("Choose a local CSV file")); return; }
    g_autofree gchar *csv = tio_log_model_csv(view->model, view->filter);
    if (!g_file_set_contents(path, csv, -1, &error)) gtk_label_set_text(view->status, error->message);
    else gtk_label_set_text(view->status, _("Filtered CSV exported"));
}
static void export_csv(GtkButton *button, gpointer data)
{
    (void)button;
    Analyzer *view = data;
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_initial_name(dialog, "serial-analysis.csv");
    GWeakRef *weak = g_new0(GWeakRef, 1); g_weak_ref_init(weak, view->window);
    gtk_file_dialog_save(dialog, GTK_WINDOW(view->window), NULL, export_finished, weak);
}
static void clear_analysis(GtkButton *button, gpointer data)
{
    (void)button;
    Analyzer *view = data;
    tio_log_model_clear(view->model);
    binary_clear(view);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view->details)))) gtk_box_remove(view->details, child);
    view->rebuild = TRUE;
}
static void free_analyzer(gpointer data)
{
    Analyzer *view = data;
    if (view->timer) g_source_remove(view->timer);
    g_cancellable_cancel(view->rule_cancel);
    g_clear_object(&view->rule_cancel);
    tio_replay_free(view->replay);
    if (view->owns_model) tio_log_model_free(view->model);
    tio_log_filter_free(view->filter); tio_log_filter_free(view->extractor);
    g_ptr_array_unref(view->frames); g_array_unref(view->binary_ids);
    g_array_unref(view->ids);
    for (guint i = 0; i < 3; ++i) { g_array_unref(view->points[i]); g_free(view->field_names[i]); }
    g_free(view);
}

#include "analyzer_replay.h"

static GtkWidget *analyzer_panel(GtkBox *parent)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_add_css_class(panel, "tio-card");
    gtk_box_append(parent, panel);
    return panel;
}

/* Keep input guidance visible while editing, with real height-for-width
 * wrapping rather than a single-line GtkEntry placeholder. */
static GtkWidget *analyzer_entry_field(GtkEntry *entry, const char *hint)
{
    GtkWidget *field = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *label = gtk_label_new(hint);
    tio_dialog_wrap(GTK_LABEL(label));
    gtk_widget_set_hexpand(field, TRUE);
    gtk_widget_set_hexpand(GTK_WIDGET(entry), TRUE);
    gtk_editable_set_width_chars(GTK_EDITABLE(entry), 1);
    gtk_accessible_update_relation(GTK_ACCESSIBLE(entry),
        GTK_ACCESSIBLE_RELATION_LABELLED_BY, label, NULL, -1);
    gtk_box_append(GTK_BOX(field), label);
    gtk_box_append(GTK_BOX(field), GTK_WIDGET(entry));
    return field;
}

GtkWidget *tio_analyzer_new(GtkWindow *parent, TioLogModel *model)
{
    Analyzer *view = g_new0(Analyzer, 1);
    view->binary_ids = g_array_new(FALSE, FALSE, sizeof(guint64));
    view->binary_live = TRUE;
    view->model = model; view->rebuild = TRUE;
    view->rule_cancel = g_cancellable_new();
    view->ids = g_array_new(FALSE, FALSE, sizeof(guint64));
    for (guint i = 0; i < 3; ++i) view->points[i] = g_array_new(FALSE, FALSE, sizeof(Point));
    view->window = gtk_window_new();
    view->frames = g_ptr_array_ref(analyzer_frames(view->window));
    gtk_window_set_title(GTK_WINDOW(view->window), _("Serial log analysis"));
    gtk_window_set_transient_for(GTK_WINDOW(view->window), parent);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(view->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(view->window), 960, 700);
    g_object_set_data_full(G_OBJECT(view->window), "analyzer", view, free_analyzer);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 16); gtk_widget_set_margin_bottom(root, 16);
    gtk_widget_set_margin_start(root, 16); gtk_widget_set_margin_end(root, 16);
    GtkWidget *body_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(body_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(body_scroll), root);
    gtk_window_set_child(GTK_WINDOW(view->window), body_scroll);
    GtkWidget *filter_panel = analyzer_panel(GTK_BOX(root));
    GtkWidget *filters = tio_adaptive_wrap_box_new(6);
    view->filter_entry = GTK_ENTRY(gtk_entry_new());
    GtkWidget *filter_field = analyzer_entry_field(view->filter_entry, _("Filter received lines"));
    view->regex = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Regex")));
    view->sensitive = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Case sensitive")));
    view->follow = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Follow")));
    gtk_check_button_set_active(view->follow, TRUE);
    GtkWidget *apply = gtk_button_new_with_label(_("Apply"));
    GtkWidget *filter_actions = tio_adaptive_wrap_box_new(6);
    gtk_widget_set_valign(filter_actions, GTK_ALIGN_END);
    gtk_widget_set_valign(GTK_WIDGET(view->regex), GTK_ALIGN_CENTER);
    gtk_widget_set_valign(GTK_WIDGET(view->sensitive), GTK_ALIGN_CENTER);
    gtk_widget_set_valign(apply, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(GTK_WIDGET(view->follow), GTK_ALIGN_CENTER);
    GtkWidget *export = gtk_button_new_with_label(_("Export filtered CSV…"));
    tio_adaptive_wrap_box_append(filter_actions, GTK_WIDGET(view->regex));
    tio_adaptive_wrap_box_append(filter_actions, GTK_WIDGET(view->sensitive));
    tio_adaptive_wrap_box_append(filter_actions, apply);
    tio_adaptive_wrap_box_append(filter_actions, GTK_WIDGET(view->follow));
    tio_adaptive_wrap_box_append(filters, filter_field);
    tio_adaptive_wrap_box_append(filters, filter_actions);
    gtk_box_append(GTK_BOX(filter_panel), filters);
    GtkWidget *rules_row = tio_adaptive_wrap_box_new(6);
    const char *rule_labels[] = {_("Load parser rules…"), _("Save parser rules…")};
    for (guint i = 0; i < 2; ++i) {
        GtkWidget *button = gtk_button_new_with_label(rule_labels[i]);
        g_object_set_data(G_OBJECT(button), "save", GINT_TO_POINTER(i == 1));
        g_signal_connect(button, "clicked", G_CALLBACK(rules_choose), view);
        tio_adaptive_wrap_box_append(rules_row, button);
    }
    GtkWidget *plugin = gtk_button_new_with_label(_("Run analysis plugin…"));
    g_signal_connect(plugin, "clicked", G_CALLBACK(open_plugin), view);
    tio_adaptive_wrap_box_append(rules_row, plugin);
    tio_adaptive_wrap_box_append(rules_row, export);
    gtk_box_append(GTK_BOX(filter_panel), rules_row);
    GtkWidget *recording = gtk_button_new_with_label(_("Open recording…"));
    g_signal_connect(recording, "clicked", G_CALLBACK(open_replay), view);
    tio_adaptive_wrap_box_append(rules_row, recording);
    view->replay_controls = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *playback = tio_adaptive_wrap_box_new(6);
    gtk_box_append(GTK_BOX(view->replay_controls), playback);
    view->replay_pause = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Pause replay")));
    gtk_check_button_set_active(view->replay_pause, TRUE);
    view->replay_hex = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("RX as HEX")));
    view->replay_speed = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(.1, 32, .1));
    gtk_spin_button_set_value(view->replay_speed, 1);
    gtk_spin_button_set_digits(view->replay_speed, 1);
    view->replay_status = GTK_LABEL(gtk_label_new(_("Playback never sends data to a device")));
    replay_buttons(view, playback);
    tio_adaptive_wrap_box_append(playback, GTK_WIDGET(view->replay_pause));
    tio_adaptive_wrap_box_append(playback, GTK_WIDGET(view->replay_hex));
    tio_adaptive_wrap_box_append(playback, gtk_label_new(_("Speed ×")));
    tio_adaptive_wrap_box_append(playback, GTK_WIDGET(view->replay_speed));
    tio_dialog_wrap(view->replay_status);
    gtk_box_append(GTK_BOX(view->replay_controls), GTK_WIDGET(view->replay_status));
    view->replay_event_status = GTK_LABEL(gtk_label_new(_("Read-only event preview")));
    tio_dialog_wrap(view->replay_event_status);
    gtk_label_set_selectable(view->replay_event_status, TRUE);
    gtk_box_append(GTK_BOX(view->replay_controls), GTK_WIDGET(view->replay_event_status));
    g_signal_connect(view->replay_pause, "toggled", G_CALLBACK(replay_controls_changed), view);
    g_signal_connect(view->replay_speed, "value-changed", G_CALLBACK(replay_controls_changed), view);
    gtk_box_append(GTK_BOX(filter_panel), view->replay_controls);
    gtk_widget_set_visible(view->replay_controls, FALSE);
    g_signal_connect(apply, "clicked", G_CALLBACK(apply_filter), view);
    g_signal_connect(view->filter_entry, "activate", G_CALLBACK(apply_filter), view);
    g_signal_connect(export, "clicked", G_CALLBACK(export_csv), view);
    GtkWidget *levels = tio_adaptive_wrap_box_new(6);
    for (guint i = 0; i < TIO_LOG_LEVELS; ++i) {
        view->level_counts[i] = G_MAXUINT64;
        view->levels[i] = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(tio_log_level_name((TioLogLevel)i)));
        gtk_widget_add_css_class(GTK_WIDGET(view->levels[i]), "tabular-nums"); gtk_check_button_set_active(view->levels[i], TRUE);
        tio_adaptive_wrap_box_append(levels, GTK_WIDGET(view->levels[i])); g_signal_connect(view->levels[i], "toggled", G_CALLBACK(apply_filter), view);
    }
    GtkWidget *clear = gtk_button_new_with_label(_("Clear analysis"));
    g_signal_connect(clear, "clicked", G_CALLBACK(clear_analysis), view);
    tio_adaptive_wrap_box_append(rules_row, clear);
    gtk_box_append(GTK_BOX(filter_panel), levels);
    GtkWidget *entries_panel = analyzer_panel(GTK_BOX(root));
    gtk_box_append(GTK_BOX(entries_panel), binary_panel(view));
    gtk_widget_set_vexpand(entries_panel, TRUE);
    gtk_widget_set_size_request(entries_panel, -1, 180);
    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE); gtk_paned_set_position(GTK_PANED(paned), 650);
    view->list = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_wrap_mode(view->list, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_editable(view->list, FALSE); gtk_text_view_set_monospace(view->list, TRUE);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(view->list));
    gtk_paned_set_start_child(GTK_PANED(paned), scroll);
    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(select_entry), view);
    gtk_widget_add_controller(GTK_WIDGET(view->list), GTK_EVENT_CONTROLLER(click));
    g_signal_connect(gtk_text_view_get_buffer(view->list), "notify::has-selection", G_CALLBACK(selection_changed), view);
    view->details = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 6));
    GtkWidget *details_hint = gtk_label_new(_("Click a log line to inspect and copy its fields"));
    tio_dialog_wrap(GTK_LABEL(details_hint));
    gtk_box_append(view->details, details_hint);
    scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(view->details));
    gtk_widget_set_size_request(scroll, 220, -1);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_paned_set_end_child(GTK_PANED(paned), scroll); gtk_box_append(GTK_BOX(entries_panel), paned);
    GtkWidget *plot_panel = analyzer_panel(GTK_BOX(root));
    GtkWidget *plot_options = tio_adaptive_wrap_box_new(6);
    view->fields_entry = GTK_ENTRY(gtk_entry_new());
    GtkWidget *fields_field = analyzer_entry_field(view->fields_entry, _("Plot fields: temp,voltage or col1,col2"));
    view->extract_entry = GTK_ENTRY(gtk_entry_new());
    GtkWidget *extract_field = analyzer_entry_field(view->extract_entry, _("Optional regex with named captures"));
    view->point_limit = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(10, 5000, 100));
    gtk_spin_button_set_value(view->point_limit, 500);
    gtk_widget_set_tooltip_text(GTK_WIDGET(view->point_limit), _("Maximum points per curve"));
    tio_adaptive_wrap_box_append(plot_options, fields_field);
    tio_adaptive_wrap_box_append(plot_options, extract_field);
    GtkWidget *plot_actions = tio_adaptive_wrap_box_new(6);
    gtk_widget_set_valign(plot_actions, GTK_ALIGN_END);
    tio_adaptive_wrap_box_append(plot_actions, GTK_WIDGET(view->point_limit));
    GtkWidget *plot_apply = gtk_button_new_with_label(_("Plot"));
    g_signal_connect(plot_apply, "clicked", G_CALLBACK(apply_filter), view);
    tio_adaptive_wrap_box_append(plot_actions, plot_apply);
    tio_adaptive_wrap_box_append(plot_options, plot_actions);
    gtk_box_append(GTK_BOX(plot_panel), plot_options);
    GtkWidget *legend = tio_adaptive_wrap_box_new(6);
    for (guint i = 0; i < 3; ++i) {
        view->curves[i] = GTK_CHECK_BUTTON(gtk_check_button_new_with_label("—"));
        gtk_check_button_set_active(view->curves[i], TRUE);
        tio_adaptive_wrap_box_append(legend, GTK_WIDGET(view->curves[i]));
        g_signal_connect(view->curves[i], "toggled", G_CALLBACK(curve_changed), view);
    }
    gtk_box_append(GTK_BOX(plot_panel), legend);
    view->plot = GTK_DRAWING_AREA(gtk_drawing_area_new());
    gtk_widget_set_size_request(GTK_WIDGET(view->plot), -1, 150);
    gtk_drawing_area_set_draw_func(view->plot, draw_plot, view, NULL);
    gtk_box_append(GTK_BOX(plot_panel), GTK_WIDGET(view->plot));
    view->status = GTK_LABEL(gtk_label_new("")); tio_dialog_wrap(view->status);
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(view->status));
    view->timer = g_timeout_add(250, tick, view);
    tio_adaptive_window_clamp_min(GTK_WINDOW(view->window));
    gtk_window_present(GTK_WINDOW(view->window));
    return view->window;
}

GtkWidget *tio_analyzer_open_replay(GtkWindow *parent)
{
    return tio_analyzer_open_replay_file(parent, NULL);
}

GtkWidget *tio_analyzer_open_replay_file(GtkWindow *parent, const char *path)
{
    TioLogModel *model = tio_log_model_new();
    GtkWidget *window = tio_analyzer_new(parent, model);
    Analyzer *view = g_object_get_data(G_OBJECT(window), "analyzer");
    tio_analyzer_set_frame_source(window, window);
    view->owns_model = TRUE;
    gtk_window_set_title(GTK_WINDOW(window), _("Recording playback"));
    gtk_widget_set_visible(view->replay_controls, TRUE);
    if (path) replay_load_path(view, path);
    else choose_replay(view);
    return window;
}
