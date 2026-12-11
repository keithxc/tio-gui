/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>

/* Safety bounds, not visible slot counts. NULL collection means legacy migration
 * has not happened; an allocated empty collection is an intentional deletion. */
#define TIO_QUICK_GROUPS_MAX 256
#define TIO_QUICK_COMMANDS_MAX 4096
#define TIO_QUICK_JSON_MAX (4 * 1024 * 1024)
typedef struct {
    gchar *label, *payload;
    guint mode, ending, crc, delay;
    guint color; /* 0: none; 1..5: orange, green, blue, purple, red badge. */
    guint legacy; /* Retained legacy payload may need repair before sending. */
} TioQuickCommand;
typedef struct { gchar *name; GPtrArray *commands; } TioQuickGroup;

GPtrArray *tio_quick_groups_new(void);
GPtrArray *tio_quick_groups_copy(const GPtrArray *groups);
TioQuickGroup *tio_quick_group_add(GPtrArray *groups, const char *name, GError **error);
gboolean tio_quick_group_rename(GPtrArray *groups, guint index, const char *name, GError **error);
gboolean tio_quick_command_set(TioQuickGroup *group, guint index,
                              const TioQuickCommand *command, GError **error);
/* index == length appends; replacement and import are transactional. */
gboolean tio_quick_command_storable(const TioQuickCommand *command, GError **error);
gboolean tio_quick_command_valid(const TioQuickCommand *command, GError **error);
gchar *tio_quick_groups_encode(const GPtrArray *groups, GError **error);
gboolean tio_quick_groups_decode(GPtrArray **groups, const char *json, gsize length, GError **error);
