/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef TIO_TEST_UI_ADAPTIVE_MATRIX_H
#define TIO_TEST_UI_ADAPTIVE_MATRIX_H
#include <gtk/gtk.h>

G_BEGIN_DECLS
/* Implemented by the real application backend fixture, never by synthetic UI.
 * locale is a catalog stem (e.g. en, zh_CN); theme is "light" or "dark".
 * Apply the application's actual persisted language/theme preference pathways.
 * Each workspace owns isolated settings and all application objects. It must
 * expose a real terminal allocation, not a surrounding expanding placeholder.
 * The driver sets GtkSettings font before construction, then presents/resizes.
 */
gpointer matrix_workspace_new(const char *locale, const char *theme);
GtkWindow *matrix_workspace_window(gpointer workspace);
GtkWidget *matrix_workspace_terminal(gpointer workspace);
/* Synchronous enumeration: present each real dialog/popover and every
 * application-specific mode/tab combination, call inspect while it is alive,
 * then dismiss it before continuing. State names must uniquely identify those
 * combinations. The driver opens each adaptive bar overflow surface.
 * Restore language/theme and workspace state before returning. Do not mutate
 * user settings. Each backend connects only to its owned pseudo-terminal.
 */
void matrix_workspace_dialogs(gpointer workspace,
    void (*inspect)(GtkWidget *, const char *, gpointer), gpointer data);
void matrix_workspace_free(gpointer workspace);
G_END_DECLS
#endif
