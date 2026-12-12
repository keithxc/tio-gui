/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "workspace_profile.h"
/* Callback must check disconnected state, atomically persist candidate, then
 * update live settings/widgets. FALSE must leave live settings unchanged. */
typedef gboolean (*TioWorkspaceApply)(const TioSettings *candidate, gpointer data, GError **error);
/* Normal production seam used by file import and UI tests. Validates both merge
 * and replace candidates before showing preview; invalid choices stay disabled. Parent owns dialog lifetime. */
GtkWindow *tio_workspace_profile_preview(GtkWindow *parent, TioSettings *current,
    const char *json, gsize length, TioWorkspaceApply apply, gpointer data, GError **error);
/* File chooser callbacks retain the parent. data must belong to that parent. */
void tio_workspace_profile_choose(GtkWindow *parent, TioSettings *current,
    gboolean exporting, TioWorkspaceApply apply, gpointer data);
