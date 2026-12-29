/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_composer.h"
#include "payload.h"
#include "ui_wrap_layout.h"
#include "ui_adaptive_bar.h"
#include "ui_adaptive_controls.h"

typedef struct { guint mode, ending, crc; } Options;
typedef struct {
    GtkWidget *page;
    GtkEntry *entry;
    GtkDropDown *ending, *mode, *crc;
    GtkButton *send, *toggle;
    GtkCheckButton *legacy_hex;
    GtkSpinButton *interval, *limit;
    GtkLabel *preview, *counts;
    TioComposerBackend backend;
    TioPeriodic periodic;
    guint timer, cursor;
    guint timed_interval_ms, timed_count; /* last observed preset, not run state */
    gboolean updating, detached, preview_dirty;
    char *draft, *submitted, *validation_error, *send_error;
    Options submitted_options, draft_options;
    GHashTable *history_options;
    GPtrArray *signals; /* owned object refs: disconnect before releasing state */
    const char *preview_language;
    GBytes *payload, *snapshot;
    gsize remaining;
} Composer;
static Composer *get(GtkWidget *page)
{ return page ? g_object_get_data(G_OBJECT(page), "tio-composer") : NULL; }
static const char *tr(Composer *c, const char *id) { return c->backend.translate(id); }
static void update(Composer *c);
static void schedule(Composer *c, TioComposerReady ready);
static Options options(Composer *c)
{ return (Options){gtk_drop_down_get_selected(c->mode), gtk_drop_down_get_selected(c->ending), gtk_drop_down_get_selected(c->crc)}; }
static void sensitive(GtkWidget *widget, gboolean value)
{ if (gtk_widget_get_sensitive(widget) != value) gtk_widget_set_sensitive(widget, value); }
static void label(GtkLabel *widget, const char *value)
{ if (g_strcmp0(gtk_label_get_text(widget), value)) gtk_label_set_text(widget, value); }
static void diagnostic(Composer *c, const char *message)
{ if (c->backend.status) c->backend.status(message, c->backend.user); }
static void sync_timed(Composer *c)
{
    guint interval = c->backend.timed_interval_ms ? *c->backend.timed_interval_ms : c->timed_interval_ms;
    guint count = c->backend.timed_count ? *c->backend.timed_count : c->timed_count;
    if (interval < 100 || interval > 3600000) interval = 1000;
    if (count > 1000000) count = 0;
    c->updating = TRUE;
    /* Leave an in-progress edit alone unless the underlying config changed. */
    if (interval != c->timed_interval_ms) {
        c->timed_interval_ms = interval; gtk_spin_button_set_value(c->interval, interval);
    }
    if (count != c->timed_count) {
        c->timed_count = count; gtk_spin_button_set_value(c->limit, count);
    }
    c->updating = FALSE;
}
static void store_timed(Composer *c, GtkSpinButton *spin, guint value)
{
    if (c->detached || c->updating) return;
    guint *preset = spin == c->interval ? c->backend.timed_interval_ms : c->backend.timed_count;
    if (preset) *preset = value;
    if (spin == c->interval) c->timed_interval_ms = value;
    else c->timed_count = value;
}
static void timed_value(GtkSpinButton *spin, gpointer data)
{ store_timed(data, spin, (guint)gtk_spin_button_get_value_as_int(spin)); }
static void timed_edit(GtkEditable *editable, gpointer data)
{
    Composer *c = data;
    if (c->detached || c->updating) return;
    guint64 value;
    const char *text = gtk_editable_get_text(editable);
    gboolean interval = editable == GTK_EDITABLE(c->interval);
    /* Save valid typed values before focus-out, so Export sees live edits.
     * Empty/partial/out-of-range input keeps the last valid preset. */
    if (g_ascii_string_to_unsigned(text, 10, interval ? 100 : 0,
                                  interval ? 3600000 : 1000000, &value, NULL))
        store_timed(c, GTK_SPIN_BUTTON(editable), (guint)value);
}
static void clear_snapshot(Composer *c)
{
    g_clear_pointer(&c->snapshot, g_bytes_unref);
    g_clear_pointer(&c->submitted, g_free);
    c->remaining = 0;
}
static char *hex_preview(Composer *c, GBytes *bytes, guint bound)
{
    gsize length; const guint8 *data = g_bytes_get_data(bytes, &length);
    GString *text = g_string_new(NULL);
    for (gsize i = 0; i < MIN(length, bound); ++i)
        g_string_append_printf(text, "%s%02X", i ? " " : "", data[i]);
    if (length > bound) g_string_append(text, " …");
    g_string_append_printf(text, " (%zu %s)", length, tr(c, "bytes"));
    return g_string_free(text, FALSE);
}
static void preview(Composer *c)
{
    if (!c->preview_dirty) return;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(c->entry));
    Options o = options(c);
    g_autoptr(GError) error = NULL;
    g_autoptr(GByteArray) bytes = o.mode == 2 ? tio_payload_build_literal(text, o.ending, o.crc, &error)
        : tio_payload_build(text, o.mode == 1, o.ending, o.crc, &error);
    g_clear_pointer(&c->payload, g_bytes_unref);
    g_clear_pointer(&c->validation_error, g_free);
    if (bytes) {
        c->payload = g_byte_array_free_to_bytes(g_steal_pointer(&bytes));
        g_autofree char *short_hex = hex_preview(c, c->payload, 8);
        g_autofree char *full_hex = hex_preview(c, c->payload, 256);
        g_autofree char *caption = g_strdup_printf("%s: %s", tr(c, "Preview"), short_hex);
        label(c->preview, caption);
        gtk_widget_set_tooltip_text(GTK_WIDGET(c->preview), full_hex);
    } else {
        c->validation_error = g_strdup(tr(c, o.mode == 1 ? "Invalid HEX" : "Invalid payload"));
        label(c->preview, c->validation_error);
        gtk_widget_set_tooltip_text(GTK_WIDGET(c->preview), error ? error->message : c->validation_error);
    }
    c->preview_dirty = FALSE;
}
static void update(Composer *c)
{
    if (c->detached || c->updating) return;
    sync_timed(c);
    TioComposerReady ready = c->backend.probe(c->backend.user);
    if ((ready == TIO_COMPOSER_DISCONNECTED || ready == TIO_COMPOSER_FAILED) && tio_periodic_active(&c->periodic)) {
        c->periodic.failed |= c->periodic.pending || ready == TIO_COMPOSER_FAILED;
        tio_periodic_abort(&c->periodic); clear_snapshot(c);
    }
    gboolean active = tio_periodic_active(&c->periodic);
    const char *language = tr(c, "Preview");
    if (c->preview_language != language) { c->preview_dirty = TRUE; c->preview_language = language; }
    preview(c);
    gboolean valid = c->payload && g_bytes_get_size(c->payload);
    sensitive(GTK_WIDGET(c->send), ready == TIO_COMPOSER_READY && !active && valid);
    sensitive(GTK_WIDGET(c->toggle), active || (ready == TIO_COMPOSER_READY && valid));
    const char *title = tr(c, active ? "Stop" : "Auto");
    if (g_strcmp0(gtk_button_get_label(c->toggle), title)) gtk_button_set_label(c->toggle, title);
    GtkWidget *locked[] = {GTK_WIDGET(c->entry), GTK_WIDGET(c->ending), GTK_WIDGET(c->mode), GTK_WIDGET(c->crc), GTK_WIDGET(c->interval), GTK_WIDGET(c->limit)};
    for (guint i = 0; i < G_N_ELEMENTS(locked); ++i) sensitive(locked[i], !active);
    g_autofree char *count = g_strdup_printf("#%u%s", c->periodic.completed,
        c->periodic.failed ? tr(c, " — Send failed") : "");
    label(c->counts, count);
    schedule(c, ready);
}
void tio_composer_complete(GtkWidget *page, guint64 token, gboolean ok)
{
    Composer *c = get(page);
    if (!c || c->detached || !c->periodic.pending || c->periodic.token != token) return;
    tio_periodic_complete(&c->periodic, token, ok, g_get_monotonic_time());
    c->remaining = 0;
    if (ok && c->submitted) {
        g_hash_table_replace(c->history_options, g_strdup(c->submitted), g_memdup2(&c->submitted_options, sizeof(Options)));
        if (c->backend.history) c->backend.history(c->submitted, c->backend.user);
        if (c->backend.history_items) {
            GPtrArray *items = c->backend.history_items(c->backend.user);
            GHashTableIter iter; gpointer key;
            g_hash_table_iter_init(&iter, c->history_options);
            while (g_hash_table_iter_next(&iter, &key, NULL)) {
                gboolean found = FALSE;
                for (guint i = 0; items && i < items->len; ++i)
                    if (!g_strcmp0(key, g_ptr_array_index(items, i))) { found = TRUE; break; }
                if (!found) g_hash_table_iter_remove(&iter);
            }
        }
    }
    if (ok && c->backend.clear_on_send && !c->periodic.running && c->submitted &&
        !g_strcmp0(c->submitted, gtk_editable_get_text(GTK_EDITABLE(c->entry)))) {
        /* Options matter too: a programmatic draft replacement must survive. */
        Options current = options(c), sent = c->submitted_options;
        if (current.mode == sent.mode && current.ending == sent.ending && current.crc == sent.crc)
            gtk_editable_set_text(GTK_EDITABLE(c->entry), "");
    }
    if (!c->periodic.running) clear_snapshot(c);
    update(c);
}
static void submit(Composer *c)
{
    guint64 token = tio_periodic_submit(&c->periodic);
    c->remaining = g_bytes_get_size(c->snapshot);
    /* A backend may complete synchronously; keep its argument alive. */
    g_autoptr(GBytes) bytes = g_bytes_ref(c->snapshot);
    g_autoptr(GError) error = NULL;
    if (!c->backend.send(bytes, token, c->backend.user, &error)) {
        g_free(c->send_error); c->send_error = g_strdup(error ? error->message : tr(c, "Send failed"));
        gtk_widget_set_tooltip_text(GTK_WIDGET(c->counts), c->send_error);
        diagnostic(c, c->send_error);
        tio_composer_complete(c->page, token, FALSE);
    }
}
static gboolean tick(gpointer data)
{
    Composer *c = data; c->timer = 0;
    if (c->detached) return G_SOURCE_REMOVE;
    TioComposerReady ready = c->backend.probe(c->backend.user);
    if (ready == TIO_COMPOSER_READY && tio_periodic_due(&c->periodic, g_get_monotonic_time())) submit(c);
    update(c);
    return G_SOURCE_REMOVE;
}
static void schedule(Composer *c, TioComposerReady ready)
{
    if (c->detached || !c->periodic.running || c->periodic.pending || ready != TIO_COMPOSER_READY) {
        g_clear_handle_id(&c->timer, g_source_remove); return;
    }
    /* Busy transports resume through the application's state-change refresh.
     * No periodic polling source exists while idle or awaiting completion. */
    if (!c->timer) {
        gint64 delay = MAX((gint64)1, (c->periodic.due_us - g_get_monotonic_time() + 999) / 1000);
        c->timer = g_timeout_add((guint)MIN(delay, 3600000), tick, c);
    }
}
void tio_composer_tx(GtkWidget *page, gsize length)
{
    Composer *c = get(page);
    if (!c || c->detached || !c->periodic.pending) return;
    if (length > c->remaining) { tio_composer_complete(page, c->periodic.token, FALSE); return; }
    c->remaining -= length;
    if (!c->remaining) tio_composer_complete(page, c->periodic.token, TRUE);
}
static gboolean prepare(Composer *c)
{
    if (c->detached || tio_periodic_active(&c->periodic)) return FALSE;
    sync_timed(c);
    preview(c);
    if (!c->payload || !g_bytes_get_size(c->payload)) {
        diagnostic(c, c->validation_error ? c->validation_error : tr(c, "Invalid payload")); return FALSE;
    }
    if (c->backend.probe(c->backend.user) != TIO_COMPOSER_READY) {
        diagnostic(c, tr(c, "Stop the current send before starting another")); return FALSE;
    }
    clear_snapshot(c); c->snapshot = g_bytes_ref(c->payload);
    c->submitted = g_strdup(gtk_editable_get_text(GTK_EDITABLE(c->entry)));
    c->submitted_options = options(c); c->cursor = 0;
    g_clear_pointer(&c->send_error, g_free);
    gtk_widget_set_tooltip_text(GTK_WIDGET(c->counts), NULL);
    return TRUE;
}
void tio_composer_send(GtkWidget *page)
{
    Composer *c = get(page);
    if (!c || !prepare(c)) return;
    c->periodic.completed = 0; c->periodic.failed = FALSE;
    submit(c); update(c);
}
static void clicked(GtkWidget *widget, gpointer data)
{ (void)widget; Composer *c = data; tio_composer_send(c->page); }
static void toggle(GtkButton *button, gpointer data)
{
    (void)button; Composer *c = data;
    if (c->detached) return;
    if (tio_periodic_active(&c->periodic)) { tio_composer_stop(c->page); return; }
    if (!prepare(c)) return;
    gtk_spin_button_update(c->interval); gtk_spin_button_update(c->limit);
    tio_periodic_start(&c->periodic, gtk_spin_button_get_value_as_int(c->interval),
        gtk_spin_button_get_value_as_int(c->limit), g_get_monotonic_time());
    submit(c); update(c);
}
void tio_composer_stop(GtkWidget *page)
{
    Composer *c = get(page); if (!c || c->detached) return;
    tio_periodic_stop(&c->periodic);
    if (!c->periodic.pending) clear_snapshot(c);
    update(c);
}
void tio_composer_disconnected(GtkWidget *page)
{
    Composer *c = get(page); if (!c || c->detached) return;
    c->periodic.failed |= c->periodic.pending;
    tio_periodic_abort(&c->periodic); clear_snapshot(c); update(c);
}
gboolean tio_composer_active(GtkWidget *page)
{ Composer *c = get(page); return c && !c->detached && tio_periodic_active(&c->periodic); }
void tio_composer_refresh(GtkWidget *page) { Composer *c = get(page); if (c) update(c); }
static void sync_hex(Composer *c)
{
    if (c->legacy_hex) gtk_check_button_set_active(c->legacy_hex, gtk_drop_down_get_selected(c->mode) == 1);
}
void tio_composer_load(GtkWidget *page, const char *payload, guint mode, guint ending, guint crc)
{
    Composer *c = get(page);
    if (!c || c->detached || !payload || mode > 2 || ending > 3 || crc > 5) return;
    /* A load never stops automation or replaces a pending transport snapshot. */
    if (tio_periodic_active(&c->periodic)) return;
    c->updating = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(c->entry), payload);
    gtk_drop_down_set_selected(c->mode, mode); gtk_drop_down_set_selected(c->ending, ending);
    gtk_drop_down_set_selected(c->crc, crc); sync_hex(c);
    c->updating = FALSE; c->cursor = 0; c->preview_dirty = TRUE; update(c);
}
static void changed(GtkEditable *entry, gpointer data)
{
    (void)entry; Composer *c = data; if (c->detached) return;
    c->preview_dirty = TRUE; if (!c->updating) c->cursor = 0; update(c);
}
static void option(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)object; (void)spec; Composer *c = data; if (c->detached) return;
    c->preview_dirty = TRUE;
    if (!c->updating) { c->updating = TRUE; sync_hex(c); c->updating = FALSE; }
    update(c);
}
static gboolean history_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data)
{
    (void)controller; (void)code; Composer *c = data;
    if (c->detached || (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_SHIFT_MASK)) ||
        (key != GDK_KEY_Up && key != GDK_KEY_Down) || tio_periodic_active(&c->periodic) || !c->backend.history_items) return FALSE;
    GPtrArray *items = c->backend.history_items(c->backend.user);
    guint size = items ? items->len : 0;
    /* Shared history can be cleared or trimmed by another page mid-navigation. */
    if (!size && !c->cursor) return TRUE;
    guint cursor = CLAMP((gint)MIN(c->cursor, size) + (key == GDK_KEY_Up ? 1 : -1), 0, (gint)size);
    if (cursor == c->cursor) return TRUE;
    if (!c->cursor) {
        g_free(c->draft); c->draft = g_strdup(gtk_editable_get_text(GTK_EDITABLE(c->entry)));
        c->draft_options = options(c);
    }
    const char *text = cursor ? g_ptr_array_index(items, size - cursor) : c->draft;
    Options *stored = cursor ? g_hash_table_lookup(c->history_options, text) : &c->draft_options;
    Options fallback = {c->backend.initial_mode, gtk_drop_down_get_selected(c->ending), 0};
    if (!stored) stored = &fallback;
    tio_composer_load(c->page, text ? text : "", stored->mode, stored->ending, stored->crc);
    gtk_editable_set_position(GTK_EDITABLE(c->entry), -1);
    c->cursor = cursor; return TRUE;
}
static void connect_signal(Composer *c, gpointer object, const char *name, GCallback callback)
{
    g_ptr_array_add(c->signals, g_object_ref(object));
    g_signal_connect(object, name, callback, c);
}
void tio_composer_shutdown(GtkWidget *page)
{
    Composer *c = get(page); if (!c || c->detached) return;
    c->detached = TRUE; tio_periodic_abort(&c->periodic);
    g_clear_handle_id(&c->timer, g_source_remove);
    for (guint i = 0; i < c->signals->len; ++i) g_signal_handlers_disconnect_by_data(g_ptr_array_index(c->signals, i), c);
    clear_snapshot(c);
}
static void free_composer(gpointer data)
{
    Composer *c = data;
    /* Do not resolve page object data from its destroy notifier. */
    g_clear_handle_id(&c->timer, g_source_remove);
    for (guint i = 0; i < c->signals->len; ++i) g_signal_handlers_disconnect_by_data(g_ptr_array_index(c->signals, i), c);
    g_ptr_array_unref(c->signals);
    g_clear_pointer(&c->payload, g_bytes_unref); clear_snapshot(c);
    g_hash_table_unref(c->history_options);
    g_free(c->validation_error); g_free(c->send_error); g_free(c->draft); g_free(c);
}
static GtkDropDown *choice(Composer *c, GtkWidget *box, GtkSizeGroup *labels, GtkSizeGroup *controls,
                           const char *caption, const char *const *ids)
{
    guint n = 0; while (ids[n]) ++n;
    char **names = g_new0(char *, n + 1);
    for (guint i = 0; i < n; ++i) names[i] = g_strdup(tr(c, ids[i]));
    GtkDropDown *control = GTK_DROP_DOWN(gtk_drop_down_new_from_strings((const char *const *)names));
    for (guint i = 0; i < n; ++i) {
        g_autofree char *key = g_strdup_printf("i18n-choice-%u", i);
        g_object_set_data(G_OBJECT(control), key, (gpointer)ids[i]);
    }
    g_strfreev(names);
    tio_adaptive_dropdown_configure(control, FALSE);
    gtk_widget_set_hexpand(GTK_WIDGET(control), TRUE);
    if (controls) gtk_size_group_add_widget(controls, GTK_WIDGET(control));
    GtkWidget *caption_widget = caption ? gtk_label_new(tr(c, caption)) : NULL;
    if (caption_widget) {
        gtk_label_set_xalign(GTK_LABEL(caption_widget), 0);
        g_object_set_data(G_OBJECT(caption_widget), "i18n-label", (gpointer)caption);
        if (labels) gtk_size_group_add_widget(labels, caption_widget);
    }
    tio_ui_control_pair(box, caption_widget, GTK_WIDGET(control));
    return control;
}
static GtkSpinButton *number(Composer *c, GtkWidget *box, GtkSizeGroup *labels, GtkSizeGroup *controls,
                             const char *id, guint min, guint max, guint initial, int width)
{
    GtkWidget *caption = gtk_label_new(tr(c, id));
    gtk_label_set_xalign(GTK_LABEL(caption), 0);
    g_object_set_data(G_OBJECT(caption), "i18n-label", (gpointer)id);
    if (labels) gtk_size_group_add_widget(labels, caption);
    GtkWidget *spin = gtk_spin_button_new_with_range(min, max, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), initial);
    gtk_editable_set_width_chars(GTK_EDITABLE(spin), width);
    gtk_editable_set_max_width_chars(GTK_EDITABLE(spin), width);
    gtk_widget_set_hexpand(spin, TRUE);
    if (controls) gtk_size_group_add_widget(controls, spin);
    tio_ui_control_pair(box, caption, spin);
    return GTK_SPIN_BUTTON(spin);
}
void tio_composer_attach(GtkWidget *page, GtkWidget *parent, GtkEntry *entry,
                         GtkDropDown *ending, GtkButton *send, const TioComposerBackend *backend)
{
    /* Some existing unit fixtures deliberately omit a workspace/page. */
    if (!page || !parent || !entry || !ending || !send) return;
    g_return_if_fail(!get(page) && backend && backend->translate && backend->probe && backend->send);
    Composer *c = g_new0(Composer, 1);
    c->signals = g_ptr_array_new_with_free_func(g_object_unref);
    c->history_options = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    c->page = page; c->entry = entry; c->ending = ending; c->send = send; c->backend = *backend;
    c->timed_interval_ms = 1000;
    GtkWidget *timed = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *hex = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    g_autoptr(GtkSizeGroup) timed_labels = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    g_autoptr(GtkSizeGroup) timed_controls = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    g_autoptr(GtkSizeGroup) hex_labels = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    g_autoptr(GtkSizeGroup) hex_controls = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
    const char *modes[] = {"ASCII (escapes)", "HEX", "ASCII", NULL};
    const char *crcs[] = {"None", "CRC-8", "CRC-16/MODBUS", "CRC-32", "Sum8", "XOR", NULL};
    c->mode = choice(c, hex, hex_labels, hex_controls, "Mode", modes);
    c->crc = choice(c, hex, hex_labels, hex_controls, "CRC", crcs);
    c->interval = number(c, timed, timed_labels, timed_controls, "ms", 100, 3600000, 1000, 7);
    c->limit = number(c, timed, timed_labels, timed_controls, "Count", 0, 1000000, 0, 7);
    gtk_widget_set_tooltip_text(GTK_WIDGET(c->limit), tr(c, "Count (0 = unlimited)"));
    c->toggle = GTK_BUTTON(gtk_button_new_with_label(tr(c, "Auto")));
    gtk_box_append(GTK_BOX(timed), GTK_WIDGET(c->toggle));
    c->counts = GTK_LABEL(gtk_label_new("#0"));
    gtk_widget_add_css_class(GTK_WIDGET(c->counts), "dim-label");
    g_object_set_data(G_OBJECT(c->counts), "user-content", GINT_TO_POINTER(TRUE));
    gtk_box_append(GTK_BOX(timed), GTK_WIDGET(c->counts));
    c->preview = GTK_LABEL(gtk_label_new("")); gtk_label_set_xalign(c->preview, 0);
    gtk_label_set_selectable(c->preview, TRUE);
    g_object_set_data(G_OBJECT(c->preview), "user-content", GINT_TO_POINTER(TRUE));
    tio_ui_wrap_label(c->preview, 32);
    GtkWidget *preview_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(preview_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(preview_scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(preview_scroll), 120);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(preview_scroll), GTK_WIDGET(c->preview));
    gtk_box_append(GTK_BOX(hex), preview_scroll);
    /* Workspace registration survives adaptive overflow reparenting. Only the
     * legacy ad hoc GtkBox fixture uses the entry's original direct parent. */
    GtkWidget *bar = g_object_get_data(G_OBJECT(parent), "tio-send-bar");
    gboolean adaptive = bar && !GTK_IS_BOX(bar);
    if (!bar) bar = gtk_widget_get_parent(GTK_WIDGET(entry));
    if (!adaptive && !GTK_IS_BOX(bar)) bar = parent;
    GtkWidget *bodies[] = {timed, hex};
    const char *hints[] = {"Timed auto-send", "HEX payload and checksum"};
    const char *ids[] = {"Timed", "HEX"}, *classes[] = {"tio-timed", "tio-hex-options"};
    for (guint i = 0; i < G_N_ELEMENTS(bodies); ++i) {
        GtkWidget *trigger = gtk_menu_button_new(), *pop = gtk_popover_new();
        gtk_menu_button_set_label(GTK_MENU_BUTTON(trigger), tr(c, ids[i]));
        g_object_set_data(G_OBJECT(trigger), "i18n-label", (gpointer)ids[i]);
        gtk_widget_set_tooltip_text(trigger, tr(c, hints[i]));
        g_object_set_data(G_OBJECT(trigger), "i18n-tooltip", (gpointer)hints[i]);
        gtk_widget_add_css_class(trigger, classes[i]);
        gtk_widget_set_margin_start(bodies[i], 6); gtk_widget_set_margin_end(bodies[i], 6);
        gtk_widget_set_margin_top(bodies[i], 6); gtk_widget_set_margin_bottom(bodies[i], 6);
        gtk_popover_set_child(GTK_POPOVER(pop), bodies[i]);
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(trigger), pop);
        if (adaptive) tio_adaptive_bar_append(bar, trigger, 20);
        else gtk_box_append(GTK_BOX(bar), trigger);
    }
    /* All fields exist before any change notification may call update(). */
    gtk_drop_down_set_selected(c->mode, MIN(backend->initial_mode, 2));
    g_object_set_data_full(G_OBJECT(page), "tio-composer", c, free_composer);
    connect_signal(c, entry, "changed", G_CALLBACK(changed));
    connect_signal(c, ending, "notify::selected", G_CALLBACK(option));
    connect_signal(c, c->mode, "notify::selected", G_CALLBACK(option));
    connect_signal(c, c->crc, "notify::selected", G_CALLBACK(option));
    connect_signal(c, entry, "activate", G_CALLBACK(clicked));
    connect_signal(c, send, "clicked", G_CALLBACK(clicked));
    connect_signal(c, c->toggle, "clicked", G_CALLBACK(toggle));
    connect_signal(c, c->interval, "value-changed", G_CALLBACK(timed_value));
    connect_signal(c, c->limit, "value-changed", G_CALLBACK(timed_value));
    connect_signal(c, c->interval, "changed", G_CALLBACK(timed_edit));
    connect_signal(c, c->limit, "changed", G_CALLBACK(timed_edit));
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    connect_signal(c, keys, "key-pressed", G_CALLBACK(history_key));
    gtk_widget_add_controller(GTK_WIDGET(entry), keys);
    c->preview_dirty = TRUE; update(c);
    GtkWidget *commands = g_object_get_data(G_OBJECT(bar), "tio-commands-toggle");
    if (commands && !gtk_widget_get_parent(commands)) {
        if (adaptive) tio_adaptive_bar_append(bar, commands, 5);
        else gtk_box_append(GTK_BOX(bar), commands);
        g_object_set_data(G_OBJECT(bar), "tio-pending-commands-toggle", NULL);
    }
}
void tio_composer_history_load(GtkWidget *page, const char *text)
{
    Composer *c = get(page); if (!c || !text || c->detached) return;
    Options *stored = g_hash_table_lookup(c->history_options, text);
    Options o = stored ? *stored : (Options){c->backend.initial_mode, gtk_drop_down_get_selected(c->ending), 0};
    tio_composer_load(page, text, o.mode, o.ending, o.crc);
}
static void legacy_hex_changed(GtkCheckButton *button, gpointer data)
{
    Composer *c = data; if (c->detached || c->updating) return;
    if (!tio_periodic_active(&c->periodic))
        gtk_drop_down_set_selected(c->mode, gtk_check_button_get_active(button) ? 1 : c->backend.initial_mode);
    c->updating = TRUE; sync_hex(c); c->updating = FALSE;
}
void tio_composer_bind_hex(GtkWidget *page, GtkCheckButton *hex)
{
    Composer *c = get(page); if (!c || c->detached || !hex || c->legacy_hex) return;
    c->legacy_hex = hex;
    if (gtk_check_button_get_active(hex)) gtk_drop_down_set_selected(c->mode, 1);
    sync_hex(c); connect_signal(c, hex, "toggled", G_CALLBACK(legacy_hex_changed));
}
