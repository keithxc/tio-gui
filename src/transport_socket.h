/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>
#include <sys/un.h>
#include <string.h>
/* Filesystem sockets include their terminating NUL in sun_path. */
static inline gboolean tio_transport_socket_path_valid(const char *path)
{
    return path && *path && strlen(path) < sizeof(((struct sockaddr_un *)0)->sun_path);
}
