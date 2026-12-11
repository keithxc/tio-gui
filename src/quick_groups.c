/* SPDX-License-Identifier: GPL-3.0-only */
#include "quick_groups.h"
#include "settings.h"
#include "payload.h"
#include <string.h>

static gboolean invalid(GError **error)
{
    g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid command group or command");
    return FALSE;
}
static gboolean name_valid(const char *name)
{
    return name && *name && strlen(name) <= TIO_QUICK_JSON_MAX && g_utf8_validate(name, -1, NULL) &&
           !strpbrk(name, "\r\n");
}
static void command_free(gpointer data)
{
    TioQuickCommand *c = data;
    g_free(c->label); g_free(c->payload); g_free(c);
}
static void group_free(gpointer data)
{
    TioQuickGroup *g = data;
    g_free(g->name); g_ptr_array_unref(g->commands); g_free(g);
}
GPtrArray *tio_quick_groups_new(void) { return g_ptr_array_new_with_free_func(group_free); }
gboolean tio_quick_command_storable(const TioQuickCommand *c, GError **error)
{
    if (!c || !name_valid(c->label) || !c->payload ||
        strlen(c->payload) > TIO_QUICK_JSON_MAX || !g_utf8_validate(c->payload, -1, NULL) ||
        c->mode > 2 || c->ending > 3 || c->crc > 5 || c->delay > 60000 ||
        c->color > 5 || c->legacy > 1) return invalid(error);
    return TRUE;
}
gboolean tio_quick_command_valid(const TioQuickCommand *c, GError **error)
{
    if (!tio_quick_command_storable(c, error)) return FALSE;
    g_autoptr(GByteArray) bytes = c->mode == 2
        ? tio_payload_build_literal(c->payload, c->ending, c->crc, error)
        : tio_payload_build(c->payload, c->mode == 1, c->ending, c->crc, error);
    return bytes != NULL;
}
static TioQuickCommand *command_copy(const TioQuickCommand *c)
{
    TioQuickCommand *copy = g_new0(TioQuickCommand, 1);
    *copy = *c; copy->label = g_strdup(c->label); copy->payload = g_strdup(c->payload);
    return copy;
}
TioQuickGroup *tio_quick_group_add(GPtrArray *groups, const char *name, GError **error)
{
    if (!groups || groups->len >= TIO_QUICK_GROUPS_MAX || !name_valid(name)) {
        invalid(error); return NULL;
    }
    for (guint i = 0; i < groups->len; ++i)
        if (!g_strcmp0(((TioQuickGroup *)groups->pdata[i])->name, name)) {
            invalid(error); return NULL;
        }
    TioQuickGroup *group = g_new0(TioQuickGroup, 1);
    group->name = g_strdup(name);
    group->commands = g_ptr_array_new_with_free_func(command_free);
    g_ptr_array_add(groups, group);
    return group;
}
gboolean tio_quick_group_rename(GPtrArray *groups, guint index, const char *name, GError **error)
{
    if (!groups || index >= groups->len || !name_valid(name)) return invalid(error);
    for (guint i = 0; i < groups->len; ++i)
        if (i != index && !g_strcmp0(((TioQuickGroup *)groups->pdata[i])->name, name))
            return invalid(error);
    TioQuickGroup *group = groups->pdata[index];
    g_free(group->name); group->name = g_strdup(name); return TRUE;
}
gboolean tio_quick_command_set(TioQuickGroup *group, guint index,
                              const TioQuickCommand *c, GError **error)
{
    if (!group || index > group->commands->len ||
        (index == group->commands->len && index >= TIO_QUICK_COMMANDS_MAX)) return invalid(error);
    if (!tio_quick_command_storable(c, error) ||
        (!c->legacy && !tio_quick_command_valid(c, error))) return FALSE;
    TioQuickCommand *copy = command_copy(c);
    if (index == group->commands->len) g_ptr_array_add(group->commands, copy);
    else { command_free(group->commands->pdata[index]); group->commands->pdata[index] = copy; }
    return TRUE;
}
GPtrArray *tio_quick_groups_copy(const GPtrArray *groups)
{
    if (!groups) return NULL;
    GPtrArray *copy = tio_quick_groups_new();
    for (guint i = 0; i < groups->len; ++i) {
        TioQuickGroup *old = groups->pdata[i];
        TioQuickGroup *group = g_new0(TioQuickGroup, 1);
        group->name = g_strdup(old->name);
        group->commands = g_ptr_array_new_with_free_func(command_free);
        g_ptr_array_add(copy, group);
        for (guint k = 0; k < old->commands->len; ++k)
            g_ptr_array_add(group->commands, command_copy(old->commands->pdata[k]));
    }
    return copy;
}
GPtrArray *tio_quick_groups_ensure(TioSessionConfig *config)
{
    if (config->quick_groups) return config->quick_groups;
    config->quick_groups = tio_quick_groups_new();
    TioQuickGroup *g = tio_quick_group_add(config->quick_groups, "Default", NULL);
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i) {
        TioQuickCommand c = {config->quick_labels[i], config->quick_payloads[i],
            config->quick_modes[i], config->quick_endings[i], config->quick_crcs[i], config->quick_delays[i], 0, 0};
        /* Empty labels from legacy files remain usable with a stable fallback. */
        if (!c.label || !*c.label) c.label = "Command";
        if (!c.payload) c.payload = "";
        c.legacy = !tio_quick_command_valid(&c, NULL);
        tio_quick_command_set(g, g->commands->len, &c, NULL);
    }
    return config->quick_groups;
}
