/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_console_private.h"

int main(int argc, char **argv)
{
    return tio_native_console_run(argc, argv);
}
