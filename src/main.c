/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"

int main(int argc, char **argv)
{
    if (argc == 2 && g_str_equal(argv[1], "--version")) {
        printf("tio-gui %s\n", TIO_GUI_VERSION);
        return 0;
    }

    const char *development_language = g_getenv("TIO_GUI_LANGUAGE");
    TioSettings startup_settings;
    tio_settings_init(&startup_settings);
    tio_settings_load(&startup_settings);
    g_autofree gchar *startup_language = g_strdup(
        development_language != NULL && development_language[0] != '\0'
            ? development_language : startup_settings.language);
    setlocale(LC_ALL, "");
    tio_settings_clear(&startup_settings);
    const char *locale_directory = g_getenv("TIO_GUI_LOCALE_DIR");
    if (locale_directory == NULL || locale_directory[0] == '\0') {
        locale_directory = g_file_test(TIO_GUI_BUILD_LOCALE_DIR, G_FILE_TEST_IS_DIR)
                               ? TIO_GUI_BUILD_LOCALE_DIR
                               : TIO_GUI_LOCALE_DIR;
    }
    bindtextdomain("tio-gui", locale_directory);
    bind_textdomain_codeset("tio-gui", "UTF-8");
    textdomain("tio-gui");
    if (!apply_language(startup_language)) {
        g_warning("Locale is unavailable for language: %s", startup_language);
    }
    /* GTK otherwise calls setlocale(LC_ALL, "") during initialization and
       discards our explicit LC_MESSAGES selection (notably under LC_ALL=C). */
    gtk_disable_setlocale();

    GApplicationFlags application_flags = G_APPLICATION_HANDLES_COMMAND_LINE;
    if (g_getenv("TIO_GUI_NON_UNIQUE") != NULL) {
        application_flags |= G_APPLICATION_NON_UNIQUE;
    }

    g_autoptr(GtkApplication) application =
        gtk_application_new("io.github.keithxc.tio_gui", application_flags);
    const GOptionEntry options[] = {
        {"device", 'd', 0, G_OPTION_ARG_STRING, NULL, "Serial device or tio topology ID", "DEVICE"},
        {"baud", 'b', 0, G_OPTION_ARG_STRING, NULL, "Baud rate", "BAUD"},
        {"connect", 0, 0, G_OPTION_ARG_NONE, NULL, "Connect the new session", NULL},
        {"no-connect", 0, 0, G_OPTION_ARG_NONE, NULL, "Open the configured session disconnected", NULL},
        {G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_STRING_ARRAY, NULL, "Serial device", "DEVICE"},
        {NULL}
    };
    g_application_add_main_option_entries(G_APPLICATION(application), options);
    g_signal_connect(application, "command-line", G_CALLBACK(on_command_line), NULL);
    g_signal_connect(application, "activate", G_CALLBACK(activate), NULL);
    return g_application_run(G_APPLICATION(application), argc, argv);
}
