/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "desktop_internal.h"
#include "serial_composer.h"
void tio_desktop_composer_setup(TioTab *tab);
/* Call from on_payload_written after write_all_finish, before releasing tap.
 * It is safe for ordinary quick/sequence writes too: no matching token exists. */
void tio_desktop_composer_written(TioTab *tab, gboolean ok);
