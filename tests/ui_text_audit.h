/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef TIO_TEST_UI_TEXT_AUDIT_H
#define TIO_TEST_UI_TEXT_AUDIT_H

/* Test-only audit. Capture and inspect the SAME render node. A separate call is
 * required for each mapped GtkPopover (a separate native surface). No widget
 * names or application strings are exempted. JSON retains all topology, even
 * hidden/unallocated GTK implementation children, with their actual status.
 * Coordinates and tolerances are logical pixels; PNG output is exactly 2x.
 * Requires GTK >= 4.12. Public GTK has no GtkText layout accessor, so editable
 * source metrics are explicitly marked reconstructed, while its visible ink is
 * audited from the real GSK glyph nodes, just like labels and text views. */
#include <gtk/gtk.h>
#include <math.h>

typedef struct {
    GtkWidget *widget;
    char *path;
    graphene_rect_t bounds, clip, control_bounds, viewport_bounds;
    gboolean has_bounds, partial_viewport, editable, placeholder, data, same_surface;
    gboolean control_exceeds_viewport;
    int horizontal_policy, vertical_policy;
} TioUiAuditOwner;

typedef struct {
    GtkWidget *target;
    GString *widgets, *layouts, *glyphs, *offenders;
    GPtrArray *owners;
    guint widget_count, mapped_count, zero_count, layout_count, text_nodes;
    guint visible_glyphs, empty_glyphs, clipped_glyphs, viewport_glyphs, outside_glyphs;
    guint scroll_glyphs, offender_count, ellipsized_count, node_count;
} TioUiAudit;

static void tio_audit_json_string(GString *out, const char *str)
{
    g_string_append_c(out, '"');
    for (const unsigned char *p = (const unsigned char *)(str ? str : ""); *p; ++p) {
        switch (*p) {
        case '"': g_string_append(out, "\\\""); break;
        case '\\': g_string_append(out, "\\\\"); break;
        case '\n': g_string_append(out, "\\n"); break;
        case '\r': g_string_append(out, "\\r"); break;
        case '\t': g_string_append(out, "\\t"); break;
        default:
            if (*p < 32) g_string_append_printf(out, "\\u%04x", *p);
            else g_string_append_c(out, *p);
        }
    }
    g_string_append_c(out, '"');
}

static void tio_audit_rect_json(GString *out, const graphene_rect_t *r)
{
    g_string_append_printf(out, "[%.3f,%.3f,%.3f,%.3f]",
                           r->origin.x, r->origin.y, r->size.width, r->size.height);
}

static gboolean tio_audit_contains(const graphene_rect_t *outer, const graphene_rect_t *inner)
{
    /* Half a logical pixel covers Pango ink rounding without hiding a missing
     * row of pixels in the 2x screenshot. Never compare natural text width to
     * allocation to infer clipping: wrapped text and glyph bearings differ. */
    const float epsilon = .5f;
    return inner->origin.x >= outer->origin.x - epsilon &&
           inner->origin.y >= outer->origin.y - epsilon &&
           inner->origin.x + inner->size.width <= outer->origin.x + outer->size.width + epsilon &&
           inner->origin.y + inner->size.height <= outer->origin.y + outer->size.height + epsilon;
}

static void tio_audit_intersect(graphene_rect_t *clip, const graphene_rect_t *other)
{
    graphene_rect_t result;
    if (!graphene_rect_intersection(clip, other, &result))
        result = GRAPHENE_RECT_INIT(0, 0, 0, 0);
    *clip = result;
}

static void tio_audit_owner_free(gpointer data)
{
    TioUiAuditOwner *owner = data;
    g_free(owner->path); g_free(owner);
}

static void tio_audit_add_offender(TioUiAudit *audit, const char *kind, const char *path,
                                    const char *text)
{
    if (audit->offender_count++) g_string_append_c(audit->offenders, ',');
    g_string_append(audit->offenders, "{\"kind\":"); tio_audit_json_string(audit->offenders, kind);
    g_string_append(audit->offenders, ",\"widget\":"); tio_audit_json_string(audit->offenders, path);
    g_string_append(audit->offenders, ",\"text\":"); tio_audit_json_string(audit->offenders, text);
    g_string_append_c(audit->offenders, '}');
}

static gboolean tio_audit_widget_is_data(GtkWidget *widget)
{
    GtkNative *surface = gtk_widget_get_native(widget);
    for (GtkWidget *p = widget; p && gtk_widget_get_native(p) == surface; p = gtk_widget_get_parent(p)) {
        if (GTK_IS_TEXT_VIEW(p)) return TRUE;
        /* VTE is optional for the native harness. Identify its actual runtime
         * ancestry rather than adding a VTE build dependency to this utility. */
        for (GType type = G_OBJECT_TYPE(p); type; type = g_type_parent(type))
            if (!g_strcmp0(g_type_name(type), "VteTerminal")) return TRUE;
    }
    return FALSE;
}

static void tio_audit_layout(TioUiAudit *audit, TioUiAuditOwner *owner,
                             PangoLayout *layout, const char *text, const char *kind,
                             int x, int y, gboolean actual)
{
    PangoRectangle ink, logical, natural_ink, natural_logical;
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    g_autoptr(PangoLayout) natural = pango_layout_copy(layout);
    pango_layout_set_width(natural, -1);
    pango_layout_set_height(natural, -1);
    pango_layout_set_ellipsize(natural, PANGO_ELLIPSIZE_NONE);
    pango_layout_get_pixel_extents(natural, &natural_ink, &natural_logical);
    gboolean ellipsized = actual && pango_layout_is_ellipsized(layout);
    if (audit->layout_count++) g_string_append_c(audit->layouts, ',');
    GString *out = audit->layouts;
    g_string_append(out, "{\"widget\":"); tio_audit_json_string(out, owner->path);
    g_string_append(out, ",\"kind\":"); tio_audit_json_string(out, kind);
    g_string_append(out, ",\"text\":"); tio_audit_json_string(out, text);
    g_string_append_printf(out, ",\"actual_layout\":%s,\"offset\":[%d,%d],"
        "\"layout_width\":%d,\"layout_height\":%d,\"ellipsized\":%s,\"wrap\":%d,"
        "\"ink\":[%d,%d,%d,%d],\"logical\":[%d,%d,%d,%d],"
        "\"natural_ink\":[%d,%d,%d,%d],\"natural_logical\":[%d,%d,%d,%d],"
        "\"ancestor_clip_widget_coords\":",
        actual ? "true" : "false", x, y, pango_layout_get_width(layout),
        pango_layout_get_height(layout), ellipsized ? "true" : "false", pango_layout_get_wrap(layout),
        ink.x, ink.y, ink.width, ink.height, logical.x, logical.y, logical.width, logical.height,
        natural_ink.x, natural_ink.y, natural_ink.width, natural_ink.height,
        natural_logical.x, natural_logical.y, natural_logical.width, natural_logical.height);
    graphene_rect_t widget_clip = owner->clip;
    graphene_matrix_t transform, inverse;
    if (gtk_widget_compute_transform(owner->widget, audit->target, &transform) &&
        graphene_matrix_inverse(&transform, &inverse))
        graphene_matrix_transform_bounds(&inverse, &owner->clip, &widget_clip);
    tio_audit_rect_json(out, &widget_clip);
    g_string_append_c(out, '}');
    if (ellipsized) {
        ++audit->ellipsized_count;
        if (!g_object_get_data(G_OBJECT(owner->widget), "tio-adaptive-path-tooltip") ||
            g_strcmp0(gtk_widget_get_tooltip_text(owner->widget), text))
            tio_audit_add_offender(audit, "pango-ellipsized", owner->path, text);
    }
    if (actual && owner->partial_viewport && owner->control_exceeds_viewport)
        tio_audit_add_offender(audit, "control-exceeds-viewport", owner->path, text);
}

static void tio_audit_widgets(TioUiAudit *audit, GtkWidget *widget, const char *path,
                              graphene_rect_t inherited_clip)
{
    TioUiAuditOwner *owner = g_new0(TioUiAuditOwner, 1);
    owner->widget = widget; owner->path = g_strdup(path);
    owner->horizontal_policy = owner->vertical_policy = -1;
    owner->same_surface = gtk_widget_get_native(widget) == gtk_widget_get_native(audit->target);
    owner->has_bounds = gtk_widget_compute_bounds(widget, audit->target, &owner->bounds);
    owner->clip = inherited_clip;
    owner->editable = GTK_IS_TEXT(widget);
    owner->placeholder = owner->editable && !*gtk_editable_get_text(GTK_EDITABLE(widget));
    owner->data = tio_audit_widget_is_data(widget);
    gboolean mapped = gtk_widget_get_mapped(widget);
    int w = gtk_widget_get_width(widget), h = gtk_widget_get_height(widget);
    if (mapped) ++audit->mapped_count;
    if (mapped && (w <= 0 || h <= 0)) ++audit->zero_count;
    /* GtkViewport/ScrolledWindow clip data by design. Record the viewport
     * relationship; partial UI rows remain visible in the topology/report. */
    GtkWidget *control = NULL;
    GtkNative *surface = gtk_widget_get_native(audit->target);
    for (GtkWidget *p = widget; p && gtk_widget_get_native(p) == surface; p = gtk_widget_get_parent(p)) {
        if (GTK_IS_BUTTON(p) || GTK_IS_CHECK_BUTTON(p)) control = p;
        if ((GTK_IS_SCROLLED_WINDOW(p) || GTK_IS_VIEWPORT(p)) && owner->has_bounds && gtk_widget_get_mapped(p)) {
            graphene_rect_t viewport;
            if (!gtk_widget_compute_bounds(p, audit->target, &viewport) ||
                viewport.size.width <= 0 || viewport.size.height <= 0) continue;
            if (GTK_IS_SCROLLED_WINDOW(p)) {
                GtkPolicyType horizontal, vertical;
                gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(p), &horizontal, &vertical);
                owner->horizontal_policy = horizontal; owner->vertical_policy = vertical;
            }
            if (!tio_audit_contains(&viewport, &owner->bounds)) owner->partial_viewport = TRUE;
            if (control) {
                graphene_rect_t control_bounds;
                if (gtk_widget_compute_bounds(control, audit->target, &control_bounds) &&
                    (control_bounds.size.height > viewport.size.height + .5f ||
                     control_bounds.size.width > viewport.size.width + .5f))
                    { owner->control_exceeds_viewport = TRUE; owner->control_bounds = control_bounds; owner->viewport_bounds = viewport; }
            }
        }
    }
    if (audit->widget_count++) g_string_append_c(audit->widgets, ',');
    GString *out = audit->widgets;
    g_string_append(out, "{\"path\":"); tio_audit_json_string(out, path);
    g_string_append(out, ",\"type\":"); tio_audit_json_string(out, G_OBJECT_TYPE_NAME(widget));
    g_string_append(out, ",\"css\":"); tio_audit_json_string(out, gtk_widget_get_css_name(widget));
    g_string_append_printf(out, ",\"same_surface\":%s,\"visible\":%s,\"child_visible\":%s,\"mapped\":%s,"
        "\"allocation\":[%d,%d],\"has_bounds\":%s,\"bounds\":",
        owner->same_surface ? "true" : "false", gtk_widget_get_visible(widget) ? "true" : "false", gtk_widget_get_child_visible(widget) ? "true" : "false",
        mapped ? "true" : "false", w, h, owner->has_bounds ? "true" : "false");
    tio_audit_rect_json(out, &owner->bounds);
    g_string_append(out, ",\"ancestor_clip\":"); tio_audit_rect_json(out, &owner->clip);
    int hmin = 0, hnat = 0, vmin = 0, vnat = 0;
    /* Inspect allocated containers without asking GTK to repeat parent layout
     * with a synthetic width. Composite content widths exclude CSS insets;
     * feeding them into measure() can exercise a layout the app never uses.
     * Leaf text requisitions are diagnostic. The gate uses real layouts,
     * allocations and clip nodes throughout the complete widget tree. */
    gboolean measured = mapped && w > 0 && h > 0 &&
        (GTK_IS_LABEL(widget) || GTK_IS_TEXT(widget));
    if (measured) {
        gtk_widget_measure(widget, GTK_ORIENTATION_HORIZONTAL, -1, &hmin, &hnat, NULL, NULL);
        /* GTK allocates some CSS content boxes below their outer minimum.
         * Asking their measure vfunc for that invalid outer width produces a
         * warning (not a UI defect). Preserve actual allocation separately. */
        gtk_widget_measure(widget, GTK_ORIENTATION_VERTICAL, w > 0 ? MAX(w, hmin) : -1, &vmin, &vnat, NULL, NULL);
    }
    g_string_append_printf(out, ",\"measured\":%s,\"minimum\":[%d,%d],\"natural\":[%d,%d],\"overflow\":%d,"
        "\"partial_viewport\":%s,\"control_exceeds_viewport\":%s,\"scrolling_data\":%s", measured ? "true" : "false", hmin, vmin, hnat, vnat,
        gtk_widget_get_overflow(widget), owner->partial_viewport ? "true" : "false", owner->control_exceeds_viewport ? "true" : "false", owner->data ? "true" : "false");
    g_string_append_printf(out, ",\"ancestor_scroll_policy\":[%d,%d]", owner->horizontal_policy, owner->vertical_policy);
    if (owner->control_exceeds_viewport) {
        g_string_append(out, ",\"oversized_control_bounds\":"); tio_audit_rect_json(out, &owner->control_bounds);
        g_string_append(out, ",\"limiting_viewport_bounds\":"); tio_audit_rect_json(out, &owner->viewport_bounds);
    }
    if (GTK_IS_SCROLLED_WINDOW(widget)) {
        GtkPolicyType horizontal, vertical;
        gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(widget), &horizontal, &vertical);
        g_string_append_printf(out, ",\"scroll_policy\":[%d,%d]", horizontal, vertical);
        GtkAdjustment *ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(widget));
        GtkAdjustment *va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(widget));
        g_string_append_printf(out, ",\"adjustments\":{\"horizontal\":[%.3f,%.3f,%.3f],"
            "\"vertical\":[%.3f,%.3f,%.3f]}", gtk_adjustment_get_value(ha), gtk_adjustment_get_upper(ha),
            gtk_adjustment_get_page_size(ha), gtk_adjustment_get_value(va), gtk_adjustment_get_upper(va), gtk_adjustment_get_page_size(va));
    }
    if (GTK_IS_EDITABLE(widget)) {
        g_string_append(out, ",\"editable_value\":");
        tio_audit_json_string(out, GTK_IS_TEXT(widget) && !gtk_text_get_visibility(GTK_TEXT(widget)) ? "<password-hidden>" : gtk_editable_get_text(GTK_EDITABLE(widget)));
    }
    if (GTK_IS_TEXT(widget)) {
        g_string_append(out, ",\"placeholder\":");
        tio_audit_json_string(out, gtk_text_get_placeholder_text(GTK_TEXT(widget)));
    }
    if (mapped) {
        g_string_append(out, ",\"tooltip\":"); tio_audit_json_string(out, gtk_widget_get_tooltip_text(widget));
        if (GTK_IS_WINDOW(widget)) {
            g_string_append(out, ",\"window_title\":"); tio_audit_json_string(out, gtk_window_get_title(GTK_WINDOW(widget)));
        }
        if (GTK_IS_DROP_DOWN(widget)) {
            GListModel *model = gtk_drop_down_get_model(GTK_DROP_DOWN(widget));
            g_string_append_printf(out, ",\"selected_index\":%u,\"options\":[", gtk_drop_down_get_selected(GTK_DROP_DOWN(widget)));
            if (GTK_IS_STRING_LIST(model)) for (guint i = 0; i < g_list_model_get_n_items(model); ++i) {
                if (i) g_string_append_c(out, ',');
                tio_audit_json_string(out, gtk_string_list_get_string(GTK_STRING_LIST(model), i));
            }
            g_string_append_c(out, ']');
        }
    }
    g_string_append_c(out, '}');
    g_ptr_array_add(audit->owners, owner);
    if (mapped && owner->same_surface && GTK_IS_LABEL(widget)) {
        int x, y; gtk_label_get_layout_offsets(GTK_LABEL(widget), &x, &y);
        tio_audit_layout(audit, owner, gtk_label_get_layout(GTK_LABEL(widget)),
            gtk_label_get_text(GTK_LABEL(widget)), "label", x, y, TRUE);
    } else if (mapped && owner->same_surface && GTK_IS_TEXT(widget)) {
        const char *value = gtk_editable_get_text(GTK_EDITABLE(widget));
        const char *text = *value ? value : gtk_text_get_placeholder_text(GTK_TEXT(widget));
        if (!gtk_text_get_visibility(GTK_TEXT(widget)) && *value) text = "<password-hidden>";
        g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(widget, text ? text : "");
        tio_audit_layout(audit, owner, layout, text, *value ? "editable-value" : "editable-placeholder", 0, 0, FALSE);
    }
    graphene_rect_t child_clip = inherited_clip;
    if (owner->has_bounds && (gtk_widget_get_overflow(widget) == GTK_OVERFLOW_HIDDEN ||
        GTK_IS_SCROLLED_WINDOW(widget) || GTK_IS_VIEWPORT(widget))) tio_audit_intersect(&child_clip, &owner->bounds);
    guint index = 0;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child), ++index) {
        /* Another native is a different surface: retain topology but its glyphs
         * must be captured explicitly as another state, never mixed here. */
        g_autofree char *child_path = g_strdup_printf("%s/%s[%u]", path, G_OBJECT_TYPE_NAME(child), index);
        tio_audit_widgets(audit, child, child_path, child_clip);
    }
}

static gboolean tio_audit_label_run_matches(GtkLabel *label, const PangoGlyphInfo *glyphs,
                                           guint n, PangoFont *font)
{
    PangoLayoutIter *iter = pango_layout_get_iter(gtk_label_get_layout(label));
    gboolean match = FALSE;
    do {
        PangoLayoutRun *run = pango_layout_iter_get_run_readonly(iter);
        if (!run || run->item->analysis.font != font || run->glyphs->num_glyphs < (int)n) continue;
        for (int start = 0; start + (int)n <= run->glyphs->num_glyphs && !match; ++start) {
            match = TRUE;
            for (guint j = 0; j < n; ++j)
                if (run->glyphs->glyphs[start + j].glyph != glyphs[j].glyph) { match = FALSE; break; }
        }
    } while (!match && pango_layout_iter_next_run(iter));
    pango_layout_iter_free(iter);
    return match;
}

static TioUiAuditOwner *tio_audit_glyph_owner(TioUiAudit *audit, const graphene_rect_t *ink,
                                            const PangoGlyphInfo *glyphs, guint n, PangoFont *font)
{
    TioUiAuditOwner *best = NULL;
    float area = G_MAXFLOAT;
    gboolean best_exact = FALSE;
    graphene_point_t center = GRAPHENE_POINT_INIT(ink->origin.x + ink->size.width / 2,
                                                 ink->origin.y + ink->size.height / 2);
    for (guint i = 0; i < audit->owners->len; ++i) {
        TioUiAuditOwner *owner = g_ptr_array_index(audit->owners, i);
        if (!owner->has_bounds || !owner->same_surface || !gtk_widget_get_mapped(owner->widget)) continue;
        if (!(GTK_IS_LABEL(owner->widget) || GTK_IS_TEXT(owner->widget) || owner->data)) continue;
        graphene_rect_t expanded = owner->bounds;
        graphene_rect_inset(&expanded, -2, -2);
        float candidate_area = owner->bounds.size.width * owner->bounds.size.height;
        graphene_rect_t intersection;
        gboolean overlaps = graphene_rect_intersection(&expanded, ink, &intersection);
        gboolean exact = overlaps && GTK_IS_LABEL(owner->widget) && tio_audit_label_run_matches(GTK_LABEL(owner->widget), glyphs, n, font);
        /* A two-digit terminal run can share glyph IDs with a distant baud
         * label. Actual spatial overlap is mandatory for source attribution. */
        gboolean geometric = !GTK_IS_LABEL(owner->widget) && graphene_rect_contains_point(&expanded, &center);
        if ((exact || geometric) &&
            ((!best_exact && exact) || (best_exact == exact && candidate_area <= area))) {
            best = owner; area = candidate_area; best_exact = exact;
        }
    }
    return best;
}

static void tio_audit_nodes(TioUiAudit *audit, GskRenderNode *node,
                            const graphene_matrix_t *to_root, graphene_rect_t clip, float opacity)
{
    ++audit->node_count;
    GskRenderNodeType type = gsk_render_node_get_node_type(node);
    if (type == GSK_TRANSFORM_NODE) {
        graphene_matrix_t local, combined;
        gsk_transform_to_matrix(gsk_transform_node_get_transform(node), &local);
        /* Graphene transforms use row-vector composition: local, then parent. */
        graphene_matrix_multiply(&local, to_root, &combined);
        tio_audit_nodes(audit, gsk_transform_node_get_child(node), &combined, clip, opacity);
        return;
    }
    if (type == GSK_CLIP_NODE || type == GSK_ROUNDED_CLIP_NODE) {
        const graphene_rect_t *local = type == GSK_CLIP_NODE ? gsk_clip_node_get_clip(node)
            : &gsk_rounded_clip_node_get_clip(node)->bounds;
        graphene_rect_t transformed;
        graphene_matrix_transform_bounds(to_root, local, &transformed);
        tio_audit_intersect(&clip, &transformed);
        tio_audit_nodes(audit, type == GSK_CLIP_NODE ? gsk_clip_node_get_child(node)
            : gsk_rounded_clip_node_get_child(node), to_root, clip, opacity);
        return;
    }
    if (type == GSK_OPACITY_NODE) opacity *= gsk_opacity_node_get_opacity(node);
    if (type == GSK_TEXT_NODE) {
        guint n = 0, nonempty = 0, clipped = 0, outside = 0;
        const PangoGlyphInfo *glyphs = gsk_text_node_get_glyphs(node, &n);
        PangoFont *font = gsk_text_node_get_font(node);
        const graphene_point_t *offset = gsk_text_node_get_offset(node);
        float pen = 0;
        graphene_rect_t run = GRAPHENE_RECT_INIT(0, 0, 0, 0);
        gboolean first = TRUE;
        for (guint i = 0; i < n; ++i) {
            PangoRectangle ink;
            pango_font_get_glyph_extents(font, glyphs[i].glyph, &ink, NULL);
            if (glyphs[i].glyph == PANGO_GLYPH_EMPTY || ink.width <= 0 || ink.height <= 0 ||
                opacity * gsk_text_node_get_color(node)->alpha <= 0) ++audit->empty_glyphs;
            else {
                graphene_rect_t local = GRAPHENE_RECT_INIT(
                    offset->x + pen + (glyphs[i].geometry.x_offset + ink.x) / (float)PANGO_SCALE,
                    offset->y + (glyphs[i].geometry.y_offset + ink.y) / (float)PANGO_SCALE,
                    ink.width / (float)PANGO_SCALE, ink.height / (float)PANGO_SCALE);
                graphene_rect_t root;
                graphene_matrix_transform_bounds(to_root, &local, &root);
                if (first) { run = root; first = FALSE; } else graphene_rect_union(&run, &root, &run);
                ++nonempty;
                if (!tio_audit_contains(&clip, &root)) ++clipped;
                graphene_rect_t intersection;
                if (!graphene_rect_intersection(&clip, &root, &intersection) ||
                    intersection.size.width <= 0 || intersection.size.height <= 0) ++outside;
            }
            pen += glyphs[i].geometry.width / (float)PANGO_SCALE;
        }
        graphene_rect_t visible_run;
        gboolean intersects_clip = graphene_rect_intersection(&run, &clip, &visible_run);
        TioUiAuditOwner *owner = tio_audit_glyph_owner(audit, intersects_clip ? &visible_run : &run, glyphs, n, font);
        const char *classification = "visible";
        if (nonempty && outside == nonempty) {
            /* Scroll snapshots retain offscreen text nodes. Their ink is
             * wholly outside the effective render clip and produces no pixels.
             * Report them, but do not call them visible clipped UI. */
            classification = "outside-render-clip";
        } else if (clipped) {
            if (owner && owner->partial_viewport && !owner->control_exceeds_viewport) { classification = "partial-viewport"; audit->viewport_glyphs += clipped; }
            else if (owner && (owner->data || (owner->editable && !owner->placeholder))) {
                classification = "scrolling-data"; audit->scroll_glyphs += clipped;
            } else {
                classification = "clipped-ui-ink";
                tio_audit_add_offender(audit, classification, owner ? owner->path : "<unmatched-rendered-glyphs>",
                    owner && GTK_IS_LABEL(owner->widget) ? gtk_label_get_text(GTK_LABEL(owner->widget)) : "");
            }
        }
        if (audit->text_nodes++) g_string_append_c(audit->glyphs, ',');
        GString *out = audit->glyphs;
        g_string_append(out, "{\"widget\":"); tio_audit_json_string(out, owner ? owner->path : "<unmatched-rendered-glyphs>");
        g_string_append(out, ",\"classification\":"); tio_audit_json_string(out, classification);
        g_string_append_printf(out, ",\"glyphs\":%u,\"nonempty_ink_glyphs\":%u,\"visible_ink_glyphs\":%u,\"outside_clip_glyphs\":%u,\"clipped_ink_glyphs\":%u,\"ink\":", n, nonempty, nonempty - outside, outside, clipped);
        tio_audit_rect_json(out, &run); g_string_append(out, ",\"effective_clip\":"); tio_audit_rect_json(out, &clip);
        g_autoptr(PangoFontDescription) font_description = pango_font_describe(font);
        g_autofree char *font_name = pango_font_description_to_string(font_description);
        g_string_append(out, ",\"font\":"); tio_audit_json_string(out, font_name); g_string_append_c(out, '}');
        audit->visible_glyphs += nonempty - outside; audit->clipped_glyphs += clipped; audit->outside_glyphs += outside;
    }
    /* Public generic enumeration is new in 4.22. Retain the older public-node
     * accessors so the repository's >=4.12 SDK continues to compile. */
#if GTK_CHECK_VERSION(4, 22, 0)
    gsize children = 0;
    GskRenderNode **nodes = gsk_render_node_get_children(node, &children);
    for (gsize i = 0; i < children; ++i) tio_audit_nodes(audit, nodes[i], to_root, clip, opacity);
#else
    switch (type) {
    case GSK_CONTAINER_NODE:
        for (guint i = 0; i < gsk_container_node_get_n_children(node); ++i)
            tio_audit_nodes(audit, gsk_container_node_get_child(node, i), to_root, clip, opacity);
        break;
    case GSK_DEBUG_NODE: tio_audit_nodes(audit, gsk_debug_node_get_child(node), to_root, clip, opacity); break;
    case GSK_OPACITY_NODE: tio_audit_nodes(audit, gsk_opacity_node_get_child(node), to_root, clip, opacity); break;
    case GSK_COLOR_MATRIX_NODE: tio_audit_nodes(audit, gsk_color_matrix_node_get_child(node), to_root, clip, opacity); break;
    case GSK_BLUR_NODE: tio_audit_nodes(audit, gsk_blur_node_get_child(node), to_root, clip, opacity); break;
    case GSK_SHADOW_NODE: tio_audit_nodes(audit, gsk_shadow_node_get_child(node), to_root, clip, opacity); break;
    case GSK_BLEND_NODE:
        tio_audit_nodes(audit, gsk_blend_node_get_bottom_child(node), to_root, clip, opacity);
        tio_audit_nodes(audit, gsk_blend_node_get_top_child(node), to_root, clip, opacity); break;
    case GSK_CROSS_FADE_NODE:
        tio_audit_nodes(audit, gsk_cross_fade_node_get_start_child(node), to_root, clip, opacity);
        tio_audit_nodes(audit, gsk_cross_fade_node_get_end_child(node), to_root, clip, opacity); break;
    default: break;
    }
#endif
}

static guint tio_ui_audit_capture(GtkWidget *target, const char *directory, const char *state)
{
    g_assert_true(gtk_widget_get_mapped(target));
    /* NULL requests the identical in-memory audit without success artifacts. */
    if (directory) g_assert_cmpint(g_mkdir_with_parents(directory, 0755), ==, 0);
    g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(target);
    g_autoptr(GskRenderNode) node = NULL;
    int width = 0, height = 0;
    const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    /* On macOS a newly mapped popover can acquire its native backing node
     * after its first allocation. Await an actual painted frame, and still
     * require a real node for every state before running the ink audit. */
    while (gtk_widget_get_mapped(target) && g_get_monotonic_time() < deadline) {
        width = gtk_widget_get_width(target); height = gtk_widget_get_height(target);
        g_assert_cmpint(width, >, 0); g_assert_cmpint(height, >, 0);
        GtkSnapshot *snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), width, height);
        node = gtk_snapshot_free_to_node(snapshot);
        if (node) break;
        GdkFrameClock *target_clock = gtk_widget_get_frame_clock(target);
        if (!target_clock) break;
        g_autoptr(GdkFrameClock) clock = g_object_ref(target_clock);
        gint64 frame = gdk_frame_clock_get_frame_counter(clock);
        gtk_widget_queue_draw(target);
        while (gtk_widget_get_mapped(target) && gdk_frame_clock_get_frame_counter(clock) == frame &&
               g_get_monotonic_time() < deadline) {
            g_main_context_iteration(NULL, FALSE);
            g_usleep(500);
        }
    }
    if (!node) g_error("No painted GSK node for %s (%s)", state, G_OBJECT_TYPE_NAME(target));
    TioUiAudit audit = {.target = target, .widgets = g_string_new(NULL),
        .layouts = g_string_new(NULL), .glyphs = g_string_new(NULL), .offenders = g_string_new(NULL),
        .owners = g_ptr_array_new_with_free_func(tio_audit_owner_free)};
    graphene_rect_t bounds = GRAPHENE_RECT_INIT(0, 0, width, height);
    tio_audit_widgets(&audit, target, G_OBJECT_TYPE_NAME(target), bounds);
    graphene_matrix_t identity; graphene_matrix_init_identity(&identity);
    tio_audit_nodes(&audit, node, &identity, bounds, 1);
    if (directory) {
        /* Scaling the original render tree, not asking the paintable to reflow at
         * another size, guarantees that the audit matches the captured text. */
        GtkSnapshot *snapshot = gtk_snapshot_new(); gtk_snapshot_scale(snapshot, 2, 2);
        gtk_snapshot_append_node(snapshot, node);
        g_autoptr(GskRenderNode) scaled = gtk_snapshot_free_to_node(snapshot);
        graphene_rect_t pixels = GRAPHENE_RECT_INIT(0, 0, width * 2, height * 2);
        GtkNative *native = gtk_widget_get_native(target); g_assert_nonnull(native);
        GskRenderer *renderer = gtk_native_get_renderer(native); g_assert_nonnull(renderer);
        g_autoptr(GdkTexture) texture = gsk_renderer_render_texture(renderer, scaled, &pixels);
        g_autofree char *png_name = g_strdup_printf("%s.png", state);
        g_autofree char *png_path = g_build_filename(directory, png_name, NULL);
        g_assert_true(gdk_texture_save_to_png(texture, png_path));
        GString *json = g_string_new("{\"schema\":1,\"state\":"); tio_audit_json_string(json, state);
        g_string_append_printf(json, ",\"pixel_scale\":2,\"logical_size\":[%d,%d],\"png_size\":[%d,%d],"
            "\"counts\":{\"widgets\":%u,\"mapped_widgets\":%u,\"mapped_zero_allocations\":%u,"
            "\"layouts\":%u,\"ellipsized_layouts\":%u,\"render_nodes\":%u,\"text_nodes\":%u,"
            "\"visible_ink_glyphs\":%u,\"empty_or_transparent_glyphs\":%u,\"clipped_ink_glyphs\":%u,\"outside_clip_glyphs\":%u,"
            "\"partial_viewport_glyphs\":%u,\"scrolling_data_glyphs\":%u,\"offenders\":%u},"
            "\"widgets\":[%s],\"layouts\":[%s],\"glyph_runs\":[%s],\"offenders\":[%s]}\n",
            width, height, gdk_texture_get_width(texture), gdk_texture_get_height(texture), audit.widget_count,
            audit.mapped_count, audit.zero_count, audit.layout_count, audit.ellipsized_count, audit.node_count,
            audit.text_nodes, audit.visible_glyphs, audit.empty_glyphs, audit.clipped_glyphs, audit.outside_glyphs, audit.viewport_glyphs,
            audit.scroll_glyphs, audit.offender_count, audit.widgets->str, audit.layouts->str, audit.glyphs->str, audit.offenders->str);
        g_autofree char *json_name = g_strdup_printf("%s.json", state);
        g_autofree char *json_path = g_build_filename(directory, json_name, NULL);
        g_autoptr(GError) error = NULL;
        g_assert_true(g_file_set_contents(json_path, json->str, json->len, &error));
        g_string_free(json, TRUE);
    }
    if (audit.offender_count)
        g_printerr("UI_AUDIT_OFFENDERS %s [%s]\n", state, audit.offenders->str);
    g_print("UI_AUDIT %s widgets=%u layouts=%u glyph_runs=%u offenders=%u\n", state,
        audit.widget_count, audit.layout_count, audit.text_nodes, audit.offender_count);
    g_string_free(audit.widgets, TRUE); g_string_free(audit.layouts, TRUE);
    g_string_free(audit.glyphs, TRUE); g_string_free(audit.offenders, TRUE); g_ptr_array_unref(audit.owners);
    return audit.offender_count;
}
#endif
