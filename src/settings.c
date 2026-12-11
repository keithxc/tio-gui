/* SPDX-License-Identifier: GPL-3.0-only */

#include "settings_internal.h"

static void session_config_free(gpointer data)
{
    TioSessionConfig *config = data;
    if (config == NULL) {
        return;
    }
    tio_session_config_clear(config);
    g_free(config);
}

static void profile_free(gpointer data)
{
    TioProfile *profile = data;
    if (profile == NULL) {
        return;
    }
    g_free(profile->name);
    tio_session_config_clear(&profile->session);
    g_free(profile);
}

void tio_settings_init(TioSettings *settings)
{
    g_return_if_fail(settings != NULL);

    *settings = (TioSettings){
        .language = g_strdup("system"),
        .theme = g_strdup("system"),
        .font_size = 10,
        .log_warning_mb = 256,
        .restore_tabs = TRUE,
        .profiles = g_ptr_array_new_with_free_func(profile_free),
        .history = g_ptr_array_new_with_free_func(g_free),
        .highlight_rules = g_strdup(""),
        .sequences = g_ptr_array_new_with_free_func(g_free),
        .tab_configs = g_ptr_array_new_with_free_func(session_config_free),
    };
    tio_session_config_init(&settings->defaults);
}

void tio_settings_clear(TioSettings *settings)
{
    if (settings == NULL) {
        return;
    }

    tio_session_config_clear(&settings->defaults);
    g_clear_pointer(&settings->language, g_free);
    g_clear_pointer(&settings->theme, g_free);
    g_clear_pointer(&settings->active_profile, g_free);
    g_clear_pointer(&settings->profiles, g_ptr_array_unref);
    g_clear_pointer(&settings->history, g_ptr_array_unref);
    g_clear_pointer(&settings->highlight_rules, g_free);
    g_clear_pointer(&settings->sequences, g_ptr_array_unref);
    g_clear_pointer(&settings->tab_configs, g_ptr_array_unref);
}

void tio_settings_clear_tabs(TioSettings *settings)
{
    g_return_if_fail(settings != NULL);
    g_ptr_array_set_size(settings->tab_configs, 0);
}

void tio_settings_add_tab(TioSettings *settings, const TioSessionConfig *session)
{
    g_return_if_fail(settings != NULL);
    g_return_if_fail(session != NULL);

    TioSessionConfig *copy = g_new0(TioSessionConfig, 1);
    tio_session_config_init(copy);
    tio_session_config_copy(copy, session);
    g_ptr_array_add(settings->tab_configs, copy);
}

TioProfile *tio_settings_find_profile(const TioSettings *settings, const char *name)
{
    g_return_val_if_fail(settings != NULL, NULL);

    if (name == NULL || name[0] == '\0') {
        return NULL;
    }
    for (guint index = 0; index < settings->profiles->len; ++index) {
        TioProfile *profile = g_ptr_array_index(settings->profiles, index);
        if (g_strcmp0(profile->name, name) == 0) {
            return profile;
        }
    }
    return NULL;
}

void tio_settings_store_profile(TioSettings *settings,
                                const char *name,
                                const TioSessionConfig *session)
{
    g_return_if_fail(settings != NULL);
    g_return_if_fail(name != NULL && name[0] != '\0');
    g_return_if_fail(session != NULL);

    TioProfile *profile = tio_settings_find_profile(settings, name);
    if (profile == NULL) {
        profile = g_new0(TioProfile, 1);
        profile->name = g_strdup(name);
        tio_session_config_init(&profile->session);
        g_ptr_array_add(settings->profiles, profile);
    }
    tio_session_config_copy(&profile->session, session);
}

void tio_settings_remove_profile(TioSettings *settings, const char *name)
{
    g_return_if_fail(settings != NULL);

    TioProfile *profile = tio_settings_find_profile(settings, name);
    if (profile != NULL) {
        g_ptr_array_remove(settings->profiles, profile);
    }
}

void tio_settings_push_history(TioSettings *settings, const char *text)
{
    g_return_if_fail(settings != NULL);

    if (text == NULL || text[0] == '\0') {
        return;
    }
    for (guint index = 0; index < settings->history->len; ++index) {
        if (g_strcmp0(g_ptr_array_index(settings->history, index), text) == 0) {
            g_ptr_array_remove_index(settings->history, index);
            break;
        }
    }
    g_ptr_array_add(settings->history, g_strdup(text));
    while (settings->history->len > TIO_GUI_HISTORY_LIMIT) {
        g_ptr_array_remove_index(settings->history, 0);
    }
}

void tio_settings_clear_history(TioSettings *settings)
{
    g_return_if_fail(settings != NULL);

    g_ptr_array_set_size(settings->history, 0);
}

static void make_session_portable(TioSessionConfig *session)
{
    g_clear_pointer(&session->device, g_free);
    g_clear_pointer(&session->device_id, g_free);
    tio_settings_replace_string(&session->log_directory, "");
    tio_settings_replace_string(&session->log_file, "");
    tio_settings_replace_string(&session->exclude_devices, "");
    tio_settings_replace_string(&session->exclude_drivers, "");
    tio_settings_replace_string(&session->exclude_tids, "");
}

gboolean tio_settings_export_portable(const TioSettings *settings, const char *path, GError **error)
{
    TioSettings portable;
    tio_settings_init(&portable);
    tio_session_config_copy(&portable.defaults, &settings->defaults);
    make_session_portable(&portable.defaults);
    tio_settings_replace_string(&portable.language, settings->language);
    tio_settings_replace_string(&portable.theme, settings->theme);
    portable.crt_mouse = settings->crt_mouse;
    portable.font_size = settings->font_size;
    portable.log_warning_mb = settings->log_warning_mb;
    for (guint i = 0; i < settings->profiles->len; ++i) {
        TioProfile *profile = g_ptr_array_index(settings->profiles, i);
        tio_settings_store_profile(&portable, profile->name, &profile->session);
        make_session_portable(&tio_settings_find_profile(&portable, profile->name)->session);
    }
    g_free(portable.highlight_rules); portable.highlight_rules = g_strdup(settings->highlight_rules);
    for (guint i = 0; i < settings->sequences->len; ++i)
        g_ptr_array_add(portable.sequences, g_strdup(g_ptr_array_index(settings->sequences, i)));
    gboolean ok = tio_settings_save_to_file(&portable, path, error);
    tio_settings_clear(&portable);
    return ok;
}
