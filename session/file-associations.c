/* Give the shell the Linux desktop's file associations.
 *
 *   file-associations PREFIX [--wine WINE] [--remove] [--print] [--prefer-linux]
 *
 * Reads the XDG MIME database's globs (mime/globs2 and mime/globs) and, for
 * every extension that Linux knows but Windows does not, registers a class
 * whose "open" starts linux-launch.exe --open (session/linux-launch.c). That
 * program hands the file to xdg-open, so the Linux desktop's default
 * application opens it. An extension Windows already associates keeps its
 * class; HKCR\*\shell\LinuxOpen offers the Linux application from the context
 * menu there too. Extensions with no class at all, and files with no
 * extension, go through HKCR\Unknown, which also uses the Linux application.
 *
 * URI protocol associations are handled the same way: an x-scheme-handler/NAME
 * default becomes HKCR\NAME with "URL Protocol" and an open command through
 * linux-launch --open, and a Windows "URL Protocol" class becomes
 * ~/.local/share/applications/win4wine-uri-NAME.desktop, whose Exec starts
 * "wine start %u".
 *
 * The other way around, a file extension that the prefix's Windows registry
 * associates gets a Linux desktop entry of its own
 * (~/.local/share/applications/win4wine-extension-EXT.desktop), with a MIME type
 * of its own (~/.local/share/mime/packages/x-win4wine-extension-EXT.xml) when
 * Linux has none, and becomes the Linux default. It starts the Windows
 * application through "wine start /ProgIDOpen", so the Linux file manager
 * opens it as Windows would. A Linux application of the user's own for the
 * same type stays; a mirror this program made is updated when the Windows
 * association changes, and removed when Windows loses it.
 *
 * A .desktop file is a shortcut, as a .lnk file is in Windows: its class has
 * IsShortcut (the arrow), NeverShowExt (the name without ".desktop") and an
 * "open" that starts the application of its [Desktop Entry] group through
 * linux-open (session/linux-open.c). Its icon handler
 * (session/desktop-icon.c) converts the entry's own Icon to an .ico through
 * linux-launch --desktop-icon, so the item shows the application's icon and
 * not the class's.
 *
 * The context menu has "Open With..." (session/open-with.c): the Start menu's
 * Linux applications (open-with.tsv) and the Windows programs under
 * HKCR\Applications, with Browse; a Linux choice can become the type's
 * default.
 *
 * Existing Windows associations are not overwritten unless --prefer-linux is
 * given. Program types (.exe, .lnk, .msi, ...) are never claimed, on either
 * side. What was registered is kept in
 * C:\xp\linux-apps\file-associations.json; --remove takes it back, and a later
 * run removes only what this program made.
 *
 * The session (session/supervisor.c) runs it once the shell is up, after
 * linux-apps has put linux-launch.exe into C:\xp\linux-apps. The files come
 * from .local/bridge ($WIN4WINE_BRIDGE for tests).
 *
 * bridge-wm/build.sh builds it into .local/bridge/file-associations. */

#define _GNU_SOURCE
#include "w4w.h"

#include <errno.h>
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define VERSION 1
#define STATE "drive_c/xp/linux-apps"
#define WINDOWS_STATE "C:\\xp\\linux-apps"
#define LAUNCHER WINDOWS_STATE "\\linux-launch.exe"
#define OPEN_HELPER WINDOWS_STATE "\\linux-open"
#define ICONS "file-icons"
#define DESKTOP_CLASS "Win4Wine.DesktopEntry"
#define GENERIC_CLASS "Win4Wine.LinuxFile"
#define CLASS_PREFIX "Win4Wine.Linux."
/* The icon handler of .desktop files (session/desktop-icon.c). */
#define DESKTOP_ICON_CLSID "{6E6D3C8B-2F4A-4D7E-9E4B-5A1C7D2B8F31}"
#define DESKTOP_ICON_DLL WINDOWS_STATE "\\desktop-icon.dll"

static const char *const MARKERS[] = { "xp-shell.json", "reactos-shell.json", "win7-shell.json", "win2k-shell.json" };

/* Types Windows runs itself, or stores itself: never a Linux application. */
static const char *const PROTECTED[] = {
    "exe", "com", "bat", "cmd", "pif", "scr", "cpl", "dll", "sys", "drv", "ocx", "acm", "ax", "efi",
    "msi", "msp", "mst", "msix", "appx", "lnk", "url", "scf", "shs", "reg", "inf", "iso", "ico", "cur",
    "ani", "fon",
};

typedef struct {
    char *lang, *open, *open_with, *file, *application;
} Words;

static const Words WORDS[] = {
    { "en", "&Open", "Open with Linux Application", "Linux File", "Linux Application" },
    { "ja", "開く(&O)", "Linux のアプリケーションで開く(&L)", "Linux のファイル", "Linux のアプリケーション" },
};

typedef struct {
    char *mime;
    int weight;
} Glob;

static void glob_free(Glob *glob)
{
    g_free(glob->mime);
    g_free(glob);
}

typedef struct {
    char *name;         /* the class's display name */
    char *class_name;
    char *icon_key;     /* the icon theme's name, or an absolute file */
    char *icon_file;    /* Unix path of the .ico in file-icons */
    char *icon_windows; /* C:\xp\linux-apps\file-icons\NAME.ico */
    bool generic, desktop;
} FileClass;

typedef struct {
    char *scheme, *name, *icon_windows;
} Protocol;

typedef struct {
    GHashTable *classes;     /* lower class name -> FileClass */
    GHashTable *extensions;  /* ".ext" -> FileClass */
    GHashTable *protocols;   /* scheme -> (unused), the URI schemes this program registered */
    GHashTable *previous;    /* ".ext" -> the class before this program */
    GHashTable *icon_keys;   /* lower class name -> icon key that made its .ico */
    char *unknown_type, *unknown_shell, *unknown_icon;
    char *desktop_previous;
    char *registry;
    bool valid;
} State;

static void must_free(void *p) { g_free(p); }

static void protocol_free(Protocol *p)
{
    g_free(p->scheme);
    g_free(p->name);
    g_free(p->icon_windows);
    g_free(p);
}

static void file_class_free(FileClass *c)
{
    g_free(c->name);
    g_free(c->class_name);
    g_free(c->icon_key);
    g_free(c->icon_file);
    g_free(c->icon_windows);
    g_free(c);
}

static void state_free(State *state)
{
    if (state->classes)
        g_hash_table_destroy(state->classes);
    if (state->extensions)
        g_hash_table_destroy(state->extensions);
    if (state->protocols)
        g_hash_table_destroy(state->protocols);
    if (state->previous)
        g_hash_table_destroy(state->previous);
    if (state->icon_keys)
        g_hash_table_destroy(state->icon_keys);
    g_free(state->unknown_type);
    g_free(state->unknown_shell);
    g_free(state->unknown_icon);
    g_free(state->desktop_previous);
    g_free(state->registry);
    g_free(state);
}

static GHashTable *string_map(void)
{
    return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, must_free);
}

static State *state_load(const char *path)
{
    State *state = g_new0(State, 1);
    Json *json = json_read_file(path, NULL);
    Json *v;

    /* A set of names: g_hash_table_add() uses the key as the value too. */
    state->classes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    state->extensions = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    state->protocols = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    state->previous = string_map();
    state->icon_keys = string_map();
    if (!json)
        return state;
    state->valid = true;
    state->registry = g_strdup(json_str(json, "registry", ""));
    if ((v = json_get(json, "classes")) && v->type == J_ARRAY)
        for (guint i = 0; i < v->items->len; i++) {
            Json *item = v->items->pdata[i];
            if (item->type == J_STRING)
                g_hash_table_add(state->classes, g_strdup(item->string));
        }
    if ((v = json_get(json, "extensions")) && v->type == J_OBJECT)
        for (guint i = 0; i < v->keys->len; i++) {
            Json *item = v->items->pdata[i];
            if (item->type == J_STRING)
                g_hash_table_replace(state->extensions, g_ascii_strdown(v->keys->pdata[i], -1),
                                     g_strdup(item->string));
        }
    if ((v = json_get(json, "protocols")) && v->type == J_ARRAY)
        for (guint i = 0; i < v->items->len; i++) {
            Json *item = v->items->pdata[i];
            if (item->type == J_STRING)
                g_hash_table_add(state->protocols, g_ascii_strdown(item->string, -1));
        }
    if ((v = json_get(json, "previous")) && v->type == J_OBJECT)
        for (guint i = 0; i < v->keys->len; i++) {
            Json *item = v->items->pdata[i];
            if (item->type == J_STRING)
                g_hash_table_replace(state->previous, g_ascii_strdown(v->keys->pdata[i], -1),
                                     g_strdup(item->string));
        }
    if ((v = json_get(json, "icon_keys")) && v->type == J_OBJECT)
        for (guint i = 0; i < v->keys->len; i++) {
            Json *item = v->items->pdata[i];
            if (item->type == J_STRING)
                g_hash_table_replace(state->icon_keys, g_ascii_strdown(v->keys->pdata[i], -1),
                                     g_strdup(item->string));
        }
    if ((v = json_get(json, "unknown")) && v->type == J_OBJECT) {
        state->unknown_type = g_strdup(json_str(v, "type", ""));
        state->unknown_shell = g_strdup(json_str(v, "shell", ""));
        state->unknown_icon = g_strdup(json_str(v, "icon", ""));
    }
    if ((v = json_get(json, "desktop")) && v->type == J_OBJECT)
        state->desktop_previous = g_strdup(json_str(v, "previous", ""));
    json_free(json);
    return state;
}

static int compare_strings(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static GPtrArray *sorted_keys(GHashTable *table)
{
    GPtrArray *keys = g_ptr_array_new();
    GHashTableIter it;
    gpointer key;

    g_hash_table_iter_init(&it, table);
    while (g_hash_table_iter_next(&it, &key, NULL))
        g_ptr_array_add(keys, key);
    g_ptr_array_sort(keys, compare_strings);
    return keys;
}

/* Desktop entries and the MIME database -------------------------------------- */

static bool wine_application(GAppInfo *app)
{
    const char *id = g_app_info_get_id(app);
    const char *executable = g_app_info_get_executable(app);
    const char *command = g_app_info_get_commandline(app);
    char *base, *lower, *lower_command;
    bool wine = false;

    if (id && (g_str_has_prefix(id, "wine-extension-") || g_str_has_prefix(id, "win4wine-extension-") ||
               g_str_has_prefix(id, "win4wine-uri-") || g_str_has_prefix(id, "wine-protocol-") ||
               g_str_has_prefix(id, "winebrowser")))
        return true;
    if (executable && (base = g_path_get_basename(executable))) {
        lower = g_ascii_strdown(base, -1);
        wine = !strcmp(lower, "wine") || !strcmp(lower, "wine64") || !strcmp(lower, "winebrowser") ||
               !strcmp(lower, "start.exe");
        g_free(lower);
        g_free(base);
    }
    if (!wine && command && (lower_command = g_ascii_strdown(command, -1))) {
        /* Some Wine extension entries begin with "env WINEPREFIX=... wine". */
        wine = strstr(lower_command, "wine64 ") != NULL || g_str_has_prefix(lower_command, "wine ") ||
               strstr(lower_command, " wine ") != NULL || strstr(lower_command, "start.exe ") != NULL;
        g_free(lower_command);
    }
    return wine;
}

/* The Linux desktop's application for MIME, unless it is Wine itself (an old
 * winemenubuilder association would start the shell's prefix again). */
static GAppInfo *default_application(const char *mime)
{
    GAppInfo *app = g_app_info_get_default_for_type(mime, FALSE);

    if (app && wine_application(app)) {
        g_object_unref(app);
        app = NULL;
    }
    return app;
}

static char *application_icon(GAppInfo *app)
{
    GIcon *icon = g_app_info_get_icon(app);
    char *key = NULL;

    if (!icon)
        return NULL;
    if (G_IS_THEMED_ICON(icon)) {
        const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
        if (names && names[0])
            key = g_strdup(names[0]);
    } else if (G_IS_FILE_ICON(icon)) {
        GFile *file = g_file_icon_get_file(G_FILE_ICON(icon));
        key = g_file_get_path(file);
    } else
        key = g_icon_to_string(icon);
    return key;
}

/* Whether EXT is a single Windows extension: letters, digits and _ + % ~ -. */
static bool valid_extension(const char *ext)
{
    size_t length = strlen(ext);

    if (!length || length > 64)
        return false;
    for (const char *p = ext; *p; p++)
        if (!(g_ascii_isalnum(*p) || strchr("_+%~-", *p)))
            return false;
    return true;
}

static bool protected_extension(const char *ext)
{
    for (size_t i = 0; i < G_N_ELEMENTS(PROTECTED); i++)
        if (!g_ascii_strcasecmp(ext, PROTECTED[i]))
            return true;
    return false;
}

/* The first glob of each extension in a mime/globs or mime/globs2 file. */
static void read_globs(const char *path, GHashTable *globs)
{
    char *text = read_text(path);
    char **lines;

    if (!text)
        return;
    lines = g_strsplit_set(text, "\r\n", -1);
    for (char **l = lines; *l; l++) {
        char *line = g_strstrip(*l), *first, *second, *third, *fourth = NULL, *glob, *mime;
        int weight = 50;

        if (!*line || *line == '#')
            continue;
        if (!(first = strchr(line, ':')))
            continue;
        *first = 0;
        second = first + 1;
        if (!(third = strchr(second, ':'))) {
            /* mime/globs: MIME:GLOB */
            glob = second;
            mime = g_strstrip(line);
        } else {
            /* mime/globs2: WEIGHT:MIME:GLOB[:FLAGS] */
            *third = 0;
            glob = third + 1;
            mime = g_strstrip(second);
            fourth = strchr(glob, ':');
            if (fourth)
                *fourth = 0;
            char *end;
            long value = strtol(line, &end, 10);
            if (!*line || *end || value < 0 || value > 100)
                continue;
            weight = (int)value;
        }
        glob = g_strstrip(glob);
        if (glob[0] != '*' || glob[1] != '.')
            continue;
        glob += 2;
        if (!valid_extension(glob))
            continue;
        if (!*mime)
            continue;
        char *lower = g_ascii_strdown(glob, -1);
        char *ext = g_strconcat(".", lower, NULL);
        g_free(lower);
        Glob *old = g_hash_table_lookup(globs, ext);
        if (!old || weight > old->weight) {
            Glob *g = g_new0(Glob, 1);
            g->mime = g_strdup(mime);
            g->weight = weight;
            g_hash_table_replace(globs, ext, g);
        } else
            g_free(ext);
    }
    g_strfreev(lines);
    g_free(text);
}

static GHashTable *mime_globs(void)
{
    GHashTable *globs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)glob_free);
    const char *const *dirs = g_get_system_data_dirs();
    GPtrArray *all = g_ptr_array_new();
    char *home = g_build_filename(g_get_user_data_dir(), "mime", NULL);

    g_ptr_array_add(all, home);
    for (size_t i = 0; dirs && dirs[i]; i++)
        g_ptr_array_add(all, g_build_filename(dirs[i], "mime", NULL));
    for (guint i = 0; i < all->len; i++) {
        char *globs2 = g_build_filename(all->pdata[i], "globs2", NULL);
        char *globs1 = g_build_filename(all->pdata[i], "globs", NULL);
        read_globs(globs2, globs);
        read_globs(globs1, globs);
        g_free(globs2);
        g_free(globs1);
    }
    for (guint i = 0; i < all->len; i++)
        g_free(all->pdata[i]);
    g_ptr_array_free(all, TRUE);
    return globs;
}

/* URI schemes with a Linux default: x-scheme-handler/NAME in the mimeapps
 * lists, in the order the desktop reads them (only the names are taken from
 * here; GIO gives the default application). */
static void read_schemes(const char *path, GHashTable *schemes)
{
    char *text = read_text(path);
    char **lines;
    bool defaults = false;

    if (!text)
        return;
    lines = g_strsplit_set(text, "\r\n", -1);
    for (char **l = lines; *l; l++) {
        char *line = g_strstrip(*l);
        if (!*line || *line == '#')
            continue;
        if (*line == '[') {
            defaults = !strcmp(line, "[Default Applications]");
            continue;
        }
        if (!defaults || strncmp(line, "x-scheme-handler/", 17))
            continue;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        char *scheme = g_strstrip(line + 17);
        if (!*scheme)
            continue;
        bool valid = true;
        for (const char *p = scheme; *p; p++)
            valid &= g_ascii_isalnum(*p) || *p == '+' || *p == '-' || *p == '.';
        if (valid)
            g_hash_table_add(schemes, g_ascii_strdown(scheme, -1));
    }
    g_strfreev(lines);
    g_free(text);
}

static GHashTable *linux_uri_schemes(void)
{
    GHashTable *schemes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    char *path = g_build_filename(g_get_user_config_dir(), "mimeapps.list", NULL);
    read_schemes(path, schemes);
    g_free(path);
    const char *const *configs = g_get_system_config_dirs();
    for (size_t i = 0; configs && configs[i]; i++) {
        path = g_build_filename(configs[i], "mimeapps.list", NULL);
        read_schemes(path, schemes);
        g_free(path);
    }
    char *apps = g_build_filename(g_get_user_data_dir(), "applications/mimeapps.list", NULL);
    read_schemes(apps, schemes);
    g_free(apps);
    const char *const *dirs = g_get_system_data_dirs();
    for (size_t i = 0; dirs && dirs[i]; i++) {
        apps = g_build_filename(dirs[i], "applications/mimeapps.list", NULL);
        read_schemes(apps, schemes);
        g_free(apps);
    }
    return schemes;
}

/* Registry ------------------------------------------------------------------- */

static char *reg_string(const char *value)
{
    GString *out = g_string_new("\"");

    for (const char *p = value; *p; p++) {
        if (*p == '\\' || *p == '"')
            g_string_append_c(out, '\\');
        g_string_append_c(out, *p);
    }
    g_string_append_c(out, '"');
    return g_string_free(out, FALSE);
}

static void line(GString *out, const char *text)
{
    g_string_append(out, text);
    g_string_append(out, "\r\n");
}

static void key_start(GString *out, const char *key)
{
    g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s]\r\n", key);
}

static void value_line(GString *out, const char *name, const char *value)
{
    char *quoted = reg_string(value);

    if (!strcmp(name, "@"))
        g_string_append_printf(out, "@=%s\r\n", quoted);
    else
        g_string_append_printf(out, "\"%s\"=%s\r\n", name, quoted);
    g_free(quoted);
}

/* The default extensions' classes: ".ext" -> class. User's own choices win
 * over the system's. */
static GHashTable *existing_classes(const char *prefix)
{
    GHashTable *classes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    const char *prefix_key = "software\\classes\\";

    for (int pass = 0; pass < 2; pass++) {
        char *hive = g_build_filename(prefix, pass ? "user.reg" : "system.reg", NULL);
        GPtrArray *keys = reg_read(hive, "Software\\Classes", true);
        for (guint i = 0; keys && i < keys->len; i++) {
            RegKey *key = keys->pdata[i];
            const char *name = key->name;
            if (!g_str_has_prefix(name, prefix_key))
                continue;
            name += strlen(prefix_key);
            if (*name != '.' || strchr(name, '\\'))
                continue;
            const RegValue *v = g_hash_table_lookup(key->values, "");
            if (v && v->type == REG_STRING_V && *v->string)
                g_hash_table_replace(classes, g_strdup(name), g_strdup(v->string));
        }
        reg_keys_free(keys);
        g_free(hive);
    }
    return classes;
}

static const char *existing_class(GHashTable *classes, const char *ext)
{
    const char *value = g_hash_table_lookup(classes, ext);
    return value ? value : "";
}

/* KEY's default, "shell" and "DefaultIcon" values from the prefix, the
 * user's own first. */
static void existing_values(const char *prefix, const char *key, char **default_value, char **shell,
                            char **icon)
{
    for (int pass = 0; pass < 2; pass++) {
        char *hive = g_build_filename(prefix, pass ? "user.reg" : "system.reg", NULL);
        GPtrArray *keys = reg_read(hive, key, false);
        for (guint i = 0; keys && i < keys->len; i++) {
            RegKey *rk = keys->pdata[i];
            const RegValue *v;
            if (!*default_value && (v = g_hash_table_lookup(rk->values, "")) && v->type == REG_STRING_V)
                *default_value = g_strdup(v->string);
            if (!*shell && (v = g_hash_table_lookup(rk->values, "shell")) && v->type == REG_STRING_V)
                *shell = g_strdup(v->string);
            if (!*icon && (v = g_hash_table_lookup(rk->values, "defaulticon")) && v->type == REG_STRING_V)
                *icon = g_strdup(v->string);
        }
        reg_keys_free(keys);
        g_free(hive);
    }
    if (!*default_value)
        *default_value = g_strdup("");
    if (!*shell)
        *shell = g_strdup("");
    if (!*icon)
        *icon = g_strdup("");
}

/* Windows associations -> Linux ---------------------------------------------- */

typedef struct {
    char *ext, *class_name, *command, *name, *mime;
    bool ours;             /* the class is one of this program's Linux wrappers */
} WinAssoc;

static void win_assoc_free(WinAssoc *a)
{
    g_free(a->ext);
    g_free(a->class_name);
    g_free(a->command);
    g_free(a->name);
    g_free(a->mime);
    g_free(a);
}

static void values_map_free(gpointer values)
{
    g_hash_table_destroy(values);
}

/* Every key under HKEY_CLASSES_ROOT in the prefix, with its string values:
 * lower-case key path -> (lower-case value name -> value). User's own keys win
 * over the system's. */
static GHashTable *all_class_values(const char *prefix)
{
    GHashTable *classes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, values_map_free);

    for (int pass = 0; pass < 2; pass++) {
        char *hive = g_build_filename(prefix, pass ? "user.reg" : "system.reg", NULL);
        GPtrArray *keys = reg_read(hive, "Software\\Classes", true);
        for (guint i = 0; keys && i < keys->len; i++) {
            RegKey *key = keys->pdata[i];
            GHashTable *values = string_map();
            GHashTableIter it;
            gpointer name, value;
            g_hash_table_iter_init(&it, key->values);
            while (g_hash_table_iter_next(&it, &name, &value)) {
                RegValue *v = value;
                if (v->type == REG_STRING_V)
                    g_hash_table_replace(values, g_strdup(name), g_strdup(v->string));
            }
            g_hash_table_replace(classes, g_strdup(key->name), values);
        }
        reg_keys_free(keys);
        g_free(hive);
    }
    return classes;
}

static const char *class_value(GHashTable *classes, const char *key, const char *name)
{
    GHashTable *values = g_hash_table_lookup(classes, key);
    return values ? g_hash_table_lookup(values, name) : NULL;
}

/* The program named first in a Windows shell command, without its path and
 * ".exe" (for a desktop entry's Name). */
static char *command_program(const char *command)
{
    const char *start = command, *end;
    char *path, *base;
    size_t length;

    while (*start == ' ' || *start == '\t')
        start++;
    if (*start == '"') {
        start++;
        end = strchr(start, '"');
    } else
        end = strpbrk(start, " \t");
    path = g_strndup(start, end ? (gsize)(end - start) : strlen(start));
    base = g_path_get_basename(path);
    g_free(path);
    length = strlen(base);
    if (length > 4 && !g_ascii_strcasecmp(base + length - 4, ".exe"))
        base[length - 4] = 0;
    return base;
}

/* The file associations of the prefix's Windows registry, by extension. A
 * class of this program means Linux owns the extension; the class it replaced
 * (STATE->previous) names the Windows association. */
static GHashTable *windows_associations(GHashTable *existing, State *state, GHashTable *values)
{
    GHashTable *result = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)win_assoc_free);
    GPtrArray *exts = sorted_keys(existing);

    for (guint i = 0; i < exts->len; i++) {
        const char *ext = exts->pdata[i];
        const char *class_name = existing_class(existing, ext);
        bool ours = !g_ascii_strncasecmp(class_name, "Win4Wine.", 9);
        const char *source = class_name;

        if (ours) {
            source = g_hash_table_lookup(state->previous, ext);
            if (!source)
                continue;
        }
        if (!*source)
            continue;
        char *class_lower = g_ascii_strdown(source, -1);
        char *class_key = g_strdup_printf("software\\classes\\%s", class_lower);
        char *command_key = g_strdup_printf("%s\\shell\\open\\command", class_key);
        const char *command = class_value(values, command_key, "");
        if (!command || !*command) {
            g_free(command_key);
            g_free(class_key);
            g_free(class_lower);
            continue;
        }
        WinAssoc *a = g_new0(WinAssoc, 1);
        a->ext = g_strdup(ext);
        a->class_name = g_strdup(source);
        a->command = g_strdup(command);
        a->ours = ours;
        const char *friendly = class_value(values, class_key, "");
        char *program = command_program(command);
        a->name = g_strdup(friendly && *friendly ? friendly : (program && *program ? program : ext + 1));
        g_free(program);
        char *ext_key = g_strdup_printf("software\\classes\\%s", ext);
        const char *content = class_value(values, ext_key, "content type");
        if (content && strchr(content, '/'))
            a->mime = g_ascii_strdown(content, -1);
        g_free(ext_key);
        g_free(command_key);
        g_free(class_key);
        g_free(class_lower);
        g_hash_table_replace(result, g_strdup(ext), a);
    }
    g_ptr_array_free(exts, TRUE);
    return result;
}

/* The URI protocol classes of the Windows registry: a class under
 * HKEY_CLASSES_ROOT with "URL Protocol" and shell\open\command. Schemes this
 * program registered (STATE->protocols) are marked ours. */
static GHashTable *windows_protocols(GHashTable *values, State *state)
{
    GHashTable *result = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)win_assoc_free);
    GHashTableIter it;
    gpointer key, value;
    const char *prefix = "software\\classes\\";

    g_hash_table_iter_init(&it, values);
    while (g_hash_table_iter_next(&it, &key, &value)) {
        const char *name = key;
        if (!g_str_has_prefix(name, prefix))
            continue;
        const char *scheme = name + strlen(prefix);
        if (!*scheme || *scheme == '.' || strchr(scheme, '\\'))
            continue;
        GHashTable *class_values = value;
        if (!g_hash_table_contains(class_values, "url protocol"))
            continue;
        char *command_key = g_strdup_printf("%s\\shell\\open\\command", name);
        const char *command = class_value(values, command_key, "");
        WinAssoc *a = g_new0(WinAssoc, 1);
        a->ext = g_strdup(scheme);
        a->class_name = g_strdup(scheme);
        a->command = g_strdup(command ? command : "");
        a->ours = state && g_hash_table_contains(state->protocols, scheme);
        const char *friendly = class_value(values, name, "");
        char *program = command_program(a->command);
        a->name = g_strdup(friendly && *friendly ? friendly : (program && *program ? program : scheme));
        a->mime = g_strdup_printf("x-scheme-handler/%s", scheme);
        g_free(program);
        g_free(command_key);
        g_hash_table_replace(result, g_strdup(scheme), a);
    }
    return result;
}

static char *mirror_part(const char *ext)
{
    GString *out = g_string_new(NULL);

    for (const char *p = ext + (*ext == '.'); *p; p++)
        g_string_append_c(out, (g_ascii_isalnum(*p) || strchr("._-", *p)) ? *p : '_');
    if (!out->len)
        g_string_append_c(out, '_');
    return g_string_free(out, FALSE);
}

static char *mirror_desktop_path(const char *ext)
{
    char *part = mirror_part(ext);
    char *name = g_strdup_printf("win4wine-extension-%s.desktop", part);
    char *path = g_build_filename(g_get_user_data_dir(), "applications", name, NULL);
    g_free(name);
    g_free(part);
    return path;
}

static char *mirror_mime_path(const char *ext)
{
    char *part = mirror_part(ext);
    char *name = g_strdup_printf("x-win4wine-extension-%s.xml", part);
    char *path = g_build_filename(g_get_user_data_dir(), "mime/packages", name, NULL);
    g_free(name);
    g_free(part);
    return path;
}

static char *mirror_uri_path(const char *scheme)
{
    char *part = mirror_part(scheme);
    char *name = g_strdup_printf("win4wine-uri-%s.desktop", part);
    char *path = g_build_filename(g_get_user_data_dir(), "applications", name, NULL);
    g_free(name);
    g_free(part);
    return path;
}

/* TEXT as one argument of a desktop entry's Exec key. */
static char *desktop_quote(const char *text)
{
    GString *out = g_string_new("\"");

    for (const char *p = text; *p; p++) {
        if (*p == '%')
            g_string_append(out, "%%");
        else {
            if (strchr("\"`$\\", *p))
                g_string_append_c(out, '\\');
            g_string_append_c(out, *p);
        }
    }
    g_string_append_c(out, '"');
    return g_string_free(out, FALSE);
}

static char *xml_escape(const char *text)
{
    GString *out = g_string_new(NULL);

    for (const char *p = text; *p; p++)
        switch (*p) {
        case '&': g_string_append(out, "&amp;"); break;
        case '<': g_string_append(out, "&lt;"); break;
        case '>': g_string_append(out, "&gt;"); break;
        case '"': g_string_append(out, "&quot;"); break;
        case '\'': g_string_append(out, "&apos;"); break;
        default: g_string_append_c(out, *p); break;
        }
    return g_string_free(out, FALSE);
}

static bool write_changed(const char *path, const char *text)
{
    char *old = read_text(path);
    bool changed = !old || strcmp(old, text);
    g_free(old);
    if (changed) {
        char *directory = g_path_get_dirname(path);
        g_mkdir_with_parents(directory, 0777);
        g_free(directory);
        if (!write_atomic(path, text, NULL)) {
            fprintf(stderr, "file-associations: cannot write %s\n", path);
            return false;
        }
    }
    return changed;
}

/* The Unix path of the Wine program, for the desktop entry's Exec. */
static char *wine_program(const char *wine)
{
    char *resolved = realpath(wine, NULL);

    if (resolved)
        return resolved;
    return strchr(wine, '/') ? g_strdup(wine) : which(wine);
}

/* Create the Linux desktop entry (and MIME type, when Linux does not know the
 * extension) for Windows association A. */
static bool write_linux_mirror(const char *prefix, const char *wine, GHashTable *globs, WinAssoc *a,
                               bool *mime_changed)
{
    Glob *glob = g_hash_table_lookup(globs, a->ext);
    char *part = mirror_part(a->ext), *custom = g_strdup_printf("application/x-win4wine-extension-%s", part);
    const char *mime = glob && glob->mime ? glob->mime : (a->mime && *a->mime ? a->mime : custom);
    bool custom_type = !(glob && glob->mime) && !(a->mime && *a->mime);
    char *desktop = mirror_desktop_path(a->ext), *package = mirror_mime_path(a->ext);
    char *wine_path = wine_program(wine), *prefix_arg = g_strdup_printf("WINEPREFIX=%s", prefix);
    char *prefix_quoted = desktop_quote(prefix_arg), *wine_quoted = NULL;
    char *class_quoted = desktop_quote(a->class_name), *name = NULL, *text = NULL;
    bool changed = false;
    GString *out;

    if (!wine_path) {
        fprintf(stderr, "file-associations: cannot find %s\n", wine);
        goto done;
    }
    wine_quoted = desktop_quote(wine_path);
    name = g_strdup_printf("%s (Wine)", a->name && *a->name ? a->name : a->ext + 1);
    out = g_string_new(NULL);
    g_string_append(out, "[Desktop Entry]\nType=Application\n");
    g_string_append_printf(out, "Name=%s\n", name);
    g_string_append_printf(out, "MimeType=%s;\n", mime);
    g_string_append_printf(out, "Exec=env %s %s start /ProgIDOpen %s %%f\n", prefix_quoted, wine_quoted,
                           class_quoted);
    g_string_append(out, "NoDisplay=true\nStartupNotify=true\n");
    g_string_append_printf(out, "X-Win4Wine-Mirror=true\nX-Win4Wine-Extension=%s\n", a->ext);
    g_string_append(out, "Icon=application-x-executable\n");
    text = g_string_free(out, FALSE);
    changed |= write_changed(desktop, text);
    g_free(text);

    if (custom_type) {
        char *type = xml_escape(mime), *comment = xml_escape(name), *pattern = xml_escape(a->ext);
        out = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                           "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n");
        g_string_append_printf(out, "  <mime-type type=\"%s\">\n"
                                    "    <comment>%s</comment>\n"
                                    "    <glob pattern=\"*%s\"/>\n"
                                    "  </mime-type>\n</mime-info>\n", type, comment, pattern);
        text = g_string_free(out, FALSE);
        changed |= write_changed(package, text);
        if (changed)
            *mime_changed = true;
        g_free(text);
        g_free(type);
        g_free(comment);
        g_free(pattern);
    } else if (is_file(package)) {
        unlink(package);
        *mime_changed = true;
    }

    GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(desktop);
    if (info) {
        GError *error = NULL;
        if (!g_app_info_set_as_default_for_type(G_APP_INFO(info), mime, &error)) {
            fprintf(stderr, "file-associations: %s: %s\n", mime, error->message);
            g_error_free(error);
        }
        g_object_unref(info);
    } else
        fprintf(stderr, "file-associations: cannot read %s\n", desktop);

done:
    g_free(wine_path);
    g_free(prefix_arg);
    g_free(prefix_quoted);
    g_free(wine_quoted);
    g_free(class_quoted);
    g_free(name);
    g_free(desktop);
    g_free(package);
    g_free(custom);
    g_free(part);
    return changed;
}

/* Create the Linux desktop entry for Windows URI association A. */
static bool write_linux_uri_mirror(const char *prefix, const char *wine, WinAssoc *a)
{
    char *desktop = mirror_uri_path(a->ext);
    char *wine_path = wine_program(wine), *prefix_arg = g_strdup_printf("WINEPREFIX=%s", prefix);
    char *prefix_quoted = desktop_quote(prefix_arg), *wine_quoted = NULL;
    char *name = NULL, *text = NULL;
    bool changed = false;
    GString *out;

    if (!wine_path) {
        fprintf(stderr, "file-associations: cannot find %s\n", wine);
        goto done;
    }
    wine_quoted = desktop_quote(wine_path);
    name = g_strdup_printf("%s (Wine)", a->name && *a->name ? a->name : a->ext);
    out = g_string_new(NULL);
    g_string_append(out, "[Desktop Entry]\nType=Application\n");
    g_string_append_printf(out, "Name=%s\n", name);
    g_string_append_printf(out, "MimeType=%s;\n", a->mime);
    g_string_append_printf(out, "Exec=env %s %s start %%u\n", prefix_quoted, wine_quoted);
    g_string_append(out, "NoDisplay=true\nStartupNotify=true\n");
    g_string_append_printf(out, "X-Win4Wine-Mirror=true\nX-Win4Wine-URI=%s\n", a->ext);
    g_string_append(out, "Icon=application-x-executable\n");
    text = g_string_free(out, FALSE);
    changed = write_changed(desktop, text);
    g_free(text);

    GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(desktop);
    if (info) {
        GError *error = NULL;
        if (!g_app_info_set_as_default_for_type(G_APP_INFO(info), a->mime, &error)) {
            fprintf(stderr, "file-associations: %s: %s\n", a->mime, error->message);
            g_error_free(error);
        }
        g_object_unref(info);
    } else
        fprintf(stderr, "file-associations: cannot read %s\n", desktop);

done:
    g_free(wine_path);
    g_free(prefix_arg);
    g_free(prefix_quoted);
    g_free(wine_quoted);
    g_free(name);
    g_free(desktop);
    return changed;
}

static void update_databases(void)
{
    char *mime = g_build_filename(g_get_user_data_dir(), "mime", NULL);
    char *apps = g_build_filename(g_get_user_data_dir(), "applications", NULL);
    char *program = which("update-mime-database");

    if (program) {
        char *argv[] = { program, mime, NULL };
        g_mkdir_with_parents(mime, 0777);
        run_command(argv, NULL, NULL, true, 60);
    }
    g_free(program);
    program = which("update-desktop-database");
    if (program) {
        char *argv[] = { program, apps, NULL };
        g_mkdir_with_parents(apps, 0777);
        run_command(argv, NULL, NULL, true, 60);
    }
    g_free(program);
    g_free(apps);
    g_free(mime);
}

/* Delete the mirror files of extensions that no longer have a Windows
 * association. KEEP has the extensions whose files stay. */
static bool remove_stale_mirrors(GHashTable *keep)
{
    char *apps = g_build_filename(g_get_user_data_dir(), "applications", NULL);
    GDir *dir = g_dir_open(apps, 0, NULL);
    const char *name;
    bool changed = false;

    while (dir && (name = g_dir_read_name(dir))) {
        if (!g_str_has_prefix(name, "win4wine-extension-") || !g_str_has_suffix(name, ".desktop"))
            continue;
        char *path = g_build_filename(apps, name, NULL);
        char *text = read_text(path);
        char *line = text ? strstr(text, "X-Win4Wine-Extension=") : NULL;
        if (line && !strncmp(text, "[Desktop Entry]", 15) && strstr(text, "X-Win4Wine-Mirror=true")) {
            line += strlen("X-Win4Wine-Extension=");
            char *end = strpbrk(line, "\r\n");
            char *ext = g_strndup(line, end ? (gsize)(end - line) : strlen(line));
            if (!g_hash_table_contains(keep, ext)) {
                unlink(path);
                char *package = mirror_mime_path(ext);
                unlink(package);
                g_free(package);
                changed = true;
            }
            g_free(ext);
        }
        g_free(text);
        g_free(path);
    }
    if (dir)
        g_dir_close(dir);
    g_free(apps);
    return changed;
}

/* Delete the URI mirror entries of schemes that no longer have a Windows
 * protocol association. */
static bool remove_stale_uri_mirrors(GHashTable *keep)
{
    char *apps = g_build_filename(g_get_user_data_dir(), "applications", NULL);
    GDir *dir = g_dir_open(apps, 0, NULL);
    const char *name;
    bool changed = false;

    while (dir && (name = g_dir_read_name(dir))) {
        if (!g_str_has_prefix(name, "win4wine-uri-") || !g_str_has_suffix(name, ".desktop"))
            continue;
        char *path = g_build_filename(apps, name, NULL);
        char *text = read_text(path);
        char *line = text ? strstr(text, "X-Win4Wine-URI=") : NULL;
        if (line && !strncmp(text, "[Desktop Entry]", 15) && strstr(text, "X-Win4Wine-Mirror=true")) {
            line += strlen("X-Win4Wine-URI=");
            char *end = strpbrk(line, "\r\n");
            char *scheme = g_strndup(line, end ? (gsize)(end - line) : strlen(line));
            if (!g_hash_table_contains(keep, scheme)) {
                unlink(path);
                changed = true;
            }
            g_free(scheme);
        }
        g_free(text);
        g_free(path);
    }
    if (dir)
        g_dir_close(dir);
    g_free(apps);
    return changed;
}

/* Give Windows' URI protocol associations to Linux. */
static bool sync_windows_uris_to_linux(const char *prefix, const char *wine, GHashTable *windows)
{
    GHashTable *keep = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GPtrArray *schemes = sorted_keys(windows);
    bool changed = false;

    for (guint i = 0; i < schemes->len; i++) {
        const char *scheme = schemes->pdata[i];
        WinAssoc *a = g_hash_table_lookup(windows, scheme);
        if (a->ours || !*a->command || !g_ascii_strcasecmp(scheme, "file") ||
            !g_ascii_strcasecmp(scheme, "javascript") || !g_ascii_strcasecmp(scheme, "data"))
            continue;
        GAppInfo *current = g_app_info_get_default_for_type(a->mime, FALSE);
        if (current) {
            const char *id = g_app_info_get_id(current);
            bool ours = id && (g_str_has_prefix(id, "win4wine-uri-") ||
                               g_str_has_prefix(id, "wine-protocol-"));
            g_object_unref(current);
            if (!ours)
                continue; /* the Linux desktop has its own handler */
        }
        changed |= write_linux_uri_mirror(prefix, wine, a);
        g_hash_table_add(keep, g_strdup(scheme));
    }
    changed |= remove_stale_uri_mirrors(keep);
    g_hash_table_destroy(keep);
    g_ptr_array_free(schemes, TRUE);
    if (changed)
        update_databases();
    return changed;
}

/* Give Windows' associations to Linux: a desktop entry for each extension
 * Windows associates, unless Linux already has an application of its own
 * there. Linux's own extensions keep their side (this also updates mirrors
 * after a Windows application changes its command). */
static bool sync_windows_to_linux(const char *prefix, const char *wine, GHashTable *globs,
                                  GHashTable *windows)
{
    GHashTable *keep = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GPtrArray *exts = sorted_keys(windows);
    bool changed = false, mime_changed = false;

    for (guint i = 0; i < exts->len; i++) {
        const char *ext = exts->pdata[i];
        WinAssoc *a = g_hash_table_lookup(windows, ext);
        bool ours = false;

        if (a->ours || protected_extension(ext + 1) || !g_ascii_strcasecmp(ext, ".desktop") ||
            !g_ascii_strcasecmp(ext, ".lnk"))
            continue;
        const Glob *glob = g_hash_table_lookup(globs, ext);
        const char *mime = glob && glob->mime ? glob->mime : (a->mime && *a->mime ? a->mime : NULL);
        GAppInfo *current = NULL;
        if (mime)
            current = g_app_info_get_default_for_type(mime, FALSE);
        else {
            char *part = mirror_part(ext);
            char *custom = g_strdup_printf("application/x-win4wine-extension-%s", part);
            current = g_app_info_get_default_for_type(custom, FALSE);
            g_free(custom);
            g_free(part);
        }
        if (current) {
            const char *id = g_app_info_get_id(current);
            ours = id && (g_str_has_prefix(id, "wine-extension-") ||
                          g_str_has_prefix(id, "win4wine-extension-"));
            g_object_unref(current);
            if (!ours)
                continue; /* the Linux desktop has its own application */
        }
        changed |= write_linux_mirror(prefix, wine, globs, a, &mime_changed);
        g_hash_table_add(keep, g_strdup(ext));
    }
    changed |= remove_stale_mirrors(keep);
    g_hash_table_destroy(keep);
    g_ptr_array_free(exts, TRUE);
    if (changed || mime_changed)
        update_databases();
    return changed || mime_changed;
}

/* Remove every Linux mirror this program made. */
static bool remove_linux_mirrors(void)
{
    GHashTable *keep = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    bool changed = remove_stale_mirrors(keep);
    changed |= remove_stale_uri_mirrors(keep);

    g_hash_table_destroy(keep);
    if (changed)
        update_databases();
    return changed;
}

/* Wine ---------------------------------------------------------------------- */

static char *bridge_dir(void)
{
    const char *dir = g_getenv("WIN4WINE_BRIDGE");
    return dir && *dir ? g_strdup(dir) : g_build_filename(checkout_root(), ".local/bridge", NULL);
}

static char **wine_env(const char *prefix)
{
    char **env = g_get_environ();
    env = g_environ_setenv(env, "WINEPREFIX", prefix, TRUE);
    env = g_environ_setenv(env, "WINEDEBUG", "-all", TRUE);
    env = g_environ_setenv(env, "WINEDLLOVERRIDES", "mscoree,mshtml=;winemenubuilder.exe=d", TRUE);
    return g_environ_unsetenv(env, "WINEARCH");
}

/* Import TEXT into both registry views: the 64-bit one (Windows 7's explorer)
 * and, where there is one, the 32-bit one (XP's, ReactOS's, Windows 2000's). */
static bool regedit(const char *prefix, const char *wine, const char *text)
{
    glong length;
    gunichar2 *utf16 = g_utf8_to_utf16(text, -1, NULL, &length, NULL);
    char *path = NULL;
    int fd = g_file_open_tmp("file-associations-XXXXXX.reg", &path, NULL);
    bool ok = fd >= 0 && utf16;

    if (ok) {
        static const unsigned char bom[] = { 0xff, 0xfe };
        ok = write(fd, bom, 2) == 2 &&
             write(fd, utf16, length * sizeof(gunichar2)) == (ssize_t)(length * sizeof(gunichar2));
    }
    if (fd >= 0)
        close(fd);
    g_free(utf16);
    if (!ok) {
        fprintf(stderr, "file-associations: cannot write a temporary .reg file\n");
        if (path)
            unlink(path);
        g_free(path);
        return false;
    }
    char *windows = windows_path(path);
    char *wow = g_build_filename(prefix, "drive_c/windows/syswow64/regedit.exe", NULL);
    const char *programs[] = { "regedit", is_file(wow) ? "C:\\windows\\syswow64\\regedit.exe" : NULL };
    char **env = wine_env(prefix);
    for (int i = 0; i < 2 && ok && programs[i]; i++) {
        char *argv[] = { (char *)wine, (char *)programs[i], "/S", windows, NULL };
        int status = run_command(argv, env, NULL, true, -1);
        if (status) {
            fprintf(stderr, "file-associations: %s %s failed (%d)\n", wine, programs[i], status);
            ok = false;
        }
    }
    g_strfreev(env);
    unlink(path);
    g_free(wow);
    g_free(windows);
    g_free(path);
    return ok;
}

/* Files --------------------------------------------------------------------- */

static bool same_contents(const char *a, const char *b);
static bool copy_file(const char *source, const char *target, mode_t mode);

static bool install_named(const char *bridge, const char *state, const char *source, const char *target,
                          mode_t mode)
{
    char *from = g_build_filename(bridge, source, NULL);
    char *to = g_build_filename(state, target, NULL);
    bool ok = (is_file(to) && same_contents(from, to)) || copy_file(from, to, mode);

    g_free(from);
    g_free(to);
    return ok;
}

/* A helper that an older bridge may not have: no reason to fail the whole
 * registration when it is absent. */
static void install_optional(const char *bridge, const char *state, const char *source, const char *target,
                             mode_t mode)
{
    char *from = g_build_filename(bridge, source, NULL);
    if (is_file(from) && !install_named(bridge, state, source, target, mode))
        fprintf(stderr, "file-associations: could not install %s\n", target);
    g_free(from);
}

static bool same_contents(const char *a, const char *b)
{
    char *x = NULL, *y = NULL;
    gsize nx, ny;
    bool same = g_file_get_contents(a, &x, &nx, NULL) && g_file_get_contents(b, &y, &ny, NULL) && nx == ny &&
                !memcmp(x, y, nx);
    g_free(x);
    g_free(y);
    return same;
}

static bool copy_file(const char *source, const char *target, mode_t mode)
{
    char *data, *temporary = g_strconcat(target, ".tmp", NULL);
    gsize length;
    GError *error = NULL;
    bool ok;

    if (!g_file_get_contents(source, &data, &length, &error)) {
        fprintf(stderr, "file-associations: %s: %s\n", source, error->message);
        g_error_free(error);
        g_free(temporary);
        return false;
    }
    /* A new inode: the program may be running from the old one. */
    ok = g_file_set_contents_full(temporary, data, length, G_FILE_SET_CONTENTS_NONE, mode, &error) &&
         rename(temporary, target) == 0;
    if (!ok) {
        fprintf(stderr, "file-associations: %s: %s\n", target,
                error ? error->message : strerror(errno));
        g_clear_error(&error);
        unlink(temporary);
    }
    g_free(temporary);
    g_free(data);
    return ok;
}

static bool install_file(const char *bridge, const char *state, const char *name, mode_t mode)
{
    char *source = g_build_filename(bridge, name, NULL);
    char *target = g_build_filename(state, name, NULL);
    bool ok = (is_file(target) && same_contents(source, target)) || copy_file(source, target, mode);

    g_free(source);
    g_free(target);
    return ok;
}

static char *application_class(const char *id)
{
    size_t length = strlen(id);
    GString *out = g_string_new(CLASS_PREFIX);
    char *stem = g_str_has_suffix(id, ".desktop") ? g_strndup(id, length - 8) : g_strdup(id);

    for (const char *p = stem; *p; p++)
        g_string_append_c(out, (g_ascii_isalnum(*p) || strchr("._-", *p)) ? *p : '_');
    g_free(stem);
    return g_string_free(out, FALSE);
}

static char *class_file_name(const char *class_name)
{
    GString *out = g_string_new(NULL);

    for (const char *p = class_name; *p; p++)
        g_string_append_c(out, (g_ascii_isalnum(*p) || strchr("._-", *p)) ? *p : '_');
    g_string_append(out, ".ico");
    return g_string_free(out, FALSE);
}

static FileClass *file_class_new(const char *class_name, const char *name, const char *icon_key, bool generic,
                                 bool desktop, const char *icons_dir)
{
    FileClass *c = g_new0(FileClass, 1);
    char *file = class_file_name(class_name);

    c->class_name = g_strdup(class_name);
    c->name = g_strdup(name && *name ? name : generic ? "Linux File" : "Linux Application");
    c->icon_key = g_strdup(icon_key ? icon_key : "");
    c->icon_file = g_build_filename(icons_dir, file, NULL);
    c->icon_windows = g_strdup_printf(WINDOWS_STATE "\\" ICONS "\\%s", file);
    c->generic = generic;
    c->desktop = desktop;
    g_free(file);
    return c;
}

static const char *perceived_type(const char *mime)
{
    if (!strncmp(mime, "text/", 5))
        return "text";
    if (!strncmp(mime, "image/", 6))
        return "image";
    if (!strncmp(mime, "audio/", 6))
        return "audio";
    if (!strncmp(mime, "video/", 6))
        return "video";
    return NULL;
}

/* The language's words, from the shell's marker. */
static char *language(const char *prefix)
{
    for (size_t i = 0; i < G_N_ELEMENTS(MARKERS); i++) {
        char *path = g_build_filename(prefix, MARKERS[i], NULL);
        Json *marker = json_read_file(path, NULL);
        g_free(path);
        if (!marker)
            continue;
        if (marker->type == J_OBJECT) {
            const char *lang = json_str(marker, "lang", NULL);
            if (!lang)
                lang = json_str(marker, "language", NULL);
            char *result = g_strdup(lang ? lang : "en");
            json_free(marker);
            return result;
        }
        json_free(marker);
    }
    return g_strdup("en");
}

static const Words *words_for(const char *lang)
{
    for (size_t i = 0; i < G_N_ELEMENTS(WORDS); i++)
        if (!strcmp(WORDS[i].lang, lang))
            return &WORDS[i];
    return &WORDS[0];
}

/* The registry text of the associations. STATE gives what to take back first;
 * GLOBS says the MIME type of each extension; CLASSES, EXTENSIONS and
 * PROTOCOLS are what to write. */
static char *registry_text(State *state, GHashTable *globs, GHashTable *classes, GHashTable *extensions,
                           GHashTable *protocols, const Words *words, const char *launcher)
{
    GString *out = g_string_new(NULL);
    GPtrArray *class_names = sorted_keys(classes), *ext_names = sorted_keys(extensions);
    GHashTable *now = g_hash_table_new(g_str_hash, g_str_equal);
    char *command = g_strdup_printf("\"%s\" --open \"%%1\"", launcher);
    char *open_with = g_strdup_printf("\"%s\\open-with.exe\" \"%%1\"", WINDOWS_STATE);
    char *generic_key = g_ascii_strdown(GENERIC_CLASS, -1);
    FileClass *generic = g_hash_table_lookup(classes, generic_key);

    line(out, "Windows Registry Editor Version 5.00");
    line(out, "");
    for (guint i = 0; i < class_names->len; i++)
        g_hash_table_add(now, class_names->pdata[i]);
    /* Classes that went away, and the extensions that pointed to them. */
    GPtrArray *old_classes = sorted_keys(state->classes);
    for (guint i = 0; i < old_classes->len; i++) {
        const char *old = old_classes->pdata[i];
        char *lower = g_ascii_strdown(old, -1);
        if (!g_hash_table_contains(now, lower))
            g_string_append_printf(out, "[-HKEY_CLASSES_ROOT\\%s]\r\n\r\n", old);
        g_free(lower);
    }
    g_ptr_array_free(old_classes, TRUE);
    g_hash_table_destroy(now);
    GPtrArray *old_exts = sorted_keys(state->extensions);
    for (guint i = 0; i < old_exts->len; i++) {
        const char *ext = old_exts->pdata[i];
        const char *old_class = g_hash_table_lookup(state->extensions, ext);
        const char *previous = g_hash_table_lookup(state->previous, ext);
        if (g_hash_table_contains(extensions, ext))
            continue;
        /* Only take back the extension when it still has our class: a program
         * or the user may have chosen another one since. */
        if (!old_class || g_ascii_strncasecmp(old_class, "Win4Wine.", 9))
            continue;
        key_start(out, ext);
        if (previous && *previous)
            value_line(out, "@", previous);
        else
            line(out, "@=-");
        line(out, "");
    }
    g_ptr_array_free(old_exts, TRUE);
    GPtrArray *old_protocols = sorted_keys(state->protocols);
    for (guint i = 0; i < old_protocols->len; i++) {
        const char *scheme = old_protocols->pdata[i];
        if (!g_hash_table_contains(protocols, scheme))
            g_string_append_printf(out, "[-HKEY_CLASSES_ROOT\\%s]\r\n\r\n", scheme);
    }
    g_ptr_array_free(old_protocols, TRUE);

    /* Files Windows does not know at all. */
    key_start(out, "Unknown");
    value_line(out, "@", words->file);
    line(out, "");
    key_start(out, "Unknown\\DefaultIcon");
    char *unknown_icon = g_strdup_printf("%s,0", generic ? generic->icon_windows : launcher);
    value_line(out, "@", unknown_icon);
    g_free(unknown_icon);
    line(out, "");
    key_start(out, "Unknown\\shell");
    line(out, "@=\"open\"");
    line(out, "");
    key_start(out, "Unknown\\shell\\open");
    value_line(out, "@", words->open_with);
    line(out, "");
    key_start(out, "Unknown\\shell\\open\\command");
    value_line(out, "@", command);
    line(out, "");

    /* The same item in every file's context menu, where Windows has its own
     * association. */
    key_start(out, "*\\shell\\LinuxOpen");
    value_line(out, "@", words->open_with);
    line(out, "");
    key_start(out, "*\\shell\\LinuxOpen\\command");
    value_line(out, "@", command);
    line(out, "");

    /* XP's Open With... */
    key_start(out, "*\\shell\\OpenWith");
    value_line(out, "@", "Open With...");
    line(out, "");
    key_start(out, "*\\shell\\OpenWith\\command");
    value_line(out, "@", open_with);
    line(out, "");
    key_start(out, "Unknown\\shell\\openas");
    value_line(out, "@", "Open With...");
    line(out, "");
    key_start(out, "Unknown\\shell\\openas\\command");
    value_line(out, "@", open_with);
    line(out, "");

    /* The .desktop shortcut's own icon (session/desktop-icon.c). */
    g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\CLSID\\%s]\r\n", DESKTOP_ICON_CLSID);
    value_line(out, "@", "Win4Wine desktop icon");
    line(out, "");
    g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\CLSID\\%s\\InprocServer32]\r\n", DESKTOP_ICON_CLSID);
    value_line(out, "@", DESKTOP_ICON_DLL);
    line(out, "\"ThreadingModel\"=\"Apartment\"");
    line(out, "");
    g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\shellex\\IconHandler]\r\n", DESKTOP_CLASS);
    value_line(out, "@", DESKTOP_ICON_CLSID);
    line(out, "");
    line(out, "[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved]");
    value_line(out, DESKTOP_ICON_CLSID, "Win4Wine desktop icon");
    line(out, "");

    for (guint i = 0; i < class_names->len; i++) {
        const char *key = class_names->pdata[i];
        FileClass *c = g_hash_table_lookup(classes, key);
        key_start(out, c->class_name);
        value_line(out, "@", c->name);
        value_line(out, "FriendlyTypeName", c->name);
        if (c->desktop) {
            line(out, "\"IsShortcut\"=\"\"");
            line(out, "\"NeverShowExt\"=\"\"");
        }
        line(out, "");
        g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\DefaultIcon]\r\n", c->class_name);
        char *icon = g_strdup_printf("%s,0", c->icon_windows);
        value_line(out, "@", icon);
        g_free(icon);
        line(out, "");
        g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\shell]\r\n", c->class_name);
        line(out, "@=\"open\"");
        line(out, "");
        g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\shell\\open]\r\n", c->class_name);
        value_line(out, "@", words->open);
        line(out, "");
        g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\shell\\open\\command]\r\n", c->class_name);
        value_line(out, "@", command);
        line(out, "");
    }

    for (guint i = 0; i < ext_names->len; i++) {
        const char *ext = ext_names->pdata[i];
        FileClass *c = g_hash_table_lookup(extensions, ext);
        Glob *glob = g_hash_table_lookup(globs, ext);
        key_start(out, ext);
        value_line(out, "@", c->class_name);
        if (glob) {
            value_line(out, "Content Type", glob->mime);
            const char *perceived = perceived_type(glob->mime);
            if (perceived)
                value_line(out, "PerceivedType", perceived);
        } else if (!strcmp(ext, ".desktop"))
            value_line(out, "Content Type", "application/x-desktop");
        line(out, "");
    }

    GPtrArray *protocol_names = sorted_keys(protocols);
    for (guint i = 0; i < protocol_names->len; i++) {
        const char *scheme = protocol_names->pdata[i];
        Protocol *p = g_hash_table_lookup(protocols, scheme);
        key_start(out, p->scheme);
        value_line(out, "@", p->name);
        line(out, "\"URL Protocol\"=\"\"");
        line(out, "");
        g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\DefaultIcon]\r\n", p->scheme);
        char *icon = g_strdup_printf("%s,0", p->icon_windows);
        value_line(out, "@", icon);
        g_free(icon);
        line(out, "");
        g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\shell]\r\n", p->scheme);
        line(out, "@=\"open\"");
        line(out, "");
        g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\shell\\open]\r\n", p->scheme);
        value_line(out, "@", words->open);
        line(out, "");
        g_string_append_printf(out, "[HKEY_CLASSES_ROOT\\%s\\shell\\open\\command]\r\n", p->scheme);
        value_line(out, "@", command);
        line(out, "");
    }
    g_ptr_array_free(protocol_names, TRUE);
    g_ptr_array_free(ext_names, TRUE);
    g_ptr_array_free(class_names, TRUE);
    g_free(generic_key);
    g_free(open_with);
    g_free(command);
    return g_string_free(out, FALSE);
}

static char *remove_text(State *state)
{
    GString *out = g_string_new(NULL);
    GPtrArray *classes = sorted_keys(state->classes), *exts = sorted_keys(state->extensions);

    line(out, "Windows Registry Editor Version 5.00");
    line(out, "");
    for (guint i = 0; i < classes->len; i++)
        g_string_append_printf(out, "[-HKEY_CLASSES_ROOT\\%s]\r\n\r\n", (char *)classes->pdata[i]);
    GPtrArray *protocols = sorted_keys(state->protocols);
    for (guint i = 0; i < protocols->len; i++)
        g_string_append_printf(out, "[-HKEY_CLASSES_ROOT\\%s]\r\n\r\n", (char *)protocols->pdata[i]);
    g_ptr_array_free(protocols, TRUE);
    /* The shortcut class is static, even when no state was written. */
    line(out, "[-HKEY_CLASSES_ROOT\\" DESKTOP_CLASS "]");
    line(out, "");
    line(out, "[-HKEY_CLASSES_ROOT\\" GENERIC_CLASS "]");
    line(out, "");
    g_string_append_printf(out, "[-HKEY_CLASSES_ROOT\\CLSID\\%s]\r\n", DESKTOP_ICON_CLSID);
    line(out, "");
    line(out, "[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved]");
    line(out, "\"" DESKTOP_ICON_CLSID "\"=-");
    line(out, "");
    for (guint i = 0; i < exts->len; i++) {
        const char *ext = exts->pdata[i];
        const char *old_class = g_hash_table_lookup(state->extensions, ext);
        const char *previous = g_hash_table_lookup(state->previous, ext);
        if (!old_class || g_ascii_strncasecmp(old_class, "Win4Wine.", 9))
            continue;
        key_start(out, ext);
        if (previous && *previous)
            value_line(out, "@", previous);
        else
            line(out, "@=-");
        line(out, "");
    }
    if (state->desktop_previous) {
        key_start(out, ".desktop");
        if (*state->desktop_previous)
            value_line(out, "@", state->desktop_previous);
        else
            line(out, "@=-");
        line(out, "");
    }
    line(out, "[-HKEY_CLASSES_ROOT\\*\\shell\\LinuxOpen]");
    line(out, "");
    line(out, "[-HKEY_CLASSES_ROOT\\*\\shell\\OpenWith]");
    line(out, "");
    line(out, "[-HKEY_CLASSES_ROOT\\Unknown\\shell\\openas]");
    line(out, "");
    if (state->valid) {
        line(out, "[-HKEY_CLASSES_ROOT\\Unknown\\shell\\open]");
        line(out, "");
        key_start(out, "Unknown");
        if (state->unknown_type && *state->unknown_type)
            value_line(out, "@", state->unknown_type);
        else
            line(out, "@=-");
        line(out, "");
        key_start(out, "Unknown\\shell");
        if (state->unknown_shell && *state->unknown_shell)
            value_line(out, "@", state->unknown_shell);
        else
            line(out, "@=-");
        line(out, "");
        key_start(out, "Unknown\\DefaultIcon");
        if (state->unknown_icon && *state->unknown_icon)
            value_line(out, "@", state->unknown_icon);
        else
            line(out, "@=-");
        line(out, "");
    }
    g_ptr_array_free(classes, TRUE);
    g_ptr_array_free(exts, TRUE);
    return g_string_free(out, FALSE);
}

/* The classes and extensions for the current MIME database. */
static Protocol *protocol_new(const char *scheme, const char *name)
{
    Protocol *p = g_new0(Protocol, 1);

    p->scheme = g_strdup(scheme);
    p->name = g_strdup(name && *name ? name : scheme);
    p->icon_windows = g_strdup(LAUNCHER);
    return p;
}

static void wanted(const char *prefix, GHashTable *globs, GHashTable *existing, GHashTable *classes,
                   GHashTable *extensions, GHashTable *protocols, GHashTable *win_protocols, State *state,
                   bool prefer_linux, const char *icons_dir)
{
    GPtrArray *exts = sorted_keys(globs);
    char *generic_key = g_strdup("application-x-desktop");
    FileClass *generic = file_class_new(GENERIC_CLASS, "Linux File", generic_key, true, false, icons_dir);
    FileClass *desktop = file_class_new(DESKTOP_CLASS, "Linux Application", "application-x-desktop", false,
                                        true, icons_dir);
    const char *desktop_current = existing_class(existing, ".desktop");
    bool desktop_ours = !g_ascii_strncasecmp(desktop_current, "Win4Wine.", 9);
    (void)prefix;

    g_hash_table_replace(classes, g_ascii_strdown(GENERIC_CLASS, -1), generic);
    g_hash_table_replace(classes, g_ascii_strdown(DESKTOP_CLASS, -1), desktop);
    g_hash_table_replace(extensions, g_strdup(".desktop"), desktop);
    if (!state->desktop_previous) {
        const char *old = g_hash_table_lookup(state->previous, ".desktop");
        state->desktop_previous = g_strdup(desktop_ours ? (old ? old : "") : desktop_current);
    }
    g_free(generic_key);

    for (guint i = 0; i < exts->len; i++) {
        const char *ext = exts->pdata[i];
        const char *bare = ext + 1;
        Glob *glob = g_hash_table_lookup(globs, ext);
        const char *current = existing_class(existing, ext);
        bool ours = !g_ascii_strncasecmp(current, "Win4Wine.", 9);
        const char *old_previous = g_hash_table_lookup(state->previous, ext);

        if (!g_ascii_strcasecmp(bare, "desktop") || protected_extension(bare))
            continue;
        if (*current && !ours && !prefer_linux)
            continue;
        GAppInfo *app = default_application(glob->mime);
        if (!app)
            continue;
        const char *id = g_app_info_get_id(app);
        char *class_name = application_class(id ? id : glob->mime);
        char *lower = g_ascii_strdown(class_name, -1);
        FileClass *c = g_hash_table_lookup(classes, lower);
        if (!c) {
            char *icon = application_icon(app);
            const char *display = g_app_info_get_display_name(app);
            if (!display || !*display)
                display = g_app_info_get_name(app);
            c = file_class_new(class_name, display && *display ? display : class_name, icon, false, false,
                               icons_dir);
            g_hash_table_replace(classes, g_strdup(lower), c);
            g_free(icon);
        }
        g_hash_table_replace(extensions, g_strdup(ext), c);
        /* Across runs, the class before this program: a user's own choice is
         * restored when the extension goes away. */
        g_hash_table_replace(state->previous, g_strdup(ext),
                             g_strdup(ours ? (old_previous ? old_previous : "") : current));
        g_free(lower);
        g_free(class_name);
        g_object_unref(app);
    }
    g_ptr_array_free(exts, TRUE);

    /* URI schemes: x-scheme-handler/NAME in the Linux mimeapps lists. */
    GHashTable *schemes = linux_uri_schemes();
    GPtrArray *scheme_names = sorted_keys(schemes);
    for (guint i = 0; i < scheme_names->len; i++) {
        const char *scheme = scheme_names->pdata[i];
        if (!g_ascii_strcasecmp(scheme, "file") || !g_ascii_strcasecmp(scheme, "javascript") ||
            !g_ascii_strcasecmp(scheme, "data"))
            continue;
        WinAssoc *windows = win_protocols ? g_hash_table_lookup(win_protocols, scheme) : NULL;
        if (windows && *windows->command && !windows->ours && !prefer_linux)
            continue;
        char *mime = g_strdup_printf("x-scheme-handler/%s", scheme);
        GAppInfo *app = default_application(mime);
        g_free(mime);
        if (!app)
            continue;
        const char *display = g_app_info_get_display_name(app);
        if (!display || !*display)
            display = g_app_info_get_name(app);
        Protocol *p = protocol_new(scheme, display);
        g_hash_table_replace(protocols, g_strdup(scheme), p);
        g_object_unref(app);
    }
    g_ptr_array_free(scheme_names, TRUE);
    g_hash_table_destroy(schemes);
}

/* Whether CLASS's DefaultIcon has a file (the launcher stands in when the
 * theme has no icon this program could convert). */
static bool icon_present(const FileClass *c)
{
    return !g_strcmp0(c->icon_windows, LAUNCHER) || is_file(c->icon_file);
}

/* Write the .ico files that are missing or made from another icon. */
static void install_icons(const char *state_dir, GHashTable *classes, State *state, bool print)
{
    char *linux_apps = g_build_filename(bridge_dir(), "linux-apps", NULL);
    GPtrArray *names = sorted_keys(classes);

    (void)state_dir;
    if (!print && !is_executable(linux_apps)) {
        fprintf(stderr, "file-associations: %s is not built; no icons\n", linux_apps);
        g_free(linux_apps);
        linux_apps = NULL;
    }
    for (guint i = 0; i < names->len; i++) {
        const char *key = names->pdata[i];
        FileClass *c = g_hash_table_lookup(classes, key);
        const char *old_key = g_hash_table_lookup(state->icon_keys, key);
        bool made = is_file(c->icon_file) && !g_strcmp0(old_key, c->icon_key);
        if (print || (made && icon_present(c)))
            continue;
        if (linux_apps && !made && c->icon_key && *c->icon_key) {
            char *argv[] = { linux_apps, "--icon", c->icon_key, c->icon_file, NULL };
            made = run_command(argv, NULL, NULL, true, 60) == 0 && is_file(c->icon_file);
        }
        if (!print && !made) {
            fprintf(stderr, "file-associations: no icon for %s (%s)\n", c->class_name, c->icon_key);
            g_free(c->icon_windows);
            c->icon_windows = g_strdup(LAUNCHER);
        }
    }
    g_ptr_array_free(names, TRUE);
    g_free(linux_apps);
}

/* State --------------------------------------------------------------------- */

static void json_string(GString *out, const char *text)
{
    char *quoted = NULL;
    GString *tmp = g_string_new(NULL);
    json_quote(tmp, text ? text : "");
    quoted = g_string_free(tmp, FALSE);
    g_string_append(out, quoted);
    g_free(quoted);
}

static bool state_save(const char *path, const char *temporary, State *state, GHashTable *classes,
                       GHashTable *extensions, GHashTable *protocols, const char *registry)
{
    GString *out = g_string_new("{\n \"version\": ");
    g_string_append_printf(out, "%d,\n \"registry\": ", VERSION);
    json_string(out, registry);
    g_string_append(out, ",\n \"classes\": [");
    GPtrArray *names = sorted_keys(classes);
    for (guint i = 0; i < names->len; i++) {
        FileClass *c = g_hash_table_lookup(classes, names->pdata[i]);
        g_string_append(out, i ? ",\n  " : "\n  ");
        json_string(out, c->class_name);
    }
    g_string_append(out, names->len ? "\n ],\n \"extensions\": {" : "],\n \"extensions\": {");
    g_ptr_array_free(names, TRUE);
    GPtrArray *exts = sorted_keys(extensions);
    for (guint i = 0; i < exts->len; i++) {
        const char *ext = exts->pdata[i];
        FileClass *c = g_hash_table_lookup(extensions, ext);
        g_string_append(out, i ? ",\n  " : "\n  ");
        json_string(out, ext);
        g_string_append(out, ": ");
        json_string(out, c->class_name);
    }
    g_string_append(out, exts->len ? "\n },\n \"protocols\": [" : "},\n \"protocols\": [");
    GPtrArray *scheme_names = sorted_keys(protocols);
    for (guint i = 0; i < scheme_names->len; i++) {
        g_string_append(out, i ? ",\n  " : "\n  ");
        json_string(out, scheme_names->pdata[i]);
    }
    g_string_append(out, scheme_names->len ? "\n ],\n \"previous\": {" : "],\n \"previous\": {");
    g_ptr_array_free(scheme_names, TRUE);
    for (guint i = 0; i < exts->len; i++) {
        const char *ext = exts->pdata[i];
        const char *previous = g_hash_table_lookup(state->previous, ext);
        g_string_append(out, i ? ",\n  " : "\n  ");
        json_string(out, ext);
        g_string_append(out, ": ");
        json_string(out, previous ? previous : "");
    }
    g_string_append(out, exts->len ? "\n },\n \"icon_keys\": {" : "},\n \"icon_keys\": {");
    GPtrArray *keys = sorted_keys(classes);
    for (guint i = 0; i < keys->len; i++) {
        FileClass *c = g_hash_table_lookup(classes, keys->pdata[i]);
        g_string_append(out, i ? ",\n  " : "\n  ");
        json_string(out, keys->pdata[i]);
        g_string_append(out, ": ");
        json_string(out, c->icon_key);
    }
    g_string_append(out, keys->len ? "\n },\n" : "},\n");
    g_ptr_array_free(keys, TRUE);
    g_ptr_array_free(exts, TRUE);
    g_string_append(out, " \"unknown\": {");
    g_string_append(out, "\"type\": ");
    json_string(out, state->unknown_type ? state->unknown_type : "");
    g_string_append(out, ", \"shell\": ");
    json_string(out, state->unknown_shell ? state->unknown_shell : "");
    g_string_append(out, ", \"icon\": ");
    json_string(out, state->unknown_icon ? state->unknown_icon : "");
    g_string_append(out, "},\n \"desktop\": {\"previous\": ");
    json_string(out, state->desktop_previous ? state->desktop_previous : "");
    g_string_append(out, "}\n}\n");
    bool ok = write_atomic(path, out->str, temporary);
    g_string_free(out, TRUE);
    return ok;
}

/* Remove the .ico files and the state; the launcher stays for linux-apps. */
static void remove_files(const char *state_dir)
{
    char *icons = g_build_filename(state_dir, ICONS, NULL);
    GDir *dir = g_dir_open(icons, 0, NULL);
    const char *name;
    while (dir && (name = g_dir_read_name(dir))) {
        char *path = g_build_filename(icons, name, NULL);
        unlink(path);
        g_free(path);
    }
    if (dir)
        g_dir_close(dir);
    rmdir(icons);
    g_free(icons);
    char *desktop_icons = g_build_filename(state_dir, "desktop-icons", NULL);
    dir = g_dir_open(desktop_icons, 0, NULL);
    while (dir && (name = g_dir_read_name(dir))) {
        char *path = g_build_filename(desktop_icons, name, NULL);
        unlink(path);
        g_free(path);
    }
    if (dir)
        g_dir_close(dir);
    rmdir(desktop_icons);
    g_free(desktop_icons);
    const char *helpers[] = { "linux-open", "desktop-icon", "linux-apps", "desktop-icon.dll",
                              "open-with.exe", "open-with.tsv" };
    for (size_t i = 0; i < G_N_ELEMENTS(helpers); i++) {
        char *helper = g_build_filename(state_dir, helpers[i], NULL);
        unlink(helper);
        g_free(helper);
    }
    char *state = g_build_filename(state_dir, "file-associations.json", NULL);
    unlink(state);
    g_free(state);
}

/* The Start menu's Linux applications as open-with.tsv: NAME, the desktop file
 * ID, and the icon, for open-with.exe (session/open-with.c). */
static void write_open_with_tsv(const char *prefix, const char *state_dir)
{
    char *state_file = g_build_filename(prefix, STATE, "state.json", NULL);
    Json *json = json_read_file(state_file, NULL);
    Json *links = json ? json_get(json, "links") : NULL;
    GString *out = g_string_new(NULL);

    g_free(state_file);
    if (links && links->type == J_OBJECT) {
        for (guint i = 0; i < links->keys->len; i++) {
            Json *item = links->items->pdata[i];
            const char *id = links->keys->pdata[i];
            const char *link = json_str(item, "link", "");
            const char *slash = strrchr(link, '\\');
            char *name = g_strdup(slash ? slash + 1 : link);
            size_t length = strlen(name);
            if (length > 4 && !g_ascii_strcasecmp(name + length - 4, ".lnk"))
                name[length - 4] = 0;
            char *icon = g_strdup_printf("%s/icons/%s.ico", state_dir, id);
            char *icon_windows = is_file(icon) ? windows_path(icon) : g_strdup("");
            g_string_append(out, name);
            g_string_append_c(out, '\t');
            g_string_append(out, id);
            g_string_append_c(out, '\t');
            g_string_append(out, icon_windows);
            g_string_append_c(out, '\n');
            g_free(icon_windows);
            g_free(icon);
            g_free(name);
        }
    }
    json_free(json);
    char *file = g_build_filename(state_dir, "open-with.tsv", NULL);
    char *old = read_text(file);
    if (!old || strcmp(old, out->str)) {
        char *temporary = g_build_filename(state_dir, "open-with.tmp", NULL);
        write_atomic(file, out->str, temporary);
        g_free(temporary);
    }
    g_free(old);
    g_free(file);
    g_string_free(out, TRUE);
}

static bool marked(const char *prefix)
{
    bool found = false;
    for (size_t i = 0; i < G_N_ELEMENTS(MARKERS); i++) {
        char *path = g_build_filename(prefix, MARKERS[i], NULL);
        found |= is_file(path);
        g_free(path);
    }
    return found;
}

static int install(const char *prefix, const char *wine, bool prefer_linux, bool print)
{
    char *state_dir = g_build_filename(prefix, STATE, NULL);
    char *icons_dir = g_build_filename(state_dir, ICONS, NULL);
    char *state_file = g_build_filename(state_dir, "file-associations.json", NULL);
    char *state_tmp = g_build_filename(state_dir, "file-associations.tmp", NULL);
    char *bridge = bridge_dir(), *lang = language(prefix);
    const Words *words = words_for(lang);
    State *state = state_load(state_file);
    GHashTable *globs = mime_globs(), *existing = existing_classes(prefix);
    GHashTable *classes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)file_class_free),
               *extensions = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL),
               *protocols = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)protocol_free);
    GHashTable *values = all_class_values(prefix), *win_protocols = windows_protocols(values, state);
    int result = 0;

    if (print) {
        char *text;
        wanted(prefix, globs, existing, classes, extensions, protocols, win_protocols, state, prefer_linux,
               icons_dir);
        install_icons(state_dir, classes, state, true);
        text = registry_text(state, globs, classes, extensions, protocols, words, LAUNCHER);
        fputs(text, stdout);
        g_free(text);
        goto done;
    }

    g_mkdir_with_parents(state_dir, 0777);
    g_mkdir_with_parents(icons_dir, 0777);
    char *win7 = g_build_filename(prefix, "win7-shell.json", NULL);
    const char *icon_dll = is_file(win7) ? "desktop-icon64.dll" : "desktop-icon.dll";
    g_free(win7);
    if (!install_file(bridge, state_dir, "linux-launch.exe", 0755) ||
        !install_file(bridge, state_dir, "linux-open", 0755)) {
        result = -1;
        goto done;
    }
    install_optional(bridge, state_dir, "linux-apps", "linux-apps", 0755);
    install_optional(bridge, state_dir, "desktop-icon", "desktop-icon", 0755);
    install_optional(bridge, state_dir, "open-with.exe", "open-with.exe", 0755);
    install_optional(bridge, state_dir, icon_dll, "desktop-icon.dll", 0755);
    write_open_with_tsv(prefix, state_dir);
    /* Keep the class's original values across runs: read them before this run
     * writes anything. */
    if (!state->unknown_type || !state->unknown_shell) {
        char *unused = NULL;
        existing_values(prefix, "Software\\Classes\\Unknown", &state->unknown_type, &state->unknown_shell,
                        &unused);
        g_free(unused);
    }
    if (!state->unknown_icon) {
        char *shell = NULL, *unused = NULL;
        existing_values(prefix, "Software\\Classes\\Unknown\\DefaultIcon", &state->unknown_icon, &shell,
                        &unused);
        g_free(shell);
        g_free(unused);
    }
    /* Windows -> Linux, before the Linux -> Windows pass: an extension that
     * Windows owns has a Linux mirror (and a Linux default) afterwards, so the
     * forward pass leaves it alone. */
    GHashTable *windows = windows_associations(existing, state, values);
    sync_windows_to_linux(prefix, wine, globs, windows);
    sync_windows_uris_to_linux(prefix, wine, win_protocols);
    g_hash_table_destroy(windows);
    wanted(prefix, globs, existing, classes, extensions, protocols, win_protocols, state, prefer_linux,
           icons_dir);
    install_icons(state_dir, classes, state, false);
    char *text = registry_text(state, globs, classes, extensions, protocols, words, LAUNCHER);
    char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, text, -1);
    if (state->valid && !strcmp(state->registry ? state->registry : "", hash)) {
        bool present = true;
        GPtrArray *names = sorted_keys(classes);
        for (guint i = 0; i < names->len && present; i++) {
            FileClass *c = g_hash_table_lookup(classes, names->pdata[i]);
            present = icon_present(c);
        }
        g_ptr_array_free(names, TRUE);
        if (present) {
            g_free(hash);
            g_free(text);
            goto done;
        }
    }
    if (!regedit(prefix, wine, text)) {
        g_free(hash);
        g_free(text);
        result = -1;
        goto done;
    }
    result = state_save(state_file, state_tmp, state, classes, extensions, protocols, hash) ? 1 : -1;
    if (result > 0) {
        char **env = wine_env(prefix);
        char *argv[] = { (char *)wine, "C:\\xp\\linux-apps\\linux-launch.exe", "--refresh", NULL };
        run_command(argv, env, NULL, true, 30);
        g_strfreev(env);
    }
    g_free(hash);
    g_free(text);

done:
    g_hash_table_destroy(win_protocols);
    g_hash_table_destroy(values);
    g_hash_table_destroy(protocols);
    g_hash_table_destroy(classes);
    g_hash_table_destroy(extensions);
    g_hash_table_destroy(existing);
    g_hash_table_destroy(globs);
    state_free(state);
    g_free(state_file);
    g_free(state_tmp);
    g_free(icons_dir);
    g_free(state_dir);
    g_free(bridge);
    g_free(lang);
    return result;
}

static bool remove_associations(const char *prefix, const char *wine)
{
    char *state_dir = g_build_filename(prefix, STATE, NULL);
    char *state_file = g_build_filename(state_dir, "file-associations.json", NULL);
    State *state = state_load(state_file);
    char *text = remove_text(state);
    bool ok = regedit(prefix, wine, text);

    g_free(text);
    if (ok) {
        remove_files(state_dir);
        remove_linux_mirrors();
    }
    state_free(state);
    g_free(state_file);
    g_free(state_dir);
    return ok;
}

static int usage(void)
{
    fputs("usage: file-associations PREFIX [--wine WINE] [--remove] [--print] [--prefer-linux]\n", stderr);
    return 2;
}

int main(int argc, char **argv)
{
    const char *prefix_arg = NULL, *wine = g_getenv("WINE") ? g_getenv("WINE") : "wine";
    bool remove = false, print = false, prefer_linux = false;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--remove"))
            remove = true;
        else if (!strcmp(argv[i], "--print") || !strcmp(argv[i], "--wanted"))
            print = true;
        else if (!strcmp(argv[i], "--prefer-linux"))
            prefer_linux = true;
        else if (!strcmp(argv[i], "--wine") && i + 1 < argc)
            wine = argv[++i];
        else if (g_str_has_prefix(argv[i], "--wine="))
            wine = argv[i] + 7;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            fputs("usage: file-associations PREFIX [--wine WINE] [--remove] [--print] [--prefer-linux]\n\n"
                  "Give the shell the Linux desktop's file associations, give Linux the Windows\n"
                  "registry's associations, and make .desktop files shortcuts as .lnk files\n"
                  "are; --remove takes them back. --print writes the registry text without\n"
                  "changing anything, and --prefer-linux lets a Linux association replace an\n"
                  "existing Windows one.\n", stdout);
            return 0;
        } else if (argv[i][0] == '-' || prefix_arg)
            return usage();
        else
            prefix_arg = argv[i];
    }
    if (!prefix_arg)
        return usage();
    char *prefix = realpath(prefix_arg, NULL);
    if (!prefix) {
        fprintf(stderr, "file-associations: %s: %s\n", prefix_arg, strerror(errno));
        return 1;
    }
    if (!print && !marked(prefix)) {
        fputs("Expected a dedicated shell prefix\n", stderr);
        g_free(prefix);
        return 1;
    }
    if (remove) {
        if (!remove_associations(prefix, wine)) {
            g_free(prefix);
            return 1;
        }
        puts("file-associations: removed");
        g_free(prefix);
        return 0;
    }
    int result = install(prefix, wine, prefer_linux, print);
    if (!print && result > 0)
        puts("file-associations: registered");
    fflush(stdout);
    g_free(prefix);
    return result < 0 ? 1 : 0;
}
