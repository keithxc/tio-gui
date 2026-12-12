/* SPDX-License-Identifier: GPL-3.0-only */

#include "highlighter.h"
#include "text_line.h"
#include "highlight_rules.h"

#define TIO_HIGHLIGHT_MAX_LINES 10000
/* Also bound long-line histories (at most 8 MiB of UTF-8 text). */
#define TIO_HIGHLIGHT_MAX_CHARS (2 * 1024 * 1024)
#define TIO_HIGHLIGHT_MAX_LINE_BYTES 16384
#define TIO_HIGHLIGHT_MAX_MATCHES_PER_RULE 512

typedef struct {
  const char *name;
  const char *pattern;
  const char *foreground;
  gboolean bold;
} HighlightRule;

/* These are deliberately small, bounded semantic rules rather than copied
   editor syntax. They cover the useful classes exposed by terminal tools such
   as WindTerm while remaining predictable for an untrusted serial stream. */
static const HighlightRule rules[] = {
    {"punctuation", "[][(){}]", "#8b867d", FALSE},
    {"bracketed", "\\[[^]\\r\\n]{1,64}\\]", "#d0aef5", FALSE},
    {"option", "(?<![[:alnum:]_])--?[[:alpha:]][[:alnum:]_-]*", "#d0aef5",
     FALSE},
    {"path",
     "(?<![[:alnum:]_])(?:[A-Za-z]:[\\\\/]|/)(?:[^[:space:]<>:|?*]+[\\\\/]?)+",
     "#9ad4ee", FALSE},
    {"url", "\\b(?:https?|ftps?|file)://[^[:space:]<>\\\"]+", "#5ec2e6", FALSE},
    {"email", "\\b[[:alnum:]._%+-]+@[[:alnum:].-]+\\.[[:alpha:]]{2,}\\b",
     "#5ec2e6", FALSE},
    {"ipv4", "\\b(?:[0-9]{1,3}\\.){3}[0-9]{1,3}(?::[0-9]{1,5})?\\b", "#7ccbf0",
     FALSE},
    {"ipv6",
     "(?<![[:xdigit:]:])(?:[[:xdigit:]]{1,4}:){2,7}[[:xdigit:]]{0,4}(?![[:"
     "xdigit:]:])",
     "#7ccbf0", FALSE},
    {"datetime",
     "\\b(?:[0-9]{4}[-/][0-9]{1,2}[-/][0-9]{1,2}(?:[T "
     "]|\\s+))?[0-9]{1,2}:[0-9]{2}(?::[0-9]{2}(?:[.,][0-9]+)?)?(?:Z|[+-][0-9]{"
     "2}:?[0-9]{2})?\\b",
     "#f2a057", FALSE},
    {"duration",
     "\\b[0-9]+(?:\\.[0-9]+)?\\s*(?:ns|us|µs|ms|sec(?:ond)?s?|min(?:ute)?s?|"
     "hours?|days?)\\b",
     "#f2a057", FALSE},
    {"key", "\\b[[:alpha:]_][[:alnum:]_.-]*(?=\\s*[:=])", "#7ee09b", FALSE},
    {"hex", "\\b(?:0[xX][[:xdigit:]]+|[[:xdigit:]]{4,8}[hH])\\b", "#f2c552",
     FALSE},
    {"source-location",
     "\\b[[:alnum:]_.+-]+\\.(?:c|cc|cpp|cxx|h|hh|hpp):[0-9]+\\b", "#6adad8",
     FALSE},
    {"number",
     "(?<![[:alnum:]_.])[-+]?[0-9]+(?:\\.[0-9]+)?(?:[eE][-+]?[0-9]+)?(?![[:"
     "alnum:]_.])",
     "#f2c552", FALSE},
    {"literal", "\\b(?:true|false|null|none|nil|yes|no|on|off)\\b", "#d0aef5",
     TRUE},
    {"info", "\\b(?:INFO|NOTICE|DEBUG|TRACE)\\b", "#95bcc6", TRUE},
    {"success", "\\b(?:PASS(?:ED)?|OK|SUCCESS|READY|DONE)\\b", "#9fc69a", TRUE},
    {"warning", "\\b(?:WARN(?:ING)?|TIMEOUT|RETRY|DEPRECATED)\\b", "#ddb66c",
     TRUE},
    {"error",
     "\\b(?:ERROR|FAULT|FAIL(?:ED|URE)?|FATAL|PANIC|CRITICAL|ASSERT(?:ION)?)\\b",
     "#ef8d7c", TRUE},
};

typedef struct {
  GRegex *regex;
  GtkTextTag *tag;
  gboolean detached, ere;
  gchar *swatch;
} CompiledRule;

struct _TioHighlighter {
  GtkTextBuffer *buffer;
  GArray *compiled;
  GByteArray *line;
  TioTextLine editing;
  gint partial_chars;
  gchar *rendered;
  guint builtin_count;
  gulong removed_handler;
  GSource *pending;
  gint64 last_render;
  gchar *rule_text;
  GPtrArray *mirrors;
  TioHighlighter *source;
  guint reapply, reapply_line, reapply_tail;
  gboolean reapply_wrapped, reapply_again;
  guint reapply_last, overlay_tail;
  gboolean overlay_viewport;
  GtkTextView *overlay_view;
  gboolean dark;
};

static void tag_removed(GtkTextTagTable *table, GtkTextTag *tag, gpointer data) {
  (void)table;
  TioHighlighter *h = data;
  for (guint i = 0; i < h->compiled->len; ++i) {
    CompiledRule *rule = &g_array_index(h->compiled, CompiledRule, i);
    if (rule->tag == tag) rule->detached = TRUE;
  }
}

static GtkTextTag *create_tag(TioHighlighter *h, const char *name,
                              const char *color, gboolean bold) {
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table(h->buffer);
  GtkTextTag *tag = gtk_text_buffer_create_tag(h->buffer,
      gtk_text_tag_table_lookup(table, name) ? NULL : name,
      "foreground", color, "weight", bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL, NULL);
  return tag ? g_object_ref(tag) : NULL;
}

static void discard_rule(TioHighlighter *h, CompiledRule *rule) {
  if (!rule->detached)
    gtk_text_tag_table_remove(gtk_text_buffer_get_tag_table(h->buffer), rule->tag);
  g_object_unref(rule->tag);
  g_regex_unref(rule->regex);
  g_free(rule->swatch);
}

static void trim_scrollback(TioHighlighter *highlighter) {
  gint lines = gtk_text_buffer_get_line_count(highlighter->buffer);
  gint chars = gtk_text_buffer_get_char_count(highlighter->buffer);
  if (lines <= TIO_HIGHLIGHT_MAX_LINES && chars <= TIO_HIGHLIGHT_MAX_CHARS)
    return;
  GtkTextIter start, keep;
  gtk_text_buffer_get_start_iter(highlighter->buffer, &start);
  gtk_text_buffer_get_iter_at_line(highlighter->buffer, &keep,
                                   MAX(0, lines - TIO_HIGHLIGHT_MAX_LINES));
  if (chars - gtk_text_iter_get_offset(&keep) > TIO_HIGHLIGHT_MAX_CHARS) {
    gtk_text_buffer_get_iter_at_offset(highlighter->buffer, &keep,
                                       chars - TIO_HIGHLIGHT_MAX_CHARS);
    /* Retain whole lines, including the editable partial tail. */
    if (!gtk_text_iter_starts_line(&keep)) gtk_text_iter_forward_line(&keep);
  }
  /* Delete plain text: deleting thousands of tag toggles is much more costly. */
  gtk_text_buffer_remove_all_tags(highlighter->buffer, &start, &keep);
  gtk_text_buffer_delete(highlighter->buffer, &start, &keep);
}

/* PCRE's ordinary matcher chooses the first alternative. ERE highlighting
 * instead asks the DFA matcher for every alternative at the earliest start;
 * match 0 is the longest. Repeat explicitly because DFA GMatchInfo cannot be
 * advanced with g_match_info_next(). Work and zero-length progress are bounded. */
static void apply_ere_rule(TioHighlighter *h, CompiledRule *rule, gint line_start,
                           const char *text)
{
  gssize length = (gssize)strlen(text);
  gint position = 0, previous_byte = 0, previous_char = 0;
  for (guint count = 0; count < TIO_HIGHLIGHT_MAX_MATCHES_PER_RULE; ++count) {
    g_autoptr(GMatchInfo) match = NULL;
    if (!g_regex_match_all_full(rule->regex, text, length, position, 0, &match, NULL)) break;
    gint start, end;
    if (!g_match_info_fetch_pos(match, 0, &start, &end) || start < position || end < start || end > length) break;
    if (end > start) {
      gint first = previous_char + (gint)g_utf8_strlen(text + previous_byte, start - previous_byte);
      gint last = first + (gint)g_utf8_strlen(text + start, end - start);
      GtkTextIter a, b;
      gtk_text_buffer_get_iter_at_offset(h->buffer, &a, line_start + first);
      gtk_text_buffer_get_iter_at_offset(h->buffer, &b, line_start + last);
      gtk_text_buffer_apply_tag(h->buffer, rule->tag, &a, &b);
      previous_byte = end; previous_char = last;
      position = end;
    } else {
      if (end == length) break;
      position = (gint)(g_utf8_next_char(text + end) - text);
    }
  }
}

static void apply_rules(TioHighlighter *highlighter, gint line_start,
                        const char *text) {
  for (guint rule_index = 0; rule_index < highlighter->compiled->len;
       ++rule_index) {
    CompiledRule *rule =
        &g_array_index(highlighter->compiled, CompiledRule, rule_index);
    if (rule->detached) continue;
    if (rule->ere) { apply_ere_rule(highlighter, rule, line_start, text); continue; }
    g_autoptr(GMatchInfo) match = NULL;
    g_regex_match(rule->regex, text, 0, &match);
    guint matches = 0;
    gint previous_byte = 0, previous_char = 0;
    while (g_match_info_matches(match) &&
           matches++ < TIO_HIGHLIGHT_MAX_MATCHES_PER_RULE) {
      gint byte_start = 0;
      gint byte_end = 0;
      if (g_match_info_fetch_pos(match, 0, &byte_start, &byte_end) &&
          byte_end > byte_start) {
        gint char_start =
            previous_char + (gint)g_utf8_strlen(text + previous_byte, byte_start - previous_byte);
        gint char_end = char_start + (gint)g_utf8_strlen(text + byte_start, byte_end - byte_start);
        previous_byte = byte_end;
        previous_char = char_end;
        GtkTextIter start;
        GtkTextIter end;
        gtk_text_buffer_get_iter_at_offset(highlighter->buffer, &start,
                                           line_start + char_start);
        gtk_text_buffer_get_iter_at_offset(highlighter->buffer, &end,
                                           line_start + char_end);
        gtk_text_buffer_apply_tag(highlighter->buffer, rule->tag, &start, &end);
      }
      if (!g_match_info_next(match, NULL)) {
        break;
      }
    }
  }
}

/* Keep the unchanged prefix in the buffer, including across UTF-8 fragments.
   Replacing only the differing suffix avoids deleting/reinserting a whole
   visible prompt on every small serial read. */
static void render_line(TioHighlighter *highlighter) {
  g_autofree char *valid = g_utf8_make_valid(
      highlighter->line->len ? (const char *)highlighter->line->data : "", highlighter->line->len);
  const char *old = highlighter->rendered ? highlighter->rendered : "";
  if (strcmp(old, valid) == 0) return;
  gint common = 0;
  const char *a = old, *b = valid;
  while (*a && *b && g_utf8_get_char(a) == g_utf8_get_char(b)) {
    ++common;
    a = g_utf8_next_char(a);
    b = g_utf8_next_char(b);
  }
  GtkTextIter start, end;
  gtk_text_buffer_get_end_iter(highlighter->buffer, &end);
  gint offset = gtk_text_iter_get_offset(&end) - highlighter->partial_chars;
  gtk_text_buffer_get_iter_at_offset(highlighter->buffer, &start, offset + common);
  if (common < highlighter->partial_chars)
    gtk_text_buffer_delete(highlighter->buffer, &start, &end);
  gtk_text_buffer_get_end_iter(highlighter->buffer, &end);
  if (*b) gtk_text_buffer_insert(highlighter->buffer, &end, b, -1);
  gtk_text_buffer_get_iter_at_offset(highlighter->buffer, &start, offset);
  gtk_text_buffer_get_end_iter(highlighter->buffer, &end);
  /* A previously complete token can stop matching when its suffix arrives. */
  for (guint i = 0; i < highlighter->compiled->len; ++i) {
    CompiledRule *rule = &g_array_index(highlighter->compiled, CompiledRule, i);
    if (!rule->detached) gtk_text_buffer_remove_tag(highlighter->buffer, rule->tag, &start, &end);
  }
  apply_rules(highlighter, offset, valid);
  highlighter->partial_chars = (gint)g_utf8_strlen(valid, -1);
  g_free(highlighter->rendered);
  highlighter->rendered = g_steal_pointer(&valid);
}

/* Explicit synchronization for cursor queries and deterministic callers. */
void tio_highlighter_flush(TioHighlighter *h) {
  if (h->pending) {
    g_source_destroy(h->pending); g_source_unref(h->pending); h->pending = NULL;
  }
  render_line(h);
  h->last_render = g_get_monotonic_time();
  trim_scrollback(h);
}

static gboolean display_pending(gpointer data) {
  TioHighlighter *h = data;
  g_clear_pointer(&h->pending, g_source_unref);
  render_line(h); trim_scrollback(h);
  h->last_render = g_get_monotonic_time();
  return G_SOURCE_REMOVE;
}

static void flush_line(TioHighlighter *highlighter) {
  render_line(highlighter);
  GtkTextIter end, start;
  gtk_text_buffer_get_end_iter(highlighter->buffer, &end);
  gint offset = gtk_text_iter_get_offset(&end);
  gtk_text_buffer_insert(highlighter->buffer, &end, "\n", 1);
  gtk_text_buffer_get_iter_at_offset(highlighter->buffer, &start, offset);
  gtk_text_buffer_remove_all_tags(highlighter->buffer, &start, &end);
  highlighter->partial_chars = 0;
  g_clear_pointer(&highlighter->rendered, g_free);
  g_byte_array_set_size(highlighter->line, 0);
}

static TioHighlighter *highlighter_new(GtkTextBuffer *buffer, gboolean builtins) {
  g_return_val_if_fail(GTK_IS_TEXT_BUFFER(buffer), NULL);
  TioHighlighter *highlighter = g_new0(TioHighlighter, 1);
  highlighter->buffer = g_object_ref(buffer);
  highlighter->dark = TRUE; /* The instrument CRT remains dark in both chassis themes. */
  highlighter->mirrors = g_ptr_array_new();
  highlighter->rule_text = g_strdup("");
  highlighter->compiled = g_array_new(FALSE, FALSE, sizeof(CompiledRule));
  highlighter->line = g_byte_array_sized_new(256);
  highlighter->removed_handler = g_signal_connect(gtk_text_buffer_get_tag_table(buffer),
      "tag-removed", G_CALLBACK(tag_removed), highlighter);

  for (guint index = 0; builtins && index < G_N_ELEMENTS(rules); ++index) {
    g_autoptr(GError) error = NULL;
    g_autofree gchar *bounded = g_strconcat("(*LIMIT_MATCH=1000)(*LIMIT_DEPTH=100)(*LIMIT_HEAP=1024)", rules[index].pattern, NULL);
    GRegex *regex = g_regex_new(bounded,
                                G_REGEX_CASELESS | G_REGEX_OPTIMIZE, 0, &error);
    if (regex == NULL) {
      g_warning("Could not compile highlight rule %s: %s", rules[index].name,
                error->message);
      continue;
    }
    GtkTextTag *tag = create_tag(highlighter, rules[index].name,
                                  rules[index].foreground, rules[index].bold);
    if (!tag) { g_regex_unref(regex); continue; }
    CompiledRule compiled = {.regex = regex, .tag = tag};
    g_array_append_val(highlighter->compiled, compiled);
  }
  highlighter->builtin_count = highlighter->compiled->len;
  return highlighter;
}

TioHighlighter *tio_highlighter_new(GtkTextBuffer *buffer)
{ return highlighter_new(buffer, TRUE); }
TioHighlighter *tio_highlighter_new_overlay(GtkTextView *view)
{
  TioHighlighter *h = highlighter_new(gtk_text_view_get_buffer(view), FALSE);
  h->overlay_view = g_object_ref(view); return h;
}
TioHighlighter *tio_highlighter_source(TioHighlighter *h) { return h ? h->source : NULL; }
static gboolean reapply_done(TioHighlighter *h)
{
  h->reapply = 0;
  if (h->reapply_again) { h->reapply_again = FALSE; tio_highlighter_reapply(h); }
  return G_SOURCE_REMOVE;
}
/* Query after tail processing, so any queued GTK text layout/scroll update has
 * a chance to settle. The tail is painted independently of this viewport. */
static gboolean overlay_viewport(TioHighlighter *h)
{
  if (h->overlay_viewport) return FALSE;
  h->overlay_viewport = TRUE;
  GdkRectangle rect; GtkTextIter first, last;
  gtk_text_view_get_visible_rect(h->overlay_view, &rect);
  gtk_text_view_get_iter_at_location(h->overlay_view, &first, rect.x, rect.y);
  gtk_text_view_get_iter_at_location(h->overlay_view, &last, rect.x, rect.y + rect.height);
  h->reapply_line = (guint)MAX(0, gtk_text_iter_get_line(&first) - 2);
  /* The already painted tail reaches EOF, so clip overlap rather than scanning
   * it twice. A scrolled history viewport never triggers a full history walk. */
  h->reapply_last = MIN(h->overlay_tail,
      MIN(h->reapply_line + 180, (guint)gtk_text_iter_get_line(&last) + 3));
  return h->reapply_line < h->reapply_last;
}
/* Change tags only: receive/search text and character offsets stay untouched. */
static gboolean reapply_chunk(gpointer data)
{
  TioHighlighter *h = data;
  gint64 deadline = g_get_monotonic_time() + 4000;
  for (guint batch = 0; batch < 32; ++batch) {
    if (h->overlay_view && h->reapply_line >= h->reapply_last) {
      if (overlay_viewport(h)) return G_SOURCE_CONTINUE;
      return reapply_done(h);
    }
    if (h->reapply_line >= (guint)gtk_text_buffer_get_line_count(h->buffer)) {
      if (!h->reapply_wrapped && h->reapply_tail) { h->reapply_line = 0; h->reapply_wrapped = TRUE; }
      else return reapply_done(h);
    }
    if (!h->overlay_view && h->reapply_wrapped && h->reapply_line >= h->reapply_tail) {
      return reapply_done(h);
    }
    GtkTextIter start, end;
    gtk_text_buffer_get_iter_at_line(h->buffer, &start, (gint)h->reapply_line++);
    end = start; gtk_text_iter_forward_to_line_end(&end);
    gint offset = gtk_text_iter_get_offset(&start);
    /* Bound both copied text and regex subject, including native terminal data. */
    if (gtk_text_iter_get_offset(&end) - offset > TIO_HIGHLIGHT_MAX_LINE_BYTES)
      gtk_text_buffer_get_iter_at_offset(h->buffer, &end, offset + TIO_HIGHLIGHT_MAX_LINE_BYTES);
    for (guint i = 0; i < h->compiled->len; ++i) {
      CompiledRule *r = &g_array_index(h->compiled, CompiledRule, i);
      if (!r->detached) gtk_text_buffer_remove_tag(h->buffer, r->tag, &start, &end);
    }
    g_autofree char *text = gtk_text_buffer_get_text(h->buffer, &start, &end, TRUE);
    apply_rules(h, offset, text);
    if (g_get_monotonic_time() >= deadline) break;
  }
  return G_SOURCE_CONTINUE;
}
void tio_highlighter_reapply(TioHighlighter *h)
{
  if (!h) return;
  if (!h->compiled->len) { g_clear_handle_id(&h->reapply, g_source_remove); return; }
  if (h->reapply) { h->reapply_again = TRUE; return; }
  h->reapply_tail = (guint)MAX(0, gtk_text_buffer_get_line_count(h->buffer) - 128);
  h->reapply_line = h->reapply_tail; h->reapply_wrapped = FALSE;
  if (h->overlay_view) {
    /* Native ANSI redraw replaces its buffer. Color the bounded live screen
     * and visible history, never all 2,000 retained lines on receive ticks. */
    if (!gtk_widget_get_mapped(GTK_WIDGET(h->overlay_view))) return;
    guint lines = (guint)gtk_text_buffer_get_line_count(h->buffer);
    /* libvterm's screen is capped at 150 rows. Always color its latest 160
     * lines even while the user inspects history or GTK still has old geometry. */
    h->reapply_line = h->overlay_tail = lines > 160 ? lines - 160 : 0;
    h->reapply_last = lines; h->overlay_viewport = FALSE;
    h->reapply_tail = 0; h->reapply_wrapped = TRUE;
  }
  /* ANSI styles are created lazily; keyword foreground wins over those styles,
   * while search remains the top layer and keeps its selection contrast. */
  GtkTextTagTable *table = gtk_text_buffer_get_tag_table(h->buffer);
  for (guint i = 0; i < h->compiled->len; ++i) {
    CompiledRule *r = &g_array_index(h->compiled, CompiledRule, i);
    if (!r->detached) gtk_text_tag_set_priority(r->tag, gtk_text_tag_table_get_size(table) - 1);
  }
  GtkTextTag *search = gtk_text_tag_table_lookup(table, "tio-search-match");
  if (search) gtk_text_tag_set_priority(search, gtk_text_tag_table_get_size(table) - 1);
  if (!h->reapply) h->reapply = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, reapply_chunk, h, NULL);
}
gboolean tio_highlighter_rules(TioHighlighter *h, const char *ini, GError **error)
{
  g_autoptr(GPtrArray) parsed = tio_highlight_rules_parse(ini, error);
  if (!parsed) return FALSE;
  g_clear_handle_id(&h->reapply, g_source_remove); h->reapply_again = FALSE;
  /* Validate the entire replacement before removing previous custom tags. */
  while (h->compiled->len > h->builtin_count) {
    CompiledRule *r = &g_array_index(h->compiled, CompiledRule, h->compiled->len - 1);
    discard_rule(h, r); g_array_set_size(h->compiled, h->compiled->len - 1);
  }
  for (guint i = 0; i < parsed->len; ++i) {
    TioHighlightRule *r = g_ptr_array_index(parsed, i);
    const char *semantic = tio_highlight_swatch_color(r->swatch, h->dark);
    GtkTextTag *tag = create_tag(h, r->name, semantic ? semantic : r->color, r->bold);
    if (!tag) continue;
    CompiledRule compiled = {.regex = g_regex_ref(r->regex), .tag = tag, .swatch = g_strdup(r->swatch),
      .ere = !strcmp(r->mode, "ere")};
    g_array_append_val(h->compiled, compiled);
  }
  /* ini may point at this owned string when binding a mirror. */
  gchar *copy = g_strdup(ini); g_free(h->rule_text); h->rule_text = copy;
  tio_highlighter_reapply(h);
  for (guint i = 0; i < h->mirrors->len; ++i)
    tio_highlighter_rules(g_ptr_array_index(h->mirrors, i), h->rule_text, NULL);
  return TRUE;
}
void tio_highlighter_mirror(TioHighlighter *source, TioHighlighter *mirror)
{
  g_return_if_fail(mirror && source != mirror);
  g_return_if_fail(!source || (!source->source && mirror->mirrors->len == 0));
  if (mirror->source) g_ptr_array_remove(mirror->source->mirrors, mirror);
  mirror->source = source;
  if (source) {
    /* A mirror is a leaf; cyclic bindings are intentionally unsupported. */
    g_ptr_array_add(source->mirrors, mirror);
    tio_highlighter_rules(mirror, source->rule_text, NULL);
  }
}

void tio_highlighter_feed(TioHighlighter *highlighter, const guint8 *data,
                          gsize length) {
  g_return_if_fail(highlighter != NULL);
  guint completed = 0;
  for (gsize index = 0; index < length; ++index) {
    if (tio_text_line_feed(&highlighter->editing, highlighter->line,
                           data[index], TIO_HIGHLIGHT_MAX_LINE_BYTES)) {
      flush_line(highlighter);
      /* Amortize history deletion, even when a caller supplies a huge burst. */
      if (++completed % 64 == 0) trim_scrollback(highlighter);
    }
  }
  if (g_get_monotonic_time() - highlighter->last_render >= 16000)
    tio_highlighter_flush(highlighter);
  else if (!highlighter->pending) {
    highlighter->pending = g_timeout_source_new(16);
    g_source_set_callback(highlighter->pending, display_pending, highlighter, NULL);
    g_source_attach(highlighter->pending, g_main_context_get_thread_default());
  }
  trim_scrollback(highlighter);
}

gboolean tio_highlighter_cursor(TioHighlighter *highlighter, GtkTextIter *iter) {
  guint bytes = MIN(highlighter->editing.cursor, highlighter->line->len);
  g_autofree char *prefix = g_utf8_make_valid(bytes ? (const char *)highlighter->line->data : "", bytes);
  gint chars = (gint)g_utf8_strlen(prefix, -1);
  gint offset = gtk_text_buffer_get_char_count(highlighter->buffer) -
                highlighter->partial_chars + MIN(chars, highlighter->partial_chars);
  gtk_text_buffer_get_iter_at_offset(highlighter->buffer, iter, offset);
  return !highlighter->editing.cursor_hidden;
}

static void remove_buffer_tag(GtkTextTag *tag, gpointer data) {
  GtkTextBuffer *buffer = data;
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds(buffer, &start, &end);
  gtk_text_buffer_remove_tag(buffer, tag, &start, &end);
}

void tio_highlighter_clear(TioHighlighter *highlighter) {
  g_return_if_fail(highlighter != NULL);
  if (highlighter->pending) {
    g_source_destroy(highlighter->pending); g_source_unref(highlighter->pending); highlighter->pending = NULL;
  }
  g_clear_handle_id(&highlighter->reapply, g_source_remove);
  highlighter->reapply_again = FALSE;
  /* Visit each tag once, including search tags, before deleting its text.
     Direct deletion repeatedly rebalances the tagged text tree. Keep the
     table intact so custom rules and search continue to work after clear. */
  gtk_text_tag_table_foreach(gtk_text_buffer_get_tag_table(highlighter->buffer),
                             remove_buffer_tag, highlighter->buffer);
  gtk_text_buffer_set_text(highlighter->buffer, "", 0);
  g_byte_array_set_size(highlighter->line, 0);
  highlighter->editing = (TioTextLine){0};
  highlighter->partial_chars = 0;
  g_clear_pointer(&highlighter->rendered, g_free);
}

void tio_highlighter_free(TioHighlighter *highlighter) {
  if (highlighter == NULL) {
    return;
  }
  g_clear_handle_id(&highlighter->reapply, g_source_remove);
  if (highlighter->source) g_ptr_array_remove(highlighter->source->mirrors, highlighter);
  for (guint i = 0; i < highlighter->mirrors->len; ++i)
    ((TioHighlighter *)g_ptr_array_index(highlighter->mirrors, i))->source = NULL;
  g_ptr_array_unref(highlighter->mirrors);
  g_free(highlighter->rule_text);
  for (guint index = 0; index < highlighter->compiled->len; ++index) {
    CompiledRule *rule =
        &g_array_index(highlighter->compiled, CompiledRule, index);
    discard_rule(highlighter, rule);
  }
  g_signal_handler_disconnect(gtk_text_buffer_get_tag_table(highlighter->buffer), highlighter->removed_handler);
  if (highlighter->pending) { g_source_destroy(highlighter->pending); g_source_unref(highlighter->pending); }
  g_clear_object(&highlighter->overlay_view);
  g_array_unref(highlighter->compiled);
  g_byte_array_unref(highlighter->line);
  g_object_unref(highlighter->buffer);
  g_free(highlighter->rendered);
  g_free(highlighter);
}
