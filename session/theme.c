/* The XP shell's Linux application theme.
 *
 * The assets are imported from xfce-winxp-tc under themes/ and installed by
 * themes/install.sh as win4wine-xp-luna, win4wine-xp-classic and
 * win4wine-xp-icons. The prefix's ThemeManager key says which visual style is
 * active. Only the XP shell uses these; the other shells keep their own base.
 */
#include "theme.h"
#include "w4w.h"

#include <glob.h>
#include <string.h>

#define THEME_MANAGER "Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager"

static bool value_true(const RegValue *value)
{
    if (!value)
        return false;
    if (value->type == REG_DWORD_V)
        return value->dword != 0;
    if (value->type == REG_STRING_V) {
        char *text = g_strstrip(g_strdup(value->string));
        bool on = *text && strcmp(text, "0") != 0;
        g_free(text);
        return on;
    }
    return false;
}

const char *xp_linux_theme(const char *prefix)
{
    char *file = g_build_filename(prefix, "user.reg", NULL);
    GPtrArray *keys = reg_read(file, THEME_MANAGER, false);
    g_free(file);
    const RegValue *active = keys ? reg_find(keys, THEME_MANAGER, "ThemeActive") : NULL;
    const RegValue *dll = keys ? reg_find(keys, THEME_MANAGER, "DllName") : NULL;
    char *path = dll && dll->type == REG_STRING_V ? g_ascii_strdown(dll->string, -1) : NULL;
    bool classic = path && strstr(path, "classic");
    bool on;
    if (active)
        on = value_true(active);
    else
        /* No ThemeManager yet: XP's default is Luna, unless the saved DLL
         * says Windows Classic (the fresh prefix's initial baseline). */
        on = !classic;
    const char *theme = !on || classic ? XP_THEME_CLASSIC : XP_THEME_LUNA;
    g_free(path);
    reg_keys_free(keys);
    return theme;
}

/* Paths where GTK looks for themes, in its order, with FILE appended under
 * NAME. The caller frees the returned path (NULL when none exists). */
static char *find_theme_file(const char *name, const char *file)
{
    GPtrArray *bases = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(bases, g_build_filename(g_get_user_data_dir(), "themes", NULL));
    g_ptr_array_add(bases, g_build_filename(g_get_home_dir(), ".themes", NULL));
    const char *const *dirs = g_get_system_data_dirs();
    for (int i = 0; dirs && dirs[i]; i++)
        g_ptr_array_add(bases, g_build_filename(dirs[i], "themes", NULL));
    char *found = NULL;
    for (guint i = 0; i < bases->len && !found; i++) {
        char *path = g_build_filename(bases->pdata[i], name, file, NULL);
        if (is_file(path))
            found = path;
        else
            g_free(path);
    }
    g_ptr_array_free(bases, TRUE);
    return found;
}

char *theme_gtk3_css(const char *theme)
{
    return theme ? find_theme_file(theme, "gtk-3.0/gtk.css") : NULL;
}

char *theme_gtk2_rc(const char *theme)
{
    return theme ? find_theme_file(theme, "gtk-2.0/gtkrc") : NULL;
}

bool icon_theme_installed(const char *theme)
{
    if (!theme || !*theme)
        return false;
    GPtrArray *bases = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(bases, g_build_filename(g_get_user_data_dir(), "icons", NULL));
    g_ptr_array_add(bases, g_build_filename(g_get_home_dir(), ".icons", NULL));
    const char *const *dirs = g_get_system_data_dirs();
    for (int i = 0; dirs && dirs[i]; i++)
        g_ptr_array_add(bases, g_build_filename(dirs[i], "icons", NULL));
    bool found = false;
    for (guint i = 0; i < bases->len && !found; i++) {
        char *path = g_build_filename(bases->pdata[i], theme, "index.theme", NULL);
        found = is_file(path);
        g_free(path);
    }
    g_ptr_array_free(bases, TRUE);
    return found;
}

char *theme_font_name(const char *family, const char *language)
{
    if (!family || !*family)
        return NULL;
    return g_strdup_printf("%s %d", family, language && !strcmp(language, "ja") ? 9 : 8);
}

bool theme_qt_gtk_available(void)
{
    static const char *const patterns[] = {
        "/usr/lib/qt*/plugins/platformthemes/libqgtk3.so",
        "/usr/lib/*/qt*/plugins/platformthemes/libqgtk3.so",
        "/usr/lib64/qt*/plugins/platformthemes/libqgtk3.so",
        "/usr/lib64/*/qt*/plugins/platformthemes/libqgtk3.so",
        "/usr/local/lib/qt*/plugins/platformthemes/libqgtk3.so",
    };
    for (size_t i = 0; i < G_N_ELEMENTS(patterns); i++) {
        glob_t matches = { 0 };
        int result = glob(patterns[i], 0, NULL, &matches);
        size_t count = matches.gl_pathc;
        globfree(&matches);
        if (result == 0 && count > 0)
            return true;
    }
    return false;
}
