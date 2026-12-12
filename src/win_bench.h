/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "windows_console_private.h"

void win_bench_menu(GtkWidget *box, App *app);
void win_bench_event(Tab *tab, const TioNativeEvent *event);
void win_bench_tick(Tab *tab);
void win_bench_stop(Tab *tab);
gboolean win_bench_pending(Tab *tab);
void win_bench_shutdown(Tab *tab);
void win_bench_replay_open(Tab *tab);
void win_bench_transfer_open(Tab *tab);
gboolean win_bench_transfer_busy(Tab *tab);
void win_bench_transfer_tick(Tab *tab);
void win_bench_transfer_event(Tab *tab, const TioNativeEvent *event);
void win_bench_transfer_stop(Tab *tab);
void win_bench_transfer_shutdown(Tab *tab);
