/* Convert the Icon of a .desktop file to an .ico, for the Windows icon handler
 * (session/desktop-icon.c).
 *
 *   desktop-icon DESKTOP ICO
 *
 * Reads the [Desktop Entry] group's Icon (the locale name too) and asks the
 * sibling linux-apps (session/linux-apps.c, its --icon mode) to write the .ico
 * path in the Windows icon handler's cache. Exactly one process is started;
 * the shell's icon handler waits for it.
 *
 * bridge-wm/build.sh builds it into .local/bridge/desktop-icon. */
#define _GNU_SOURCE
#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* linux-apps beside this program, or in PATH. */
static char *linux_apps(void)
{
    char *self = g_file_read_link("/proc/self/exe", NULL);
    char *directory = self ? g_path_get_dirname(self) : NULL;
    char *path = directory ? g_build_filename(directory, "linux-apps", NULL) : NULL;

    g_free(self);
    g_free(directory);
    if (path && access(path, X_OK) == 0)
        return path;
    g_free(path);
    return g_find_program_in_path("linux-apps");
}

/* The Icon of the desktop entry, or its Exec's first word. */
static char *entry_icon(const char *path)
{
    GKeyFile *key_file = g_key_file_new();
    char *icon = NULL, *exec = NULL, *word = NULL;

    if (!g_key_file_load_from_file(key_file, path, G_KEY_FILE_NONE, NULL))
        goto done;
    icon = g_key_file_get_locale_string(key_file, "Desktop Entry", "Icon", NULL, NULL);
    if (icon && *icon)
        goto done;
    g_free(icon);
    icon = NULL;
    exec = g_key_file_get_string(key_file, "Desktop Entry", "Exec", NULL);
    if (exec && *exec)
    {
        char *space = strpbrk(exec, " \t");
        word = space ? g_strndup(exec, space - exec) : g_strdup(exec);
        icon = g_path_get_basename(word);
    }
done:
    g_key_file_free(key_file);
    g_free(exec);
    g_free(word);
    return icon;
}

int main(int argc, char **argv)
{
    char *apps, *icon;
    char **command;
    GError *error = NULL;
    int status = 1;

    if (argc != 3)
    {
        fputs("usage: desktop-icon DESKTOP ICO\n", stderr);
        return 2;
    }
    icon = entry_icon(argv[1]);
    if (!icon || !*icon)
    {
        fprintf(stderr, "desktop-icon: %s has no Icon\n", argv[2]);
        g_free(icon);
        return 1;
    }
    apps = linux_apps();
    if (!apps)
    {
        fputs("desktop-icon: linux-apps is not built\n", stderr);
        g_free(icon);
        return 1;
    }
    command = g_new0(char *, 5);
    command[0] = apps;
    command[1] = (char *)"--icon";
    command[2] = icon;
    command[3] = argv[2];
    if (g_spawn_sync(NULL, command, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status, &error) &&
        g_spawn_check_wait_status(status, NULL))
        status = 0;
    else
    {
        if (error)
        {
            fprintf(stderr, "desktop-icon: %s\n", error->message);
            g_error_free(error);
        }
        status = 1;
    }
    g_free(command);
    g_free(apps);
    g_free(icon);
    return status;
}
