/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "plugin_runtime_config.h"
/* Only immutable Nix derivation roots, never a parent or a symlink alias. */
static gboolean plugin_store_root(const char *path)
{
    if (!g_str_has_prefix(path, "/nix/store/")) return FALSE;
    const char *name = path + strlen("/nix/store/");
    if (strlen(name) < 34 || name[32] != '-' || !name[33] || strchr(name, '/')) return FALSE;
    for (guint i = 0; i < 32; i++) if (!strchr("0123456789abcdfghijklmnpqrsvwxyz", name[i])) return FALSE;
    g_autofree gchar *resolved = realpath(path, NULL);
    return resolved && g_str_equal(resolved, path) && g_file_test(path, G_FILE_TEST_IS_DIR);
}
static gchar *plugin_executable_dir(void)
{
    uint32_t size = 0; _NSGetExecutablePath(NULL, &size);
    g_autofree gchar *path = g_malloc(size);
    if (_NSGetExecutablePath(path, &size)) return NULL;
    g_autofree gchar *resolved = realpath(path, NULL);
    return resolved ? g_path_get_dirname(resolved) : NULL;
}
static gchar *plugin_runtime_root(const char *runtime, gboolean packaged)
{
    g_autofree gchar *bin = g_path_get_dirname(runtime);
    if (packaged) return g_str_has_suffix(bin, "/Contents/MacOS") ? g_strdup(bin) : NULL;
    g_autofree gchar *root = g_path_get_dirname(bin);
    if (!g_str_has_suffix(bin, "/bin")) return NULL;
    if (plugin_store_root(root)) {
        const char *formula = root + strlen("/nix/store/") + 33;
        return (g_str_has_prefix(formula, "lua-") || g_str_has_prefix(formula, "quickjs-")) ? g_strdup(root) : NULL;
    }
    /* Homebrew developer runtimes: restrict the grant to one formula version. */
    const char *prefixes[] = {"/opt/homebrew/Cellar/lua/", "/opt/homebrew/Cellar/quickjs/",
                              "/usr/local/Cellar/lua/", "/usr/local/Cellar/quickjs/", NULL};
    for (guint i = 0; prefixes[i]; i++)
        if (g_str_has_prefix(root, prefixes[i]) && root[strlen(prefixes[i])] && !strchr(root + strlen(prefixes[i]), '/'))
            return g_strdup(root);
    return NULL;
}
static gchar *plugin_brew_dependency(const char *prefix, const char *formula)
{
    g_autofree gchar *path = g_build_filename(prefix, "opt", formula, NULL);
    gchar *resolved = realpath(path, NULL);
    if (!resolved) return NULL;
    g_autofree gchar *allowed = g_build_filename(prefix, "Cellar", formula, NULL);
    g_autofree gchar *parent = g_path_get_dirname(resolved);
    if (!g_str_equal(parent, allowed) || !g_file_test(resolved, G_FILE_TEST_IS_DIR)) { g_free(resolved); return NULL; }
    return resolved;
}
static gchar *plugin_runtime(guint language, const char *executable_dir, gboolean packaged)
{
    if (!executable_dir) return NULL;
    g_autofree gchar *candidate = packaged ? g_build_filename(executable_dir, language ? "qjs" : "lua", NULL)
                                          : g_strdup(language ? TIO_DEV_QJS : TIO_DEV_LUA);
    if (!candidate) return NULL;
    gchar *resolved = realpath(candidate, NULL);
    if (!resolved || !g_file_test(resolved, G_FILE_TEST_IS_EXECUTABLE)) { g_free(resolved); return NULL; }
    if (packaged && !g_str_equal(resolved, candidate)) { g_free(resolved); return NULL; }
    return resolved;
}
