/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef TIO_TEST_UI_GEOMETRY_AUDIT_H
#define TIO_TEST_UI_GEOMETRY_AUDIT_H

/* Real-geometry layout audit for mapped GTK4 windows and popovers.
 * Complements ui_text_audit.h (glyph clipping/ellipsization) by inspecting
 * allocated bounding boxes on the active surface for:
 *   1. Sibling & cross-control overlaps
 *   2. Cramped / missing gaps between adjacent controls
 *   3. Row vertical-center misalignment & peer height mismatches
 *   4. Tight / asymmetric text-to-border breathing room inside controls
 *   5. Surface overflow / oversized popovers / workspace edge misalignment */
#include <gtk/gtk.h>
#include <math.h>
#include <string.h>

typedef struct {
    GtkWidget *widget;
    char *path;
    char *summary;
    graphene_rect_t bounds;
    graphene_rect_t visible_bounds;
    gboolean clipped_out;
    gboolean framed_control;
    gboolean leaf_control;
    gboolean single_line;
    gboolean scrolled_descendant;
    gboolean in_overlay_child;
    gboolean internal_chrome;
} TioGeoItem;

typedef struct {
    GtkWidget *target;
    GtkWindow *parent_window;
    float target_w, target_h;
    GPtrArray *items;
    GString *findings;
    guint finding_count;
    guint overlap_count, gap_count, align_count, height_count, padding_count, bounds_count, edge_count;
} TioGeoAudit;

static void tio_geo_item_free(gpointer data)
{
    TioGeoItem *item = data;
    g_free(item->path);
    g_free(item->summary);
    g_free(item);
}

static void tio_geo_json_str(GString *out, const char *s)
{
    g_string_append_c(out, '"');
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; ++p) {
        if (*p == '"') g_string_append(out, "\\\"");
        else if (*p == '\\') g_string_append(out, "\\\\");
        else if (*p == '\n') g_string_append(out, "\\n");
        else if (*p == '\r') g_string_append(out, "\\r");
        else if (*p == '\t') g_string_append(out, "\\t");
        else if (*p < 32) g_string_append_printf(out, "\\u%04x", *p);
        else g_string_append_c(out, *p);
    }
    g_string_append_c(out, '"');
}

static void tio_geo_add(TioGeoAudit *audit, const char *kind, const char *a,
                        const char *b, const char *detail)
{
    if (audit->finding_count++) g_string_append_c(audit->findings, ',');
    g_string_append(audit->findings, "{\"kind\":"); tio_geo_json_str(audit->findings, kind);
    g_string_append(audit->findings, ",\"a\":"); tio_geo_json_str(audit->findings, a);
    if (b) { g_string_append(audit->findings, ",\"b\":"); tio_geo_json_str(audit->findings, b); }
    g_string_append(audit->findings, ",\"detail\":"); tio_geo_json_str(audit->findings, detail);
    g_string_append_c(audit->findings, '}');
}

static gboolean tio_geo_is_overlay_layer(GtkWidget *w, GtkWidget *stop)
{
    for (GtkWidget *cur = w; cur && cur != stop; cur = gtk_widget_get_parent(cur)) {
        GtkWidget *parent = gtk_widget_get_parent(cur);
        if (parent && GTK_IS_OVERLAY(parent) &&
            gtk_overlay_get_child(GTK_OVERLAY(parent)) != cur)
            return TRUE;
    }
    return FALSE;
}

static gboolean tio_geo_in_scrolled(GtkWidget *w, GtkWidget *stop)
{
    for (GtkWidget *p = gtk_widget_get_parent(w); p && p != stop; p = gtk_widget_get_parent(p))
        if (GTK_IS_SCROLLED_WINDOW(p) || GTK_IS_VIEWPORT(p)) return TRUE;
    return FALSE;
}

static gboolean tio_geo_is_internal_chrome(GtkWidget *w, GtkWidget *stop)
{
    const char *css = gtk_widget_get_css_name(w);
    if (!g_strcmp0(css, "gizmo") || !g_strcmp0(css, "scrollbar") ||
        !g_strcmp0(css, "undershoot") || !g_strcmp0(css, "overshoot") ||
        !g_strcmp0(css, "junction") || !g_strcmp0(css, "arrow") ||
        !g_strcmp0(css, "indicator") || !g_strcmp0(css, "check") ||
        !g_strcmp0(css, "radio") || !g_strcmp0(css, "slider") ||
        !g_strcmp0(css, "trough") || !g_strcmp0(css, "contents") ||
        !g_strcmp0(css, "image") || !g_strcmp0(css, "text"))
        return TRUE;
    if (GTK_IS_SCROLLBAR(w) || GTK_IS_POPOVER(w)) return TRUE;
    for (GtkWidget *p = gtk_widget_get_parent(w); p && p != stop; p = gtk_widget_get_parent(p)) {
        if (GTK_IS_SPIN_BUTTON(p) || GTK_IS_DROP_DOWN(p) || GTK_IS_MENU_BUTTON(p) ||
            GTK_IS_ENTRY(p) || GTK_IS_SEARCH_ENTRY(p) || GTK_IS_CHECK_BUTTON(p) ||
            GTK_IS_SWITCH(p) || GTK_IS_SCROLLBAR(p))
            return TRUE;
        if (!g_strcmp0(gtk_widget_get_css_name(p), "tab") && GTK_IS_BUTTON(w))
            return TRUE;
    }
    return FALSE;
}

static gboolean tio_geo_is_framed_control(GtkWidget *w)
{
    if (GTK_IS_DROP_DOWN(w) || GTK_IS_MENU_BUTTON(w) || GTK_IS_ENTRY(w) ||
        GTK_IS_SEARCH_ENTRY(w) || GTK_IS_SPIN_BUTTON(w))
        return TRUE;
    if (GTK_IS_BUTTON(w)) {
        if (gtk_widget_has_css_class(w, "flat") || gtk_widget_has_css_class(w, "tio-update-pill"))
            return FALSE;
        return TRUE;
    }
    return FALSE;
}

static gboolean tio_geo_is_leaf_control(GtkWidget *w)
{
    if (tio_geo_is_framed_control(w) || GTK_IS_BUTTON(w) ||
        GTK_IS_CHECK_BUTTON(w) || GTK_IS_SWITCH(w))
        return TRUE;
    if (GTK_IS_LABEL(w)) {
        const char *txt = gtk_label_get_text(GTK_LABEL(w));
        return txt && *txt != '\0';
    }
    if (gtk_widget_has_css_class(w, "tio-traffic-lights")) return TRUE;
    return FALSE;
}

static char *tio_geo_describe(GtkWidget *w)
{
    const char *type = G_OBJECT_TYPE_NAME(w);
    const char *text = NULL;
    if (GTK_IS_LABEL(w)) text = gtk_label_get_text(GTK_LABEL(w));
    else if (GTK_IS_BUTTON(w)) text = gtk_button_get_label(GTK_BUTTON(w));
    else if (GTK_IS_MENU_BUTTON(w)) text = gtk_menu_button_get_label(GTK_MENU_BUTTON(w));
    else if (GTK_IS_CHECK_BUTTON(w)) text = gtk_check_button_get_label(GTK_CHECK_BUTTON(w));
    else if (GTK_IS_ENTRY(w)) text = gtk_entry_get_placeholder_text(GTK_ENTRY(w));
    if (!text || !*text) text = gtk_widget_get_tooltip_text(w);
    if (text && *text) {
        g_autofree char *short_txt = g_utf8_substring(text, 0, MIN(g_utf8_strlen(text, -1), 24));
        return g_strdup_printf("%s(\"%s\")", type, short_txt);
    }
    return g_strdup(type);
}

static gboolean tio_geo_is_single_line(GtkWidget *w)
{
    if (GTK_IS_EXPANDER(w)) return !gtk_expander_get_expanded(GTK_EXPANDER(w));
    if (GTK_IS_LABEL(w)) {
        PangoLayout *layout = gtk_label_get_layout(GTK_LABEL(w));
        return !layout || pango_layout_get_line_count(layout) <= 1;
    }
    if (GTK_IS_TEXT_VIEW(w) || GTK_IS_SCROLLED_WINDOW(w)) return FALSE;
    return TRUE;
}

static gboolean tio_geo_bounds(GtkWidget *w, GtkWidget *target, graphene_rect_t *out)
{
    if (!gtk_widget_compute_bounds(w, target, out)) {
        *out = GRAPHENE_RECT_INIT(0, 0, 0, 0);
        return FALSE;
    }
    return TRUE;
}

static gboolean tio_geo_visible_mapped(GtkWidget *w, GtkNative *surface, GtkWidget *target, graphene_rect_t *out)
{
    if (!gtk_widget_get_visible(w) || !gtk_widget_get_child_visible(w) || !gtk_widget_get_mapped(w))
        return FALSE;
    if (gtk_widget_get_native(w) != surface) return FALSE;
    if (!tio_geo_bounds(w, target, out)) return FALSE;
    return out->size.width > 0.5f && out->size.height > 0.5f;
}

static gboolean tio_geo_clip_to_viewports(GtkWidget *w, GtkWidget *target,
                                          const graphene_rect_t *raw,
                                          graphene_rect_t *clipped)
{
    *clipped = *raw;
    for (GtkWidget *p = gtk_widget_get_parent(w); p && p != target; p = gtk_widget_get_parent(p)) {
        if (!GTK_IS_VIEWPORT(p) && !GTK_IS_SCROLLED_WINDOW(p)) continue;
        graphene_rect_t vp;
        if (!tio_geo_bounds(p, target, &vp)) return FALSE;
        if (!graphene_rect_intersection(clipped, &vp, clipped) ||
            clipped->size.width <= 0.5f || clipped->size.height <= 0.5f)
            return FALSE;
    }
    return TRUE;
}

static void tio_geo_collect(TioGeoAudit *audit, GtkWidget *w, const char *path)
{
    GtkNative *surface = gtk_widget_get_native(audit->target);
    graphene_rect_t b;
    if (!tio_geo_visible_mapped(w, surface, audit->target, &b)) return;
    TioGeoItem *item = g_new0(TioGeoItem, 1);
    item->widget = w;
    item->path = g_strdup(path);
    item->summary = tio_geo_describe(w);
    item->bounds = b;
    item->clipped_out = !tio_geo_clip_to_viewports(w, audit->target, &b, &item->visible_bounds);
    item->internal_chrome = tio_geo_is_internal_chrome(w, audit->target);
    item->framed_control = !item->internal_chrome && tio_geo_is_framed_control(w);
    item->leaf_control = !item->internal_chrome && tio_geo_is_leaf_control(w);
    item->single_line = tio_geo_is_single_line(w);
    item->scrolled_descendant = tio_geo_in_scrolled(w, audit->target);
    item->in_overlay_child = tio_geo_is_overlay_layer(w, audit->target);
    g_ptr_array_add(audit->items, item);

    guint idx = 0;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c), ++idx) {
        if (GTK_IS_POPOVER(c)) continue;
        g_autofree char *cp = g_strdup_printf("%s/%s[%u]", path, G_OBJECT_TYPE_NAME(c), idx);
        tio_geo_collect(audit, c, cp);
    }
}

static gboolean tio_geo_ancestor_or_same(GtkWidget *a, GtkWidget *b)
{
    return a == b || gtk_widget_is_ancestor(a, b) || gtk_widget_is_ancestor(b, a);
}

static gboolean tio_geo_is_tio_adaptive_bar(GtkWidget *w)
{
    return !g_strcmp0(gtk_widget_get_css_name(w), "tioadaptivebar");
}

static gboolean tio_geo_is_wrap_box(GtkWidget *w)
{
    return g_object_get_data(G_OBJECT(w), "tio-wrap-spacing") != NULL;
}

static gboolean tio_geo_skip_container_check(GtkWidget *c)
{
    if (GTK_IS_OVERLAY(c) || GTK_IS_STACK(c) || GTK_IS_NOTEBOOK(c) ||
        GTK_IS_FIXED(c) || GTK_IS_SCROLLED_WINDOW(c) || GTK_IS_VIEWPORT(c) ||
        GTK_IS_SPIN_BUTTON(c) || GTK_IS_DROP_DOWN(c) || GTK_IS_MENU_BUTTON(c) ||
        GTK_IS_ENTRY(c) || GTK_IS_SEARCH_ENTRY(c) || GTK_IS_CHECK_BUTTON(c) ||
        GTK_IS_BUTTON(c) || GTK_IS_SWITCH(c) || GTK_IS_EXPANDER(c) ||
        GTK_IS_HEADER_BAR(c) || GTK_IS_SEARCH_BAR(c))
        return TRUE;
    const char *css = gtk_widget_get_css_name(c);
    if (!g_strcmp0(css, "header") || !g_strcmp0(css, "tabs") || !g_strcmp0(css, "tab") ||
        !g_strcmp0(css, "contents") || !g_strcmp0(css, "revealer"))
        return TRUE;
    if (gtk_widget_has_css_class(c, "linked")) return TRUE;
    return FALSE;
}

static gboolean tio_geo_is_control_or_group(GtkWidget *w)
{
    if (GTK_IS_SEPARATOR(w) || gtk_widget_has_css_class(w, "tio-status-led") ||
        gtk_widget_has_css_class(w, "tio-divider"))
        return FALSE;
    return tio_geo_is_framed_control(w) || GTK_IS_BUTTON(w) ||
           GTK_IS_CHECK_BUTTON(w) || GTK_IS_BOX(w) || tio_geo_is_tio_adaptive_bar(w);
}

static gboolean tio_geo_is_orientable_box(GtkWidget *w)
{
    return GTK_IS_BOX(w) && !tio_geo_is_wrap_box(w) &&
           GTK_IS_BOX_LAYOUT(gtk_widget_get_layout_manager(w));
}

static gboolean tio_geo_is_vertical_container(GtkWidget *c, GtkWidget *target)
{
    if (tio_geo_is_orientable_box(c) &&
        gtk_orientable_get_orientation(GTK_ORIENTABLE(c)) == GTK_ORIENTATION_VERTICAL)
        return TRUE;
    /* Custom vertical layouts (e.g. tio_ui_vertical) and scrolled multi-row decks */
    GtkWidget *first = NULL, *second = NULL;
    for (GtkWidget *k = gtk_widget_get_first_child(c); k; k = gtk_widget_get_next_sibling(k)) {
        if (!gtk_widget_get_visible(k) || !gtk_widget_get_mapped(k)) continue;
        if (GTK_IS_SCROLLED_WINDOW(k)) return TRUE;
        if (!first) first = k;
        else { second = k; break; }
    }
    if (first && second) {
        graphene_rect_t b1, b2;
        if (tio_geo_bounds(first, target, &b1) && tio_geo_bounds(second, target, &b2) &&
            b2.origin.y >= b1.origin.y + b1.size.height - 1.0f)
            return TRUE;
    }
    return FALSE;
}

static void tio_geo_check_container(TioGeoAudit *audit, TioGeoItem *container)
{
    GtkWidget *w = container->widget;
    if (tio_geo_skip_container_check(w)) return;
    gboolean is_bar = tio_geo_is_tio_adaptive_bar(w);
    gboolean is_wrap = tio_geo_is_wrap_box(w);
    gboolean is_box = tio_geo_is_orientable_box(w);
    gboolean is_grid = GTK_IS_GRID(w);
    if (!is_bar && !is_wrap && !is_box && !is_grid) return;

    GtkNative *surface = gtk_widget_get_native(audit->target);
    GPtrArray *kids = g_ptr_array_new();
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) {
        if (GTK_IS_POPOVER(c) || GTK_IS_SCROLLBAR(c) ||
            !g_strcmp0(gtk_widget_get_css_name(c), "gizmo"))
            continue;
        graphene_rect_t b;
        if (!tio_geo_visible_mapped(c, surface, audit->target, &b)) continue;
        g_ptr_array_add(kids, c);
    }

    /* 1. Direct sibling overlap */
    for (guint i = 0; i < kids->len; ++i) {
        GtkWidget *a = g_ptr_array_index(kids, i);
        graphene_rect_t ba;
        if (!tio_geo_bounds(a, audit->target, &ba)) continue;
        for (guint j = i + 1; j < kids->len; ++j) {
            GtkWidget *b = g_ptr_array_index(kids, j);
            graphene_rect_t bb, inter;
            if (!tio_geo_bounds(b, audit->target, &bb)) continue;
            if (graphene_rect_intersection(&ba, &bb, &inter) &&
                inter.size.width > 1.0f && inter.size.height > 1.0f) {
                g_autofree char *da = tio_geo_describe(a);
                g_autofree char *db = tio_geo_describe(b);
                g_autofree char *detail = g_strdup_printf(
                    "parent=%s overlap=%.1fx%.1f a=[%.1f,%.1f,%.1f,%.1f] b=[%.1f,%.1f,%.1f,%.1f]",
                    container->path, inter.size.width, inter.size.height,
                    ba.origin.x, ba.origin.y, ba.size.width, ba.size.height,
                    bb.origin.x, bb.origin.y, bb.size.width, bb.size.height);
                tio_geo_add(audit, "sibling-overlap", da, db, detail);
                audit->overlap_count++;
            }
        }
    }

    /* 2. Horizontal row spacing, center alignment, and peer height consistency */
    gboolean horiz = is_bar || is_wrap ||
        (is_box && gtk_orientable_get_orientation(GTK_ORIENTABLE(w)) == GTK_ORIENTATION_HORIZONTAL);
    if (horiz && kids->len >= 2) {
        /* Group children into visual rows by vertical overlap */
        g_autofree gboolean *visited = g_new0(gboolean, kids->len);
        for (guint i = 0; i < kids->len; ++i) {
            if (visited[i]) continue;
            GtkWidget *seed = g_ptr_array_index(kids, i);
            graphene_rect_t bs;
            if (!tio_geo_bounds(seed, audit->target, &bs)) continue;
            GPtrArray *row = g_ptr_array_new();
            for (guint j = i; j < kids->len; ++j) {
                if (visited[j]) continue;
                GtkWidget *cand = g_ptr_array_index(kids, j);
                graphene_rect_t bc;
                if (!tio_geo_bounds(cand, audit->target, &bc)) continue;
                float top = MAX(bs.origin.y, bc.origin.y);
                float bot = MIN(bs.origin.y + bs.size.height, bc.origin.y + bc.size.height);
                float min_h = MIN(bs.size.height, bc.size.height);
                if (bot - top > min_h * 0.35f) {
                    visited[j] = TRUE;
                    g_ptr_array_add(row, cand);
                }
            }
            if (row->len >= 2) {
                /* Sort row left-to-right by x */
                for (guint p = 0; p < row->len; ++p) {
                    for (guint q = p + 1; q < row->len; ++q) {
                        graphene_rect_t bp, bq;
                        (void)tio_geo_bounds(g_ptr_array_index(row, p), audit->target, &bp);
                        (void)tio_geo_bounds(g_ptr_array_index(row, q), audit->target, &bq);
                        if (bq.origin.x < bp.origin.x) {
                            gpointer tmp = row->pdata[p];
                            row->pdata[p] = row->pdata[q];
                            row->pdata[q] = tmp;
                        }
                    }
                }
                /* Check adjacent horizontal gaps */
                for (guint p = 0; p + 1 < row->len; ++p) {
                    GtkWidget *a = g_ptr_array_index(row, p);
                    GtkWidget *b = g_ptr_array_index(row, p + 1);
                    if (!tio_geo_is_control_or_group(a) || !tio_geo_is_control_or_group(b)) continue;
                    graphene_rect_t ba, bb;
                    if (!tio_geo_bounds(a, audit->target, &ba) || !tio_geo_bounds(b, audit->target, &bb)) continue;
                    float gap = bb.origin.x - (ba.origin.x + ba.size.width);
                    if (gap >= -1.0f && gap < 2.0f) {
                        g_autofree char *da = tio_geo_describe(a);
                        g_autofree char *db = tio_geo_describe(b);
                        g_autofree char *detail = g_strdup_printf(
                            "parent=%s gap_x=%.1fpx", container->path, gap);
                        tio_geo_add(audit, "cramped-gap-x", da, db, detail);
                        audit->gap_count++;
                    }
                }
                /* Check vertical center alignment & framed-control height match */
                float min_cy = G_MAXFLOAT, max_cy = -G_MAXFLOAT;
                GtkWidget *min_cy_w = NULL, *max_cy_w = NULL;
                float min_fh = G_MAXFLOAT, max_fh = -G_MAXFLOAT;
                GtkWidget *min_fh_w = NULL, *max_fh_w = NULL;
                guint cy_count = 0, fh_count = 0;
                for (guint p = 0; p < row->len; ++p) {
                    GtkWidget *c = g_ptr_array_index(row, p);
                    if (GTK_IS_SEPARATOR(c) || gtk_widget_has_css_class(c, "tio-divider") ||
                        gtk_widget_has_css_class(c, "tio-traffic-lights"))
                        continue;
                    if (!tio_geo_is_single_line(c)) continue;
                    /* Skip multi-row containers inside a horizontal box */
                    if (tio_geo_is_vertical_container(c, audit->target))
                        continue;
                    graphene_rect_t bc;
                    if (!tio_geo_bounds(c, audit->target, &bc)) continue;
                    float cy = bc.origin.y + bc.size.height * 0.5f;
                    if (cy < min_cy) { min_cy = cy; min_cy_w = c; }
                    if (cy > max_cy) { max_cy = cy; max_cy_w = c; }
                    cy_count++;
                    if (tio_geo_is_framed_control(c)) {
                        if (bc.size.height < min_fh) { min_fh = bc.size.height; min_fh_w = c; }
                        if (bc.size.height > max_fh) { max_fh = bc.size.height; max_fh_w = c; }
                        fh_count++;
                    }
                }
                if (cy_count >= 2 && (max_cy - min_cy) > 3.5f) {
                    g_autofree char *da = tio_geo_describe(min_cy_w);
                    g_autofree char *db = tio_geo_describe(max_cy_w);
                    g_autofree char *detail = g_strdup_printf(
                        "parent=%s cy_drift=%.1fpx (%.1f vs %.1f)",
                        container->path, max_cy - min_cy, min_cy, max_cy);
                    tio_geo_add(audit, "row-center-drift", da, db, detail);
                    audit->align_count++;
                }
                if (fh_count >= 2 && (max_fh - min_fh) > 4.5f) {
                    g_autofree char *da = tio_geo_describe(min_fh_w);
                    g_autofree char *db = tio_geo_describe(max_fh_w);
                    g_autofree char *detail = g_strdup_printf(
                        "parent=%s height_diff=%.1fpx (%.1f vs %.1f)",
                        container->path, max_fh - min_fh, min_fh, max_fh);
                    tio_geo_add(audit, "row-height-mismatch", da, db, detail);
                    audit->height_count++;
                }
            }
            g_ptr_array_unref(row);
        }
    }

    /* 3. Vertical box gap check between adjacent framed controls */
    if (is_box && gtk_orientable_get_orientation(GTK_ORIENTABLE(w)) == GTK_ORIENTATION_VERTICAL &&
        kids->len >= 2 && !gtk_widget_has_css_class(w, "workspace-content")) {
        for (guint i = 0; i + 1 < kids->len; ++i) {
            GtkWidget *a = g_ptr_array_index(kids, i);
            GtkWidget *b = g_ptr_array_index(kids, i + 1);
            if (!tio_geo_is_framed_control(a) || !tio_geo_is_framed_control(b)) continue;
            graphene_rect_t ba, bb;
            if (!tio_geo_bounds(a, audit->target, &ba) || !tio_geo_bounds(b, audit->target, &bb)) continue;
            float gap = bb.origin.y - (ba.origin.y + ba.size.height);
            if (gap >= -1.0f && gap < 2.0f) {
                g_autofree char *da = tio_geo_describe(a);
                g_autofree char *db = tio_geo_describe(b);
                g_autofree char *detail = g_strdup_printf(
                    "parent=%s gap_y=%.1fpx", container->path, gap);
                tio_geo_add(audit, "cramped-gap-y", da, db, detail);
                audit->gap_count++;
            }
        }
    }
    g_ptr_array_unref(kids);
}

static GtkWidget *tio_geo_find_label(GtkWidget *w)
{
    if (GTK_IS_LABEL(w)) return w;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) {
        if (GTK_IS_POPOVER(c)) continue;
        GtkWidget *found = tio_geo_find_label(c);
        if (found) return found;
    }
    return NULL;
}

static void tio_geo_check_padding(TioGeoAudit *audit, TioGeoItem *item)
{
    GtkWidget *w = item->widget;
    gboolean is_tab = !g_strcmp0(gtk_widget_get_css_name(w), "tab");
    if (!item->framed_control && !is_tab) return;
    if (GTK_IS_ENTRY(w) || GTK_IS_SEARCH_ENTRY(w) || GTK_IS_SPIN_BUTTON(w)) return;
    if (gtk_widget_has_css_class(w, "image-button") || gtk_widget_has_css_class(w, "tio-overflow"))
        return;

    GtkWidget *lbl = tio_geo_find_label(w);
    if (!lbl || !gtk_widget_get_mapped(lbl)) return;
    const char *text = gtk_label_get_text(GTK_LABEL(lbl));
    if (!text || !*text) return;
    PangoLayout *layout = gtk_label_get_layout(GTK_LABEL(lbl));
    if (!layout || pango_layout_get_line_count(layout) > 1) return;

    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    if (ink.width <= 0 || ink.height <= 0) return;

    int ox = 0, oy = 0;
    gtk_label_get_layout_offsets(GTK_LABEL(lbl), &ox, &oy);
    graphene_rect_t lb;
    if (!gtk_widget_compute_bounds(lbl, audit->target, &lb)) return;

    float ink_l = lb.origin.x + (float)(ox + ink.x);
    float ink_t = lb.origin.y + (float)(oy + ink.y);
    float ink_r = ink_l + (float)ink.width;
    float ink_b = ink_t + (float)ink.height;

    float log_t = lb.origin.y + (float)(oy + logical.y);
    float log_b = log_t + (float)logical.height;

    float pad_l = ink_l - item->bounds.origin.x;
    float pad_r = (item->bounds.origin.x + item->bounds.size.width) - ink_r;
    float pad_t = ink_t - item->bounds.origin.y;
    float pad_b = (item->bounds.origin.y + item->bounds.size.height) - ink_b;
    float log_pad_t = log_t - item->bounds.origin.y;
    float log_pad_b = (item->bounds.origin.y + item->bounds.size.height) - log_b;

    if (pad_t < 3.0f || pad_b < 3.0f) {
        g_autofree char *detail = g_strdup_printf(
            "path=%s pad_t=%.1f pad_b=%.1f ctrl_h=%.1f ink_h=%d",
            item->path, pad_t, pad_b, item->bounds.size.height, ink.height);
        tio_geo_add(audit, "tight-vertical-padding", item->summary, NULL, detail);
        audit->padding_count++;
    } else if (fabsf(log_pad_t - log_pad_b) > 4.0f) {
        g_autofree char *detail = g_strdup_printf(
            "path=%s log_pad_t=%.1f log_pad_b=%.1f pad_t=%.1f pad_b=%.1f ctrl_h=%.1f",
            item->path, log_pad_t, log_pad_b, pad_t, pad_b, item->bounds.size.height);
        tio_geo_add(audit, "asymmetric-vertical-padding", item->summary, NULL, detail);
        audit->padding_count++;
    }
    if (pad_l < 5.0f || pad_r < 5.0f) {
        g_autofree char *detail = g_strdup_printf(
            "path=%s pad_l=%.1f pad_r=%.1f ctrl_w=%.1f ink_w=%d",
            item->path, pad_l, pad_r, item->bounds.size.width, ink.width);
        tio_geo_add(audit, "tight-horizontal-padding", item->summary, NULL, detail);
        audit->padding_count++;
    }
}

static void tio_geo_check_workspace_edges(TioGeoAudit *audit)
{
    if (!GTK_IS_WINDOW(audit->target)) return;
    graphene_rect_t term = GRAPHENE_RECT_INIT(0, 0, 0, 0);
    gboolean has_term = FALSE;
    TioGeoItem *toolbar = NULL, *composer = NULL;
    for (guint i = 0; i < audit->items->len; ++i) {
        TioGeoItem *it = g_ptr_array_index(audit->items, i);
        if (gtk_widget_has_css_class(it->widget, "terminal-frame")) {
            term = it->bounds; has_term = TRUE;
        } else if (tio_geo_is_tio_adaptive_bar(it->widget) &&
                   gtk_widget_has_css_class(it->widget, "tio-panel-strip")) {
            toolbar = it;
        } else if (tio_geo_is_tio_adaptive_bar(it->widget) &&
                   gtk_widget_has_css_class(it->widget, "tio-composer")) {
            composer = it;
        }
    }
    if (!has_term) return;
    /* When a right-hand side dock is visible alongside the terminal, align
     * toolbar/composer outer edges to the combined horizontal workspace body
     * (handles both Linux console->instruments and Windows overlay->stack->console->instruments). */
    for (guint i = 0; i < audit->items->len; ++i) {
        TioGeoItem *it = g_ptr_array_index(audit->items, i);
        if (gtk_widget_has_css_class(it->widget, "terminal-frame")) {
            for (GtkWidget *p = gtk_widget_get_parent(it->widget); p && p != audit->target;
                 p = gtk_widget_get_parent(p)) {
                if (tio_geo_is_orientable_box(p) &&
                    gtk_orientable_get_orientation(GTK_ORIENTABLE(p)) == GTK_ORIENTATION_HORIZONTAL) {
                    graphene_rect_t ib;
                    if (tio_geo_bounds(p, audit->target, &ib) &&
                        ib.size.width > term.size.width + 1.0f &&
                        fabsf(ib.size.height - term.size.height) < 12.0f) {
                        term = ib;
                    }
                    break;
                }
            }
            break;
        }
    }
    TioGeoItem *bars[2] = {toolbar, composer};
    const char *names[2] = {"toolbar", "composer"};
    for (int k = 0; k < 2; ++k) {
        if (!bars[k]) continue;
        GtkNative *surface = gtk_widget_get_native(audit->target);
        float min_l = G_MAXFLOAT, max_r = -G_MAXFLOAT;
        guint visible_children = 0;
        for (GtkWidget *c = gtk_widget_get_first_child(bars[k]->widget); c;
             c = gtk_widget_get_next_sibling(c)) {
            if (GTK_IS_POPOVER(c)) continue;
            graphene_rect_t b;
            if (!tio_geo_visible_mapped(c, surface, audit->target, &b)) continue;
            min_l = MIN(min_l, b.origin.x);
            max_r = MAX(max_r, b.origin.x + b.size.width);
            visible_children++;
        }
        if (!visible_children) continue;
        float term_l = term.origin.x;
        float term_r = term.origin.x + term.size.width;
        if (fabsf(min_l - term_l) > 2.5f || fabsf(max_r - term_r) > 2.5f) {
            g_autofree char *detail = g_strdup_printf(
                "%s=[%.1f..%.1f] terminal=[%.1f..%.1f] dl=%.1f dr=%.1f",
                names[k], min_l, max_r, term_l, term_r, min_l - term_l, term_r - max_r);
            tio_geo_add(audit, "workspace-edge-misaligned", names[k], "terminal-frame", detail);
            audit->edge_count++;
        }
    }
}

static guint tio_ui_geometry_audit(GtkWidget *target, GtkWindow *parent_window,
                                   const char *directory, const char *state)
{
    g_assert_true(gtk_widget_get_mapped(target));
    TioGeoAudit audit = {
        .target = target,
        .parent_window = parent_window,
        .target_w = (float)gtk_widget_get_width(target),
        .target_h = (float)gtk_widget_get_height(target),
        .items = g_ptr_array_new_with_free_func(tio_geo_item_free),
        .findings = g_string_new(NULL),
    };
    tio_geo_collect(&audit, target, G_OBJECT_TYPE_NAME(target));

    /* Per-container checks & per-control checks */
    for (guint i = 0; i < audit.items->len; ++i) {
        TioGeoItem *it = g_ptr_array_index(audit.items, i);
        tio_geo_check_container(&audit, it);
        tio_geo_check_padding(&audit, it);
        if (!it->scrolled_descendant && !it->internal_chrome && it->widget != target) {
            if (it->bounds.origin.x < -1.5f || it->bounds.origin.y < -1.5f ||
                it->bounds.origin.x + it->bounds.size.width > audit.target_w + 1.5f ||
                it->bounds.origin.y + it->bounds.size.height > audit.target_h + 1.5f) {
                g_autofree char *detail = g_strdup_printf(
                    "path=%s bounds=[%.1f,%.1f,%.1f,%.1f] surface=%.0fx%.0f",
                    it->path, it->bounds.origin.x, it->bounds.origin.y,
                    it->bounds.size.width, it->bounds.size.height,
                    audit.target_w, audit.target_h);
                tio_geo_add(&audit, "outside-surface", it->summary, NULL, detail);
                audit.bounds_count++;
            }
        }
    }

    /* Cross-control overlap check across the entire surface (using viewport-clipped bounds) */
    for (guint i = 0; i < audit.items->len; ++i) {
        TioGeoItem *a = g_ptr_array_index(audit.items, i);
        if (!a->leaf_control || a->in_overlay_child || a->clipped_out) continue;
        for (guint j = i + 1; j < audit.items->len; ++j) {
            TioGeoItem *b = g_ptr_array_index(audit.items, j);
            if (!b->leaf_control || b->in_overlay_child || b->clipped_out) continue;
            if (tio_geo_ancestor_or_same(a->widget, b->widget)) continue;
            /* Skip siblings already checked under the same direct parent */
            if (gtk_widget_get_parent(a->widget) == gtk_widget_get_parent(b->widget)) continue;
            graphene_rect_t inter;
            if (graphene_rect_intersection(&a->visible_bounds, &b->visible_bounds, &inter) &&
                inter.size.width > 1.5f && inter.size.height > 1.5f) {
                g_autofree char *detail = g_strdup_printf(
                    "overlap=%.1fx%.1f a=%s[%.1f,%.1f,%.1f,%.1f] b=%s[%.1f,%.1f,%.1f,%.1f]",
                    inter.size.width, inter.size.height,
                    a->path, a->visible_bounds.origin.x, a->visible_bounds.origin.y,
                    a->visible_bounds.size.width, a->visible_bounds.size.height,
                    b->path, b->visible_bounds.origin.x, b->visible_bounds.origin.y,
                    b->visible_bounds.size.width, b->visible_bounds.size.height);
                tio_geo_add(&audit, "control-overlap", a->summary, b->summary, detail);
                audit.overlap_count++;
            }
        }
    }

    /* Oversized popover check against parent window */
    if (GTK_IS_POPOVER(target) && parent_window && gtk_widget_get_mapped(GTK_WIDGET(parent_window))) {
        float pw = (float)gtk_widget_get_width(GTK_WIDGET(parent_window));
        float ph = (float)gtk_widget_get_height(GTK_WIDGET(parent_window));
        if (audit.target_h > ph - 16.0f || audit.target_w > pw - 16.0f) {
            g_autofree char *detail = g_strdup_printf(
                "popover=%.0fx%.0f parent_window=%.0fx%.0f",
                audit.target_w, audit.target_h, pw, ph);
            tio_geo_add(&audit, "popover-oversized", state, NULL, detail);
            audit.bounds_count++;
        }
    }

    tio_geo_check_workspace_edges(&audit);

    if (directory) {
        g_mkdir_with_parents(directory, 0755);
        g_autofree char *name = g_strdup_printf("%s.geo.json", state);
        g_autofree char *path = g_build_filename(directory, name, NULL);
        GString *json = g_string_new("{\"state\":");
        tio_geo_json_str(json, state);
        g_string_append_printf(json,
            ",\"surface\":[%.0f,%.0f],\"counts\":{\"total\":%u,\"overlap\":%u,"
            "\"gap\":%u,\"align\":%u,\"height\":%u,\"padding\":%u,\"bounds\":%u,\"edge\":%u},"
            "\"findings\":[%s]}\n",
            audit.target_w, audit.target_h, audit.finding_count,
            audit.overlap_count, audit.gap_count, audit.align_count,
            audit.height_count, audit.padding_count, audit.bounds_count,
            audit.edge_count, audit.findings->str);
        g_file_set_contents(path, json->str, json->len, NULL);
        g_string_free(json, TRUE);
    }

    g_print("UI_GEO %s total=%u (overlap=%u gap=%u align=%u height=%u pad=%u bounds=%u edge=%u)\n",
            state, audit.finding_count, audit.overlap_count, audit.gap_count,
            audit.align_count, audit.height_count, audit.padding_count,
            audit.bounds_count, audit.edge_count);
    if (audit.finding_count)
        g_printerr("UI_GEO_FINDINGS %s [%s]\n", state, audit.findings->str);

    guint count = audit.finding_count;
    g_string_free(audit.findings, TRUE);
    g_ptr_array_unref(audit.items);
    return count;
}

#endif
