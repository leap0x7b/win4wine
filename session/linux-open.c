/* Open a file with the Linux desktop's native application.
 *
 *   linux-open FILE|URL
 *
 * linux-launch.exe --open (session/linux-launch.c) runs this for the shell,
 * under the same name as a Windows file association: a .desktop file is a
 * shortcut, as a .lnk is in Windows, and starts the application its
 * [Desktop Entry] group names; every other file goes to xdg-open, which uses
 * the Linux desktop's association. The command line of a .desktop file is
 * followed as the Desktop Entry Specification says (Exec, Path, Terminal,
 * locale names, %c and %k), as GIO's GDesktopAppInfo does it.
 *
 * A Type=Link entry opens its URL. A file or URL xdg-open cannot start is
 * reported on standard error; linux-launch.exe shows its own message when this
 * program fails.
 *
 * bridge-wm/build.sh builds it into .local/bridge/linux-open. */
#define _GNU_SOURCE
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Open TARGET with the application GIO finds for it. This also helps where
 * xdg-open itself is installed but its desktop detection fails. */
static int open_with_gio(const char *target)
{
    char *scheme = g_uri_parse_scheme(target), *uri;
    GError *error = NULL;
    gboolean started;

    uri = scheme ? g_strdup(target) : g_filename_to_uri(target, NULL, NULL);
    g_free(scheme);
    if (!uri) {
        fprintf(stderr, "linux-open: %s: not a path or URL\n", target);
        return 1;
    }
    started = g_app_info_launch_default_for_uri(uri, NULL, &error);
    if (!started) {
        fprintf(stderr, "linux-open: %s: %s\n", target, error->message);
        g_error_free(error);
    }
    g_free(uri);
    return started ? 0 : 1;
}

/* Run xdg-open (or, without it, gio open) on TARGET, and GIO itself when
 * neither can start the application. */
static int open_native(const char *target)
{
    char *xdg = g_find_program_in_path("xdg-open"), *gio = NULL;
    char **argv = NULL;
    GError *error = NULL;
    char *output = NULL;
    int status = 0, result = 1;

    if (xdg) {
        argv = g_new0(char *, 3);
        argv[0] = xdg;
        argv[1] = g_strdup(target);
    } else if ((gio = g_find_program_in_path("gio"))) {
        argv = g_new0(char *, 4);
        argv[0] = gio;
        argv[1] = g_strdup("open");
        argv[2] = g_strdup(target);
    }
    if (argv && g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &output, &status, &error)) {
        if (g_spawn_check_wait_status(status, &error))
            result = 0;
        else
            g_clear_error(&error);
    } else if (error)
        g_clear_error(&error);
    if (output && *output) {
        /* xdg-open's own complaint; kept for when GIO cannot open it either. */
        if (result)
            fputs(output, stderr);
        g_free(output);
    }
    g_strfreev(argv);
    if (result)
        result = open_with_gio(target);
    return result;
}

/* The URL of a Type=Link desktop entry, or NULL. */
static char *link_url(const char *path)
{
    GKeyFile *key_file = g_key_file_new();
    char *type = NULL, *url = NULL;

    if (g_key_file_load_from_file(key_file, path, G_KEY_FILE_NONE, NULL)) {
        type = g_key_file_get_string(key_file, "Desktop Entry", "Type", NULL);
        if (type && !strcmp(type, "Link"))
            url = g_key_file_get_string(key_file, "Desktop Entry", "URL", NULL);
    }
    g_free(type);
    g_key_file_free(key_file);
    return url;
}

/* Start the application of the desktop entry PATH. */
static int open_desktop(const char *path)
{
    GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(path);
    GError *error = NULL;
    char *url;

    if (info) {
        gboolean started = g_app_info_launch(G_APP_INFO(info), NULL, NULL, &error);
        g_object_unref(info);
        if (started)
            return 0;
        fprintf(stderr, "linux-open: %s: %s\n", path, error->message);
        g_error_free(error);
        return 1;
    }
    /* A link is not an application. A hidden or broken entry is not run:
     * Windows does not follow a shortcut whose target is gone either. */
    if ((url = link_url(path))) {
        int result = open_native(url);
        g_free(url);
        return result;
    }
    fprintf(stderr, "linux-open: %s: not an application or link entry\n", path);
    return 1;
}

static int usage(void)
{
    fputs("usage: linux-open FILE|URL\n", stderr);
    return 2;
}

int main(int argc, char **argv)
{
    const char *target;
    size_t length;
    bool desktop = false;

    if (argc == 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        fputs("usage: linux-open [--desktop] FILE|URL\n\n"
              "Open FILE with the Linux desktop's application; a .desktop file starts the\n"
              "application of its [Desktop Entry] group, as a .lnk does in Windows.\n", stdout);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "--desktop")) {
        desktop = true;
        target = argv[2];
    } else if (argc == 2)
        target = argv[1];
    else
        return usage();
    if (!*target)
        return usage();
    length = strlen(target);
    if (desktop || (length > 8 && !g_ascii_strcasecmp(target + length - 8, ".desktop")))
        return open_desktop(target);
    return open_native(target);
}
