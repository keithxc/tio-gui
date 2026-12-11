/* SPDX-License-Identifier: GPL-3.0-only */
#include "macos_window.h"
#ifdef __APPLE__
#include <gdk/macos/gdkmacos.h>
#include <objc/message.h>
#include <objc/runtime.h>

/* AppKit constants, spelled out so this file stays plain C. */
enum { NS_FULL_SIZE_CONTENT_VIEW = 1 << 15, NS_WINDOW_TITLE_HIDDEN = 1 };

static void cairo_font_metrics(GtkWidget *widget)
{
    GskRenderer *renderer = gtk_native_get_renderer(GTK_NATIVE(widget));
    if (!renderer || !GSK_IS_CAIRO_RENDERER(renderer)) return;
    GtkSettings *settings = gtk_widget_get_settings(widget);
    /* GTK 4.16 added this setting; keep the native console compatible with
     * 4.12. Automatic CoreText positioning can crop glyph caps in the macOS
     * Cairo surface at 1x. Manual rendering honors GTK's existing hinted
     * metrics without replacing the user's font or writing OS preferences. */
    GParamSpec *property = g_object_class_find_property(G_OBJECT_GET_CLASS(settings), "gtk-font-rendering");
    if (!property || !G_IS_PARAM_SPEC_ENUM(property)) return;
    GEnumClass *values = g_type_class_ref(G_PARAM_SPEC_VALUE_TYPE(property));
    GEnumValue *automatic = g_enum_get_value_by_nick(values, "automatic");
    GEnumValue *manual = g_enum_get_value_by_nick(values, "manual");
    int current = -1;
    g_object_get(settings, "gtk-font-rendering", &current, NULL);
    if (automatic && manual && current == automatic->value)
        g_object_set(settings, "gtk-font-rendering", manual->value, NULL);
    g_type_class_unref(values);
}

static void unify_titlebar(GtkWidget *widget)
{
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    if (!GDK_IS_MACOS_SURFACE(surface)) return;
    cairo_font_metrics(widget);
    id window = (id)gdk_macos_surface_get_native_window(GDK_MACOS_SURFACE(surface));
    if (!window) return;
    unsigned long mask = ((unsigned long (*)(id, SEL))objc_msgSend)(window, sel_registerName("styleMask"));
    if (!(mask & NS_FULL_SIZE_CONTENT_VIEW))
        ((void (*)(id, SEL, unsigned long))objc_msgSend)(window, sel_registerName("setStyleMask:"), mask | NS_FULL_SIZE_CONTENT_VIEW);
    ((void (*)(id, SEL, BOOL))objc_msgSend)(window, sel_registerName("setTitlebarAppearsTransparent:"), YES);
    ((void (*)(id, SEL, long))objc_msgSend)(window, sel_registerName("setTitleVisibility:"), NS_WINDOW_TITLE_HIDDEN);
}
static void surface_mapped(GtkWidget *widget, gpointer data) { (void)data; unify_titlebar(widget); }
static void fullscreen_changed(GObject *object, GParamSpec *pspec, gpointer data) { (void)pspec; (void)data; unify_titlebar(GTK_WIDGET(object)); }
#endif

gboolean tio_macos_unified_titlebar(GtkWindow *window)
{
#ifdef __APPLE__
    if (!g_object_get_data(G_OBJECT(window), "tio-unified-titlebar-bound")) {
        g_signal_connect_after(window, "realize", G_CALLBACK(surface_mapped), NULL);
        g_signal_connect_after(window, "map", G_CALLBACK(surface_mapped), NULL);
        g_signal_connect(window, "notify::fullscreened", G_CALLBACK(fullscreen_changed), NULL);
        g_object_set_data(G_OBJECT(window), "tio-unified-titlebar-bound", GINT_TO_POINTER(1));
    }
    if (gtk_widget_get_realized(GTK_WIDGET(window))) unify_titlebar(GTK_WIDGET(window));
    return TRUE;
#else
    (void)window; return FALSE;
#endif
}
