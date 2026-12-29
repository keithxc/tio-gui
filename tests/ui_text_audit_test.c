/* SPDX-License-Identifier: GPL-3.0-only */
#include "ui_text_audit.h"
#include "ui_geometry_audit.h"

/* These are real GTK widgets, not assertions mirroring an estimated-width
 * implementation. The negative controls intentionally render clipped ink. */
typedef struct { GtkWidget parent; gboolean vertical; } AuditClipped;
typedef struct { GtkWidgetClass parent; } AuditClippedClass;
G_DEFINE_TYPE(AuditClipped, audit_clipped, GTK_TYPE_WIDGET)

static void audit_clipped_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(widget, "Clipped glyph control");
    GdkRGBA color = {0, 0, 0, 1};
    graphene_point_t translation = GRAPHENE_POINT_INIT(17, 13);
    gtk_snapshot_translate(snapshot, &translation);
    graphene_rect_t clip = ((AuditClipped *)widget)->vertical
        ? GRAPHENE_RECT_INIT(0, 0, 240, 8) : GRAPHENE_RECT_INIT(0, 0, 14, 40);
    gtk_snapshot_push_clip(snapshot, &clip);
    gtk_snapshot_append_layout(snapshot, layout, &color);
    gtk_snapshot_pop(snapshot);
}

static void audit_clipped_measure(GtkWidget *widget, GtkOrientation orientation,
                                  int for_size, int *minimum, int *natural,
                                  int *minimum_baseline, int *natural_baseline)
{
    (void)widget; (void)for_size;
    *minimum = *natural = orientation == GTK_ORIENTATION_HORIZONTAL ? 280 : 70;
    if (minimum_baseline) *minimum_baseline = -1;
    if (natural_baseline) *natural_baseline = -1;
}

static void audit_clipped_class_init(AuditClippedClass *klass)
{
    GTK_WIDGET_CLASS(klass)->snapshot = audit_clipped_snapshot;
    GTK_WIDGET_CLASS(klass)->measure = audit_clipped_measure;
}
static void audit_clipped_init(AuditClipped *self) { (void)self; }

static void settle(GtkWidget *widget)
{
    gtk_widget_queue_draw(widget);
    gint64 deadline = g_get_monotonic_time() + 300 * 1000;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}

static GtkWidget *window_for(GtkWidget *child)
{
    GtkWidget *window = gtk_window_new();
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(window), 400, 160);
    gtk_window_set_child(GTK_WINDOW(window), child);
    gtk_window_present(GTK_WINDOW(window)); settle(window);
    return window;
}

static void verify_report(const char *directory, const char *state, const char *needle)
{
    g_autofree char *name = g_strdup_printf("%s.json", state);
    g_autofree char *path = g_build_filename(directory, name, NULL);
    g_autofree char *contents = NULL;
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL));
    g_assert_nonnull(strstr(contents, needle));
}

int main(int argc, char **argv)
{
    if (!gtk_init_check()) return 77;
    const char *directory = argc > 1 ? argv[1] : g_getenv("TIO_TEST_LAYOUT_DIR");
    g_assert_nonnull(directory);
    /* A translated actual Pango layout, wrapping label, default-ignorable
     * Unicode, editable placeholder and horizontally scrolling value. */
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 20); gtk_widget_set_margin_end(box, 20);
    gtk_widget_set_margin_top(box, 20); gtk_widget_set_margin_bottom(box, 20);
    GtkWidget *label = gtk_label_new("Visible glyphs \342\200\213中文 — English");
    gtk_label_set_wrap(GTK_LABEL(label), TRUE); gtk_box_append(GTK_BOX(box), label);
    GtkWidget *entry = gtk_entry_new();
    /* The fixture supplies its own input. A foreground AppKit window may
     * otherwise route a user's keystroke into the placeholder being audited. */
    gtk_widget_set_can_focus(entry, FALSE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Placeholder 中文");
    gtk_box_append(GTK_BOX(box), entry);
    GtkWidget *window = window_for(box);
    g_assert_cmpuint(tio_ui_audit_capture(window, directory, "positive-visible"), ==, 0);
    verify_report(directory, "positive-visible", "\"kind\":\"editable-placeholder\"");
    gtk_editable_set_text(GTK_EDITABLE(entry), "Editable long scrolling content 0123456789 0123456789 0123456789 0123456789");
    settle(window);
    g_assert_cmpuint(tio_ui_audit_capture(window, directory, "positive-scrolling-editable"), ==, 0);
    gtk_window_destroy(GTK_WINDOW(window));

    /* GTK's own layout reports true ellipsization; the audit must reject it. */
    label = gtk_label_new("This long button or tab caption must not silently ellipsize");
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 4);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    window = window_for(label);
    g_assert_cmpuint(tio_ui_audit_capture(window, directory, "negative-ellipsized"), >, 0);
    verify_report(directory, "negative-ellipsized", "\"kind\":\"pango-ellipsized\"");
    gtk_window_destroy(GTK_WINDOW(window));

    /* Both horizontal and vertical clipping after a nonzero transform must be
     * caught from real visible glyph ink, independent of source text width. */
    for (guint vertical = 0; vertical < 2; ++vertical) {
        AuditClipped *clipped = g_object_new(audit_clipped_get_type(), NULL);
        clipped->vertical = vertical;
        window = window_for(GTK_WIDGET(clipped));
        const char *state = vertical ? "negative-vertical-ink" : "negative-horizontal-ink";
        g_assert_cmpuint(tio_ui_audit_capture(window, directory, state), >, 0);
        verify_report(directory, state, "\"kind\":\"clipped-ui-ink\"");
        gtk_window_destroy(GTK_WINDOW(window));
    }
    /* Popovers have their own native surface. Ensure target scaling and root
     * clipping work when the capture target is the popover itself. */
    GtkWidget *menu = gtk_menu_button_new();
    GtkWidget *popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(popover), gtk_label_new("Popover glyphs 中文"));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(menu), popover);
    window = window_for(menu); gtk_menu_button_popup(GTK_MENU_BUTTON(menu)); settle(popover);
    g_assert_cmpuint(tio_ui_audit_capture(popover, directory, "positive-popover"), ==, 0);
    gtk_window_destroy(GTK_WINDOW(window));
    /* A normal partial list row at the scroll boundary is reachable, while a
     * single control taller than the entire viewport can never fit. */
    for (guint oversized = 0; oversized < 2; ++oversized) {
        GtkWidget *scroll = gtk_scrolled_window_new();
        GtkWidget *rows = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        for (guint i = 0; i < (oversized ? 1u : 12u); ++i) {
            GtkWidget *button = gtk_button_new_with_label(oversized
                ? "One control\nrow 2\nrow 3\nrow 4\nrow 5\nrow 6\nrow 7\nrow 8\nrow 9\nrow 10\nrow 11\nrow 12\nrow 13\nrow 14\nrow 15"
                : "Reachable list row");
            gtk_box_append(GTK_BOX(rows), button);
        }
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), rows);
        window = window_for(scroll);
        GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
        gtk_adjustment_set_value(adjustment, oversized ? 0 : 10); settle(window);
        guint result = tio_ui_audit_capture(window, directory, oversized ? "negative-oversized-control" : "positive-partial-viewport");
        if (oversized) g_assert_cmpuint(result, >, 0); else g_assert_cmpuint(result, ==, 0);
        gtk_window_destroy(GTK_WINDOW(window));
    }
    /* A popup's anchor can live in a much smaller scrolled surface. Those
     * ancestors do not clip the separate popup native; its OWN viewport does. */
    for (guint internal_clip = 0; internal_clip < 2; ++internal_clip) {
        GtkWidget *anchor_scroll = gtk_scrolled_window_new();
        gtk_widget_set_size_request(anchor_scroll, 48, 48);
        gtk_widget_set_halign(anchor_scroll, GTK_ALIGN_START);
        GtkWidget *anchor_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_box_append(GTK_BOX(anchor_box), anchor_scroll);
        menu = gtk_menu_button_new(); gtk_menu_button_set_label(GTK_MENU_BUTTON(menu), "Anchor");
        popover = gtk_popover_new();
        GtkWidget *popup_rows = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        if (internal_clip) {
            GtkWidget *popup_scroll = gtk_scrolled_window_new();
            gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(popup_scroll), 64);
            gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(popup_scroll), 64);
            gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(popup_scroll), TRUE);
            GtkWidget *button = gtk_button_new_with_label("Oversized popup control\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n13\n14\n15");
            gtk_widget_set_size_request(button, 240, -1); gtk_box_append(GTK_BOX(popup_rows), button);
            gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(popup_scroll), popup_rows);
            gtk_popover_set_child(GTK_POPOVER(popover), popup_scroll);
        } else {
            const char *captions[] = {"Save", "Update", "Duplicate", "Delete"};
            for (guint i = 0; i < G_N_ELEMENTS(captions); ++i) {
                GtkWidget *button = gtk_button_new_with_label(captions[i]);
                gtk_widget_set_size_request(button, 240, -1); gtk_box_append(GTK_BOX(popup_rows), button);
            }
            gtk_popover_set_child(GTK_POPOVER(popover), popup_rows);
        }
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(menu), popover);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(anchor_scroll), menu);
        window = window_for(anchor_box); gtk_menu_button_popup(GTK_MENU_BUTTON(menu)); settle(popover);
        guint result = tio_ui_audit_capture(popover, directory, internal_clip
            ? "negative-popup-own-viewport" : "positive-popup-scrolled-anchor");
        if (internal_clip) g_assert_cmpuint(result, >, 0); else g_assert_cmpuint(result, ==, 0);
        gtk_window_destroy(GTK_WINDOW(window));
    }

    /* Geometry audit self-tests: verify overlap, cramped gap, and alignment detection. */
    {
        /* 1. Positive clean horizontal row */
        GtkWidget *clean = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_start(clean, 12); gtk_widget_set_margin_end(clean, 12);
        gtk_widget_set_margin_top(clean, 12); gtk_widget_set_margin_bottom(clean, 12);
        gtk_widget_set_valign(clean, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(clean), gtk_button_new_with_label("Alpha"));
        gtk_box_append(GTK_BOX(clean), gtk_button_new_with_label("Beta"));
        window = window_for(clean);
        g_assert_cmpuint(tio_ui_geometry_audit(window, NULL, directory, "geo-positive-row"), ==, 0);
        gtk_window_destroy(GTK_WINDOW(window));

        /* 2. Negative: cramped 0px gap between adjacent framed buttons */
        GtkWidget *cramped = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_margin_start(cramped, 12); gtk_widget_set_margin_end(cramped, 12);
        gtk_widget_set_margin_top(cramped, 12); gtk_widget_set_margin_bottom(cramped, 12);
        gtk_widget_set_valign(cramped, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(cramped), gtk_button_new_with_label("Left"));
        gtk_box_append(GTK_BOX(cramped), gtk_button_new_with_label("Right"));
        window = window_for(cramped);
        g_assert_cmpuint(tio_ui_geometry_audit(window, NULL, directory, "geo-negative-cramped"), >, 0);
        gtk_window_destroy(GTK_WINDOW(window));

        /* 3. Negative: overlapping buttons via negative margin */
        GtkWidget *overlap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_widget_set_margin_start(overlap, 12); gtk_widget_set_margin_end(overlap, 12);
        gtk_widget_set_margin_top(overlap, 12); gtk_widget_set_margin_bottom(overlap, 12);
        gtk_widget_set_valign(overlap, GTK_ALIGN_CENTER);
        GtkWidget *oa = gtk_button_new_with_label("First");
        GtkWidget *ob = gtk_button_new_with_label("Second");
        gtk_widget_set_margin_start(ob, -16);
        gtk_box_append(GTK_BOX(overlap), oa);
        gtk_box_append(GTK_BOX(overlap), ob);
        window = window_for(overlap);
        g_assert_cmpuint(tio_ui_geometry_audit(window, NULL, directory, "geo-negative-overlap"), >, 0);
        gtk_window_destroy(GTK_WINDOW(window));

        /* 4. Negative: vertical alignment drift within one horizontal row */
        GtkWidget *drift = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_start(drift, 12); gtk_widget_set_margin_end(drift, 12);
        gtk_widget_set_margin_top(drift, 12); gtk_widget_set_margin_bottom(drift, 12);
        GtkWidget *da = gtk_button_new_with_label("High");
        GtkWidget *db = gtk_button_new_with_label("Low");
        gtk_widget_set_valign(da, GTK_ALIGN_START);
        gtk_widget_set_valign(db, GTK_ALIGN_START);
        gtk_widget_set_margin_top(db, 10);
        gtk_box_append(GTK_BOX(drift), da);
        gtk_box_append(GTK_BOX(drift), db);
        window = window_for(drift);
        g_assert_cmpuint(tio_ui_geometry_audit(window, NULL, directory, "geo-negative-drift"), >, 0);
        gtk_window_destroy(GTK_WINDOW(window));
    }
    return 0;
}
