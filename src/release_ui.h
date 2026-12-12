/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "release_checker.h"

G_BEGIN_DECLS
typedef const gchar *(*TioReleaseTranslate)(const gchar *id);

/* Once per application window. All notebook pages are vertical GtkBoxes. The
 * single critical strip follows the active page, immediately below its tabs. */
void tio_release_ui_attach(GtkWindow *window, GtkWidget *notebook,
                           GtkWidget *header_actions, const gchar *locale,
                           TioReleaseTranslate translate);
void tio_release_ui_set_language(GtkWindow *window, const gchar *locale);
void tio_release_ui_show(GtkWindow *window);
GtkWidget *tio_release_ui_menu_button(GtkWindow *window);
/* Borrowed audit hooks; dialog controls exist after show(). Names: menu, pill,
 * banner, dialog, check, open, ignore, auto, status, notice, badge, current,
 * latest, published, banner-open, banner-notice, banner-badge, banner-version. */
TioReleaseChecker *tio_release_ui_checker(GtkWindow *window);
GtkWidget *tio_release_ui_widget(GtkWindow *window, const gchar *name);
G_END_DECLS
