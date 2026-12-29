/* SPDX-License-Identifier: GPL-3.0-only */
#include "ui_adaptive_matrix.h"
#include "ui_text_audit.h"
#include "ui_geometry_audit.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <CoreGraphics/CGGeometry.h>
#include <gdk/macos/gdkmacos.h>
#include <objc/message.h>
#include <objc/runtime.h>
#endif

/* Backend-independent permanent gate. Every snapshot comes from the actual
 * application's allocated widget tree; no estimate or replacement UI can pass.
 * NULL output directories suppress disk writes, never Pango/GSK inspection. */
typedef struct {
    const char *locale, *theme, *proof_dir;
    int font, width, height, tall_height, max_height, inset_width, inset_height;
    guint dialogs, popups, defects, inspectors, plotters, replays, transfer_modes, updates;
    guint w15_semantic, w15_editors, w15_invalid, w15_saved, w15_rotation, w15_profiles, w15_previews, w15_replace;
    gboolean proof;
    GtkWindow *window;
    GtkWidget *terminal;
} Matrix;

#ifdef __APPLE__
/* Run the test harness process as an accessory app on macOS so tiling window
 * managers (e.g. AeroSpace) do not override requested matrix window sizes,
 * while keeping the real decorated production window and unified chrome. */
static void macos_prepare_test_app(void)
{
    Class nsapp_class = objc_getClass("NSApplication");
    if (!nsapp_class) return;
    id nsapp = ((id (*)(Class, SEL))objc_msgSend)(nsapp_class, sel_registerName("sharedApplication"));
    if (nsapp)
        ((BOOL (*)(id, SEL, long))objc_msgSend)(nsapp, sel_registerName("setActivationPolicy:"), 1L);
}

static int macos_usable_height(GtkWindow *window)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (!surface || !GDK_IS_MACOS_SURFACE(surface)) return 0;
    id nswin = (id)gdk_macos_surface_get_native_window(GDK_MACOS_SURFACE(surface));
    if (!nswin) return 0;
    id screen = ((id (*)(id, SEL))objc_msgSend)(nswin, sel_registerName("screen"));
    if (!screen) return 0;
    CGRect frame = ((CGRect (*)(id, SEL))objc_msgSend)(screen, sel_registerName("visibleFrame"));
    return frame.size.height > 0.0 ? (int)floor(frame.size.height) : 0;
}
#endif

static void painted(GdkFrameClock *clock, gpointer data)
{
    (void)clock;
    ++*(guint *)data;
}

static void settle(GtkWidget *widget)
{
    g_assert_true(gtk_widget_get_mapped(widget));
    GdkFrameClock *clock = gtk_widget_get_frame_clock(widget);
    g_assert_nonnull(clock);
    guint frames = 0;
    gulong id = g_signal_connect_after(clock, "after-paint", G_CALLBACK(painted), &frames);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    /* Two real frames cover resize -> overflow reparent -> second allocation.
     * No per-case fixed sleep, and animation is disabled before construction. */
    gtk_widget_queue_draw(widget);
    while (frames < 2 && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        if (frames == 1) gtk_widget_queue_draw(widget);
        g_usleep(500);
    }
    g_signal_handler_disconnect(clock, id);
    if (frames < 2) g_error("Adaptive matrix: no two real frames for %s", G_OBJECT_TYPE_NAME(widget));
}

static char *safe_name(const char *value)
{
    char *result = g_strdup(value);
    for (char *p = result; *p; ++p)
        if (!g_ascii_isalnum(*p) && *p != '_' && *p != '-') *p = '-';
    return result;
}

static char *case_name(Matrix *m, const char *state)
{
    g_autofree char *locale = safe_name(m->locale);
    g_autofree char *suffix = safe_name(state);
    return g_strdup_printf("%s-%s-font%d-%dx%d-%s", locale, m->theme,
                           m->font, m->width, m->height, suffix);
}

static gboolean fits_workspace(Matrix *m)
{
    GtkWidget *root = GTK_WIDGET(m->window);
    return gtk_widget_get_width(root) == m->width && gtk_widget_get_height(root) == m->height;
}

static void request_workspace_size(Matrix *m)
{
    gtk_window_set_default_size(m->window, m->width + m->inset_width, m->height + m->inset_height);
    gtk_widget_queue_resize(GTK_WIDGET(m->window));
}

static void dimensions(Matrix *m)
{
    if (fits_workspace(m)) return;
    GtkWidget *root = GTK_WIDGET(m->window);
    /* A delayed native configure can arrive after a dialog opens. A modal
     * parent may not paint; dispatch configure events without presenting it
     * or moving focus. GTK's real minimum continues to govern every request. */
    const gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    gint64 next_request = 0;
    while (!fits_workspace(m) && g_get_monotonic_time() < deadline) {
        gint64 now = g_get_monotonic_time();
        if (now >= next_request) {
            request_workspace_size(m);
            next_request = now + 100 * G_TIME_SPAN_MILLISECOND;
        }
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
    if (!fits_workspace(m)) {
        int min_width, min_height;
        gtk_widget_measure(root, GTK_ORIENTATION_HORIZONTAL, -1, &min_width, NULL, NULL, NULL);
        gtk_widget_measure(root, GTK_ORIENTATION_VERTICAL, m->width + m->inset_width,
                           &min_height, NULL, NULL, NULL);
        g_error("MATRIX %s %s font=%d requested=%dx%d actual=%dx%d CSD=%dx%d minimum=%dx%d",
                m->locale, m->theme, m->font, m->width, m->height, gtk_widget_get_width(root),
                gtk_widget_get_height(root), m->inset_width, m->inset_height, min_width, min_height);
    }
}

/* Compare the localized active value against the allocated control. Measuring
 * its rendered GtkLabel below also checks the space consumed by GTK chrome.
 * Model mutation and widest-choice reservation have dedicated component tests. */
static void measurements(GtkWidget *widget, GtkNative *native, const char *state)
{
    if (!gtk_widget_get_mapped(widget) || gtk_widget_get_native(widget) != native) return;
    if (GTK_IS_LABEL(widget)) {
        GtkLabel *label = GTK_LABEL(widget);
        PangoLayout *layout = gtk_label_get_layout(label);
        if (!gtk_label_get_wrap(label) && !pango_layout_is_ellipsized(layout)) {
            PangoRectangle logical;
            pango_layout_get_pixel_extents(layout, NULL, &logical);
            if (logical.width > gtk_widget_get_width(widget) + 1)
                g_error("MATRIX %s label width=%d text width=%d text=%s", state,
                        gtk_widget_get_width(widget), logical.width, gtk_label_get_text(label));
        }
    }
    if (GTK_IS_DROP_DOWN(widget)) {
        GtkDropDown *dropdown = GTK_DROP_DOWN(widget);
        GListModel *model = gtk_drop_down_get_model(dropdown);
        guint selected = gtk_drop_down_get_selected(dropdown);
        if (GTK_IS_STRING_LIST(model) && selected < g_list_model_get_n_items(model)) {
            const char *text = gtk_string_list_get_string(GTK_STRING_LIST(model), selected);
            g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(widget, text);
            int label_width = 0;
            pango_layout_get_pixel_size(layout, &label_width, NULL);
            if (gtk_widget_get_width(widget) < label_width &&
                !gtk_widget_has_css_class(widget, "tio-path-dropdown"))
                g_error("MATRIX %s dropdown allocation=%d active width=%d text=%s",
                        state, gtk_widget_get_width(widget), label_width, text);
        }
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        measurements(child, native, state);
}

static void capture(Matrix *m, GtkWidget *target, const char *state)
{
    g_autofree char *name = case_name(m, state);
    dimensions(m);
    measurements(target, gtk_widget_get_native(target), name);
    gboolean inspector = !strcmp(state, "analyzer-binary-inspector");
    gboolean plotter = !strcmp(state, "telemetry-plotter");
    gboolean replay = !strcmp(state, "offline-replay");
    gboolean update = g_str_has_prefix(state, "update-");
    gboolean wave15 = g_str_has_prefix(state, "wave15-");
    gboolean save = m->proof && (wave15 || update || inspector || plotter || replay || (m->height == m->tall_height && (!strcmp(state, "collapsed") ||
        (m->width == 680 && (!strcmp(state, "quick-deck") || strstr(state, "overflow"))))));
    guint offenders = tio_ui_audit_capture(target, save ? m->proof_dir : NULL, name);
    guint geo = tio_ui_geometry_audit(target, GTK_IS_POPOVER(target) ? m->window : NULL,
                                      save ? m->proof_dir : NULL, name);
    m->defects += offenders + geo;
    if (inspector) ++m->inspectors;
    if (plotter) ++m->plotters;
    if (replay) ++m->replays;
    if (update) ++m->updates;
    if (!strcmp(state, "wave15-normal-semantic") || !strcmp(state, "wave15-vte-semantic")) ++m->w15_semantic;
    if (!strcmp(state, "wave15-highlight-editor")) ++m->w15_editors;
    if (!strcmp(state, "wave15-highlight-invalid")) ++m->w15_invalid;
    if (!strcmp(state, "wave15-highlight-saved")) ++m->w15_saved;
    if (!strcmp(state, "wave15-receive-log-rotation")) ++m->w15_rotation;
    if (!strcmp(state, "wave15-profile-settings")) ++m->w15_profiles;
    if (!strcmp(state, "wave15-profile-import-preview")) ++m->w15_previews;
    if (!strcmp(state, "wave15-profile-import-replace")) ++m->w15_replace;
    if (g_str_has_prefix(state, "advanced-transfer-mode-")) ++m->transfer_modes;
}

/* The backend fixture presents each real application page explicitly. Only
 * open the bar's mapped overflow surfaces here. Dropdowns/stack internals
 * must continue to follow the production selection, including the terminal. */
static void overflow(Matrix *m, GtkWidget *widget)
{
    if (!gtk_widget_get_mapped(widget) || GTK_IS_POPOVER(widget)) return;
    if (GTK_IS_MENU_BUTTON(widget) &&
        gtk_widget_has_css_class(widget, "tio-overflow")) {
        g_print("MATRIX_OPEN overflow %u\n", m->popups + 1);
        gtk_menu_button_popup(GTK_MENU_BUTTON(widget));
        GtkWidget *popup = GTK_WIDGET(gtk_menu_button_get_popover(GTK_MENU_BUTTON(widget)));
        settle(popup);
        g_autofree char *state = g_strdup_printf("overflow-%u", ++m->popups);
        capture(m, popup, state);
        gtk_menu_button_popdown(GTK_MENU_BUTTON(widget));
        settle(GTK_WIDGET(m->window));
        return;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        overflow(m, child);
}

static double viewport_minimum(int font)
{
    /* Standard desktop sizes keep >= 78% terminal viewport while giving
     * controls optical padding; large accessibility fonts scale cleanly. */
    if (font <= 14) return .78;
    if (font <= 17) return .75;
    return .72;
}

static void inspect_dialog(GtkWidget *target, const char *state, gpointer data)
{
    Matrix *m = data;
    ++m->dialogs;
    if (!strcmp(state, "connected-highlighted")) {
        settle(GTK_WIDGET(m->window));
        g_assert_true(gtk_widget_get_mapped(target));
        graphene_rect_t bounds;
        g_assert_true(gtk_widget_compute_bounds(target, GTK_WIDGET(m->window), &bounds));
        double ratio = bounds.size.height / gtk_widget_get_height(GTK_WIDGET(m->window));
        double required = viewport_minimum(m->font);
        g_print("MATRIX_VIEWPORT %s %s font=%d width=%d state=%s ratio=%.5f required=%.3f\n",
                m->locale, m->theme, m->font, m->width, state, ratio, required);
        if (ratio < required) ++m->defects;
        capture(m, GTK_WIDGET(m->window), state);
        return;
    }
    settle(target);
    if (GTK_IS_WINDOW(target) && gtk_widget_get_width(target) > m->width) {
        /* Frame clocks and the WM configure queue run independently. A
         * delayed initial configure can restore the production default width.
         * Reissue the resize once it has landed, then require the real fit. */
        GtkWindow *window = GTK_WINDOW(target);
        gtk_window_set_default_size(window, m->width, m->height);
        const gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
        while (gtk_widget_get_width(target) > m->width && g_get_monotonic_time() < deadline)
            settle(target);
        if (gtk_widget_get_width(target) > m->width) {
            int width, height, minimum;
            gtk_window_get_default_size(window, &width, &height);
            gtk_widget_measure(target, GTK_ORIENTATION_HORIZONTAL, -1, &minimum, NULL, NULL, NULL);
            g_error("MATRIX %s %s %dpt dialog %s requested=%d actual=%d default=%dx%d minimum=%d",
                    m->locale, m->theme, m->font, state, m->width, gtk_widget_get_width(target),
                    width, height, minimum);
        }
    }
    capture(m, target, state);
}

static void viewport(Matrix *m, const char *state, double required)
{
    dimensions(m);
    g_assert_true(gtk_widget_get_mapped(m->terminal));
    graphene_rect_t bounds;
    g_assert_true(gtk_widget_compute_bounds(m->terminal, GTK_WIDGET(m->window), &bounds));
    graphene_rect_t window_bounds = GRAPHENE_RECT_INIT(0, 0, m->width, m->height);
    if (!tio_audit_contains(&window_bounds, &bounds)) g_error("MATRIX terminal lies outside real window");
    double ratio = bounds.size.height / gtk_widget_get_height(GTK_WIDGET(m->window));
    g_print("MATRIX_VIEWPORT %s %s font=%d width=%d state=%s terminal=%.1fx%.1f ratio=%.5f required=%.3f height=%d\n",
            m->locale, m->theme, m->font, m->width, state, bounds.size.width, bounds.size.height,
            ratio, required, m->height);
    if (ratio < required) {
        ++m->defects;
        g_printerr("MATRIX %s terminal height ratio %.5f < %.3f\n", state, ratio, required);
    }
    capture(m, GTK_WIDGET(m->window), state);
}

static void resize_workspace(Matrix *m, int height)
{
    m->height = height;
    request_workspace_size(m);
    settle(GTK_WIDGET(m->window));
    dimensions(m);
}

static void workspace_case(Matrix *m, gpointer workspace)
{
    /* Measure the drawable/scrolling terminal against the allocated inner GTK
     * window at 720 and 760 logical pixels across all locales, themes and sizes. */
    const double collapsed_minimum = viewport_minimum(m->font);
    int tall = 760, short_height = 720;
    if (m->max_height > 0 && m->max_height < tall) tall = m->max_height;
    if (short_height >= tall) short_height = MAX(480, tall - 40);
    m->tall_height = tall;
    /* Preserve the exact 720px chrome pixel budget when a headless virtual
     * display clamps the usable work area below 720 logical pixels. */
    const double tall_minimum = tall >= 720 ? collapsed_minimum
        : 1.0 - (720.0 * (1.0 - collapsed_minimum)) / (double)tall;
    const double short_minimum = short_height >= 720 ? collapsed_minimum
        : 1.0 - (720.0 * (1.0 - collapsed_minimum)) / (double)short_height;
    resize_workspace(m, tall);
    viewport(m, "collapsed", tall_minimum);
    resize_workspace(m, short_height);
    viewport(m, "collapsed", short_minimum);
    resize_workspace(m, tall);
    guint before = m->popups;
    overflow(m, GTK_WIDGET(m->window));
    /* Short localized labels at 10pt can legitimately fit an entire bar. */
    if (m->width == 680 && m->font >= 17 && m->popups == before)
        g_error("MATRIX expected at least one usable overflow menu at 680px");
    before = m->dialogs;
    guint inspectors_before = m->inspectors;
    guint plotters_before = m->plotters, replays_before = m->replays;
    guint modes_before = m->transfer_modes;
    guint updates_before = m->updates;
    guint semantic_before = m->w15_semantic, editors_before = m->w15_editors;
    guint invalid_before = m->w15_invalid, saved_before = m->w15_saved;
    guint rotation_before = m->w15_rotation, profiles_before = m->w15_profiles;
    guint previews_before = m->w15_previews;
    guint replace_before = m->w15_replace;
    matrix_workspace_dialogs(workspace, inspect_dialog, m);
    if (m->dialogs == before) g_error("MATRIX backend supplied no dialog combinations");
    g_assert_cmpuint(m->inspectors, ==, inspectors_before + 1);
    g_assert_cmpuint(m->plotters, ==, plotters_before + 1);
    g_assert_cmpuint(m->replays, ==, replays_before + 1);
    g_assert_cmpuint(m->transfer_modes, ==, modes_before + 3);
    /* Both production backends must enumerate updater states at every cell.
     * A missing fixture call must fail even when every captured tree fits. */
    g_assert_cmpuint(m->updates, >=, updates_before + 23);
    /* Missing backend wiring must fail independently of clipping results. */
    g_assert_cmpuint(m->w15_semantic, ==, semantic_before + 1);
    g_assert_cmpuint(m->w15_editors, ==, editors_before + 1);
    g_assert_cmpuint(m->w15_invalid, ==, invalid_before + 1);
    g_assert_cmpuint(m->w15_saved, ==, saved_before + 1);
    g_assert_cmpuint(m->w15_rotation, ==, rotation_before + 1);
    g_assert_cmpuint(m->w15_profiles, ==, profiles_before + 1);
    g_assert_cmpuint(m->w15_previews, ==, previews_before + 1);
    g_assert_cmpuint(m->w15_replace, ==, replace_before + 1);
}

static guint run_axes(const char *locale, const char *theme, int font, int width, const char *proof_dir)
{
    g_autofree char *font_name = g_strdup_printf("Sans %d", font);
    g_object_set(gtk_settings_get_default(), "gtk-font-name", font_name,
                 "gtk-application-prefer-dark-theme", !strcmp(theme, "dark"),
                 "gtk-enable-animations", FALSE, NULL);
    Matrix m = {.locale = locale, .theme = theme, .font = font, .proof_dir = proof_dir, .proof = proof_dir != NULL};
    gpointer workspace = matrix_workspace_new(locale, theme);
    m.window = matrix_workspace_window(workspace);
    m.terminal = matrix_workspace_terminal(workspace);
    g_assert_true(GTK_IS_WINDOW(m.window)); g_assert_true(GTK_IS_WIDGET(m.terminal));
    /* Calibrate CSD once using the allocated startup window, before issuing
     * any matrix resize. A pending size must never be treated as decoration. */
    GtkWidget *root = GTK_WIDGET(m.window);
    settle(root);
#ifdef __APPLE__
    m.max_height = macos_usable_height(m.window);
#endif
    int initial_width, initial_height;
    gtk_window_get_default_size(m.window, &initial_width, &initial_height);
    m.inset_width = MAX(0, initial_width - gtk_widget_get_width(root));
    m.inset_height = MAX(0, initial_height - gtk_widget_get_height(root));
    g_print("MATRIX_CSD %s %s %dpt default=%dx%d inner=%dx%d inset=%dx%d\n", locale, theme, font,
            initial_width, initial_height, gtk_widget_get_width(root), gtk_widget_get_height(root),
            m.inset_width, m.inset_height);
    const int widths[] = {680, 960, 1280};
    for (guint i = 0; i < G_N_ELEMENTS(widths); ++i) {
        if (width && width != widths[i]) continue;
        m.width = widths[i];
        workspace_case(&m, workspace);
        g_print("MATRIX_CASE %s %s %dpt width=%d\n", locale, theme, font, m.width);
    }
    matrix_workspace_free(workspace);
    return m.defects;
}

/* GTK names internal nodes by address in allocation warnings. Record the
 * live CSS ancestry while the widget exists so a CI failure is actionable. */
static GtkWidget *find_address(GtkWidget *root, const void *address)
{
    if (root == address) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_address(c, address); if (found) return found;
    }
    return NULL;
}

static void warning_path(const GLogField *fields, gsize n)
{
    if (!g_main_context_is_owner(g_main_context_default())) return;
    for (gsize i = 0; i < n; ++i) {
        if (strcmp(fields[i].key, "MESSAGE") || !fields[i].value) continue;
        void *address = NULL;
        if (sscanf(fields[i].value, "Trying to snapshot GtkGizmo %p", &address) != 1) continue;
        GListModel *windows = gtk_window_get_toplevels();
        for (guint j = 0; j < g_list_model_get_n_items(windows); ++j) {
            g_autoptr(GtkWidget) root = g_list_model_get_item(windows, j);
            GtkWidget *widget = find_address(root, address);
            if (!widget) continue;
            g_printerr("MATRIX_WARNING_WIDGET");
            for (; widget; widget = gtk_widget_get_parent(widget)) {
                g_printerr(" %s(%s)", G_OBJECT_TYPE_NAME(widget), gtk_widget_get_css_name(widget));
                if (GTK_IS_SCROLLBAR(widget))
                    g_printerr("[%s]", gtk_orientable_get_orientation(GTK_ORIENTABLE(widget)) ==
                               GTK_ORIENTATION_HORIZONTAL ? "horizontal" : "vertical");
                if (GTK_IS_SCROLLED_WINDOW(widget)) {
                    GtkWidget *child = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(widget));
                    if (child) g_printerr("[child=%s/%s]", G_OBJECT_TYPE_NAME(child), gtk_widget_get_name(child));
                }
            }
            g_printerr("\n");
            return;
        }
    }
}

static gint warnings;
static GLogWriterOutput collect_warnings(GLogLevelFlags level, const GLogField *fields, gsize n, gpointer user)
{
    if (level & G_LOG_LEVEL_WARNING) { g_atomic_int_inc(&warnings); warning_path(fields, n); }
    return g_log_writer_default(level, fields, n, user);
}

int main(int argc, char **argv)
{
    g_log_set_writer_func(collect_warnings, NULL, NULL);
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
    if (!gtk_init_check()) g_error("ui-adaptive-matrix requires a GUI display");
#ifdef __APPLE__
    macos_prepare_test_app();
#endif
    guint defects = 0;
    if (argc == 6 && !strcmp(argv[1], "--case")) {
        char *end;
        gint64 font = g_ascii_strtoll(argv[4], &end, 10);
        if (!*argv[4] || *end || font < 10 || font > 24) g_error("Expected font size 10..24");
        gint64 width = g_ascii_strtoll(argv[5], &end, 10);
        if (*end || (width != 680 && width != 960 && width != 1280)) g_error("Expected 680, 960 or 1280");
        if (strcmp(argv[3], "light") && strcmp(argv[3], "dark")) g_error("Expected light or dark");
        defects = run_axes(argv[2], argv[3], (int)font, (int)width, g_getenv("TIO_ADAPTIVE_PROOF_DIR"));
        return (defects || g_atomic_int_get(&warnings)) ? 1 : 0;
    }
    const char *themes[] = {"light", "dark"};
    if (argc == 2 && !strcmp(argv[1], "--proof")) {
        const char *directory = g_getenv("TIO_ADAPTIVE_PROOF_DIR");
        g_assert_nonnull(directory);
        const char *locales[] = {"en", "zh_CN"};
        const int fonts[] = {13, 20};
        for (guint l = 0; l < G_N_ELEMENTS(locales); ++l)
            for (guint f = 0; f < G_N_ELEMENTS(fonts); ++f)
                for (guint t = 0; t < G_N_ELEMENTS(themes); ++t)
                    defects += run_axes(locales[l], themes[t], fonts[f], 0, directory);
    } else {
        if (argc < 2) g_error("Usage: ui-adaptive-matrix-test en [po catalog stems ...]");
        const int fonts[] = {10, 13, 17, 22};
        for (int l = 1; l < argc; ++l)
            for (guint f = 0; f < G_N_ELEMENTS(fonts); ++f)
                for (guint t = 0; t < G_N_ELEMENTS(themes); ++t)
                    defects += run_axes(argv[l], themes[t], fonts[f], 0, g_getenv("TIO_ADAPTIVE_PROOF_DIR"));
    }
    g_print("MATRIX_RESULT defects=%u warnings=%d\n", defects, g_atomic_int_get(&warnings));
    return (defects || g_atomic_int_get(&warnings)) ? 1 : 0;
}
