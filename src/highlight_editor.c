/* SPDX-License-Identifier: GPL-3.0-only */
#include "highlight_editor.h"
#include "highlight_rules.h"
#include "ui_adaptive_bar.h"
#include "ui_adaptive_controls.h"
#include <string.h>
/* Mark source IDs for catalogs; locale selection belongs to the UI callback. */
#define _(text) (text)

typedef struct {
    GtkWidget *root, *rows;
    GtkLabel *status;
    TioHighlightTranslate tr;
    guint next_id;
    gchar *invalid_initial;
} Editor;
typedef struct {
    Editor *editor;
    GtkWidget *box;
    GtkEntry *pattern, *color;
    GtkDropDown *mode, *swatch;
    GtkCheckButton *insensitive, *bold;
    GtkLabel *chip;
    gchar *name;
} Row;
static const char *const modes[] = {"literal", "ere", "regex"};
static const char *const swatches[] = {"error", "warning", "ok", "info", "boot", "custom"};
static const char *identity(const char *text) { return text; }
static void editor_free(gpointer data) { Editor *e = data; g_free(e->invalid_initial); g_free(e); }
static void row_free(gpointer data) { Row *r = data; g_free(r->name); g_free(r); }
static guint index_of(const char *const *values, guint count, const char *value)
{
    for (guint i = 0; i < count; ++i) if (!g_strcmp0(values[i], value)) return i;
    return count - 1;
}
static void accessible(GtkWidget *widget, const char *label)
{
    gtk_widget_set_tooltip_text(widget, label);
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}
static void swatch_update(Row *r)
{
    guint selected = MIN(gtk_drop_down_get_selected(r->swatch), 5);
    gboolean dark = FALSE; GtkSettings *settings = gtk_settings_get_default();
    if (settings) g_object_get(settings, "gtk-application-prefer-dark-theme", &dark, NULL);
    const char *color = tio_highlight_swatch_color(swatches[selected], dark);
    if (!color) color = gtk_editable_get_text(GTK_EDITABLE(r->color));
    GdkRGBA rgba;
    if (!gdk_rgba_parse(&rgba, color)) color = dark ? "#c2afd0" : "#6e547e";
    g_autofree char *escaped = g_markup_escape_text(color, -1);
    g_autofree char *markup = g_strdup_printf("<span foreground=\"%s\" size=\"large\">●</span>", escaped);
    gtk_label_set_markup(r->chip, markup);
    gtk_widget_set_visible(GTK_WIDGET(r->color), selected == 5);
}
static void swatch_changed(GObject *object, GParamSpec *spec, gpointer data)
{ (void)object; (void)spec; swatch_update(data); }
static void color_changed(GtkEditable *editable, gpointer data)
{ (void)editable; swatch_update(data); }
static void remove_clicked(GtkButton *button, gpointer data)
{
    (void)button; Row *r = data; Editor *e = r->editor;
    gtk_box_remove(GTK_BOX(e->rows), r->box);
    gtk_label_set_text(e->status, "");
}
static guint row_count(Editor *e)
{
    guint count = 0;
    for (GtkWidget *w = gtk_widget_get_first_child(e->rows); w; w = gtk_widget_get_next_sibling(w)) ++count;
    return count;
}
static gboolean has_name(Editor *e, const char *name)
{
    for (GtkWidget *w = gtk_widget_get_first_child(e->rows); w; w = gtk_widget_get_next_sibling(w)) {
        Row *r = g_object_get_data(G_OBJECT(w), "highlight-rule");
        if (!g_strcmp0(r->name, name)) return TRUE;
    }
    return FALSE;
}
static void add_row(Editor *e, TioHighlightRule *rule)
{
    if (row_count(e) >= TIO_HIGHLIGHT_RULE_LIMIT) { gtk_label_set_text(e->status, e->tr(_("At most 32 highlight rules"))); return; }
    Row *r = g_new0(Row, 1); r->editor = e;
    if (rule) r->name = g_strdup(rule->name);
    else do { g_free(r->name); r->name = g_strdup_printf("rule:keyword-%u", ++e->next_id); } while (has_name(e, r->name));
    r->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(r->box, "tio-card");
    g_object_set_data_full(G_OBJECT(r->box), "highlight-rule", r, row_free);
    GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    r->pattern = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_max_length(r->pattern, TIO_HIGHLIGHT_PATTERN_LIMIT);
    gtk_entry_set_placeholder_text(r->pattern, e->tr(_("Receive keyword or pattern")));
    accessible(GTK_WIDGET(r->pattern), e->tr(_("Receive keyword or pattern")));
    gtk_widget_set_hexpand(GTK_WIDGET(r->pattern), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(r->pattern), rule ? rule->pattern : "");
    gtk_box_append(GTK_BOX(line), GTK_WIDGET(r->pattern));
    GtkWidget *remove = gtk_button_new_with_label(e->tr(_("Remove")));
    g_signal_connect(remove, "clicked", G_CALLBACK(remove_clicked), r);
    gtk_box_append(GTK_BOX(line), remove); gtk_box_append(GTK_BOX(r->box), line);
    line = tio_adaptive_wrap_box_new(6);
    const char *match_names[] = {e->tr(_("Literal substring")), e->tr(_("Safe ERE")), e->tr(_("Legacy regex")), NULL};
    const char *color_names[] = {e->tr(_("Error")), e->tr(_("Warning")), e->tr(_("OK")), e->tr(_("Info")), e->tr(_("Boot")), e->tr(_("Custom")), NULL};
    r->mode = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(match_names));
    r->swatch = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(color_names));
    accessible(GTK_WIDGET(r->mode), e->tr(_("Match mode"))); accessible(GTK_WIDGET(r->swatch), e->tr(_("Semantic color")));
    gtk_drop_down_set_selected(r->mode, rule ? index_of(modes, 3, rule->mode) : 0);
    gtk_drop_down_set_selected(r->swatch, rule ? index_of(swatches, 6, rule->swatch) : 0);
    r->chip = GTK_LABEL(gtk_label_new("●"));
    r->color = GTK_ENTRY(gtk_entry_new()); gtk_entry_set_max_length(r->color, 128);
    gtk_editable_set_width_chars(GTK_EDITABLE(r->color), 9);
    accessible(GTK_WIDGET(r->color), e->tr(_("Custom color (for example #b45e4a)")));
    gtk_editable_set_text(GTK_EDITABLE(r->color), rule && rule->color ? rule->color : "#b45e4a");
    r->insensitive = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(e->tr(_("Ignore case"))));
    r->bold = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(e->tr(_("Bold"))));
    gtk_check_button_set_active(r->insensitive, rule ? rule->insensitive : TRUE);
    gtk_check_button_set_active(r->bold, rule ? rule->bold : TRUE);
    GtkWidget *controls[] = {GTK_WIDGET(r->mode), GTK_WIDGET(r->chip), GTK_WIDGET(r->swatch), GTK_WIDGET(r->color), GTK_WIDGET(r->insensitive), GTK_WIDGET(r->bold)};
    for (guint i = 0; i < G_N_ELEMENTS(controls); ++i) gtk_box_append(GTK_BOX(line), controls[i]);
    gtk_box_append(GTK_BOX(r->box), line); gtk_box_append(GTK_BOX(e->rows), r->box);
    g_signal_connect(r->swatch, "notify::selected", G_CALLBACK(swatch_changed), r);
    g_signal_connect(r->color, "changed", G_CALLBACK(color_changed), r);
    swatch_update(r);
}
static void add_clicked(GtkButton *button, gpointer data)
{ (void)button; add_row(data, NULL); }
static void presets_clicked(GtkButton *button, gpointer data)
{
    (void)button; Editor *e = data;
    g_autoptr(GPtrArray) parsed = tio_highlight_rules_parse(tio_highlight_rule_presets(), NULL);
    guint needed = 0;
    for (guint i = 0; i < parsed->len; ++i) if (!has_name(e, ((TioHighlightRule *)g_ptr_array_index(parsed, i))->name)) ++needed;
    if (row_count(e) + needed > TIO_HIGHLIGHT_RULE_LIMIT) { gtk_label_set_text(e->status, e->tr(_("At most 32 highlight rules"))); return; }
    for (guint i = 0; i < parsed->len; ++i) {
        TioHighlightRule *r = g_ptr_array_index(parsed, i);
        if (!has_name(e, r->name)) add_row(e, r);
    }
}
static void clear_clicked(GtkButton *button, gpointer data)
{
    (void)button; Editor *e = data; GtkWidget *child;
    while ((child = gtk_widget_get_first_child(e->rows))) gtk_box_remove(GTK_BOX(e->rows), child);
    g_clear_pointer(&e->invalid_initial, g_free); gtk_label_set_text(e->status, "");
}
GtkWidget *tio_highlight_editor_new(const char *ini, TioHighlightTranslate translate)
{
    Editor *e = g_new0(Editor, 1); e->tr = translate ? translate : identity;
    e->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_end(e->root, 4);
    gtk_widget_set_margin_bottom(e->root, 4);
    g_object_set_data_full(G_OBJECT(e->root), "highlight-editor-model", e, editor_free);
    GtkWidget *hint = gtk_label_new(e->tr(_("Highlight receive keywords without changing log text. Up to 32 rules; later rules win. Safe ERE supports alternation, groups and single-character repeats; repeated groups and extensions are unavailable.")));
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE); gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_box_append(GTK_BOX(e->root), hint);
    GtkWidget *bar = tio_adaptive_wrap_box_new(6);
    const char *names[] = {e->tr(_("Add rule")), e->tr(_("Error / Warning / Ready presets")), e->tr(_("Clear custom rules"))};
    GCallback callbacks[] = {G_CALLBACK(add_clicked), G_CALLBACK(presets_clicked), G_CALLBACK(clear_clicked)};
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
        GtkWidget *b = gtk_button_new_with_label(names[i]); g_signal_connect(b, "clicked", callbacks[i], e); gtk_box_append(GTK_BOX(bar), b);
    }
    gtk_box_append(GTK_BOX(e->root), bar);
    e->rows = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10); gtk_box_append(GTK_BOX(e->root), e->rows);
    e->status = GTK_LABEL(gtk_label_new("")); gtk_label_set_wrap(e->status, TRUE); gtk_label_set_xalign(e->status, 0);
    gtk_box_append(GTK_BOX(e->root), GTK_WIDGET(e->status));
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) parsed = tio_highlight_rules_parse(ini ? ini : "", &error);
    if (parsed) for (guint i = 0; i < parsed->len; ++i) add_row(e, g_ptr_array_index(parsed, i));
    else { e->invalid_initial = g_strdup(ini); gtk_label_set_text(e->status, e->tr(error->message)); }
    return e->root;
}
gchar *tio_highlight_editor_text(GtkWidget *widget, GError **error)
{
    Editor *e = g_object_get_data(G_OBJECT(widget), "highlight-editor-model");
    g_return_val_if_fail(e != NULL, NULL);
    if (e->invalid_initial) {
        g_set_error_literal(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE, e->tr(_("Existing rules are invalid. Clear custom rules to replace them."))); return NULL;
    }
    g_autoptr(GKeyFile) file = g_key_file_new();
    for (GtkWidget *w = gtk_widget_get_first_child(e->rows); w; w = gtk_widget_get_next_sibling(w)) {
        Row *r = g_object_get_data(G_OBJECT(w), "highlight-rule");
        guint mode = MIN(gtk_drop_down_get_selected(r->mode), 2), swatch = MIN(gtk_drop_down_get_selected(r->swatch), 5);
        g_key_file_set_string(file, r->name, "pattern", gtk_editable_get_text(GTK_EDITABLE(r->pattern)));
        g_key_file_set_string(file, r->name, "mode", modes[mode]); g_key_file_set_string(file, r->name, "swatch", swatches[swatch]);
        if (swatch == 5) g_key_file_set_string(file, r->name, "color", gtk_editable_get_text(GTK_EDITABLE(r->color)));
        g_key_file_set_boolean(file, r->name, "insensitive", gtk_check_button_get_active(r->insensitive));
        g_key_file_set_boolean(file, r->name, "bold", gtk_check_button_get_active(r->bold));
    }
    g_autofree char *text = g_key_file_to_data(file, NULL, NULL);
    if (!text) text = g_strdup("");
    g_autoptr(GError) local = NULL;
    if (!tio_highlight_rules_validate(text, &local)) {
        g_set_error_literal(error, local->domain, local->code, e->tr(local->message)); return NULL;
    }
    return g_steal_pointer(&text);
}
