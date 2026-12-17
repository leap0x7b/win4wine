/* Start a Linux program from an XP Start menu shortcut.
 * Usage: linux-launch.exe PROGRAM [ARGUMENTS...], quoted as a Windows command line.
 * A GUI-subsystem program, so that starting it opens no console. Wine runs a
 * Unix executable named in CreateProcess natively; /usr/bin/env receives the
 * Windows form of its own path as argv[0] and looks PROGRAM up in PATH. The
 * shortcut's working directory becomes the program's. Public Win32 APIs only.
 *
 * linux-launch.exe --unreachable NAME starts nothing: it says, as XP does, that
 * the computer NAME is not accessible (session/network-shortcuts.c's shortcuts of
 * computers with nothing to open).
 *
 * linux-launch.exe --terminal PATH opens a Linux terminal in the folder PATH,
 * XP's "Open in Linux Terminal" (the context menu handler in
 * xp-explorer/helpers/linuxcols.c). PATH
 * is the rest of the command line, with or without quotes around it: by the
 * rules of CommandLineToArgvW the closing quote of "C:\" would be escaped.
 * The folder becomes the terminal's working directory and nothing else, so its
 * name reaches no shell. A folder the terminal could not start in gets a
 * message box instead: Wine would start it in another directory.
 *
 * linux-launch.exe --mount-iso PATH mounts the disc image PATH, "Mount" on .iso
 * files (w4w extras), and opens the CD drive Wine makes of it, unless the
 * disc was mounted just now and AutoPlay takes it from there (xptray.exe starts
 * autoplay.exe for it; in the Windows 2000 shell, when the disc has an AutoRun,
 * autoplay.exe --watch runs it). PATH is the
 * rest of the command line, as for --terminal. iso-mount beside this program
 * (session/iso-mount.c) asks UDisks2 and writes what came of it into a file;
 * Wine's mountmgr.sys, which follows UDisks2, gives the disc a drive letter.
 *
 * linux-launch.exe --open PATH opens FILE with the Linux desktop's native
 * application: session/file-associations.c registers it for file types that
 * Windows does not know, and it opens PATH through xdg-open. A .desktop file is
 * a shortcut, as a .lnk is in Windows: linux-open beside this program
 * (session/linux-open.c) starts the application of its [Desktop Entry] group.
 * PATH is the rest of the command line, as for --terminal. An URL goes to
 * xdg-open too. */
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

/* Wine's Unix code page, in which its Unix file names are. */
#define CP_UNIXCP 65010

/* The command line after the first argument, by the rules CommandLineToArgvW uses for it. */
static WCHAR *arguments(WCHAR *line)
{
    BOOL quoted = FALSE;
    for (; *line && (quoted || (*line != ' ' && *line != '\t')); line++)
        if (*line == '"') quoted = !quoted;
    while (*line == ' ' || *line == '\t') line++;
    return line;
}

/* win4wine's own words, which XP has not: in Japanese when the user interface
 * is (the prefix of Japanese XP), else in English. */
static BOOL japanese(void)
{
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE;
}
#define T(english, japanese_text) (japanese() ? L"" japanese_text : L"" english)

/* XP's shell32.dll: "%2 is not accessible. ...\n\n%1", which XP shows for a
 * computer that does not answer, with the system's text of the error. */
#define IDS_NOT_ACCESSIBLE 4225

static int unreachable(const WCHAR *name)
{
    WCHAR title[96], message[1024], format[512], error[256];
    HMODULE shell32 = LoadLibraryExW(L"C:\\xp\\native\\shell32.dll", NULL, LOAD_LIBRARY_AS_DATAFILE);
    DWORD_PTR inserts[2];

    _snwprintf(title, 96, L"\\\\%ls", name);
    title[95] = 0;
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, ERROR_BAD_NETPATH, 0,
                        error, ARRAYSIZE(error), NULL))
        wcscpy(error, L"The network path was not found.");
    inserts[0] = (DWORD_PTR)error;
    inserts[1] = (DWORD_PTR)title;
    if (!shell32 || !LoadStringW(shell32, IDS_NOT_ACCESSIBLE, format, ARRAYSIZE(format)) ||
        !FormatMessageW(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, format, 0, 0, message,
                        ARRAYSIZE(message), (va_list *)inserts))
    {
        _snwprintf(message, 1024, L"%ls is not accessible. You might not have permission to use this network "
                   L"resource. Contact the administrator of this server to find out if you have access "
                   L"permissions.\n\n%ls", title, error);
        message[1023] = 0;
    }
    if (shell32) FreeLibrary(shell32);
    MessageBoxW(NULL, message, title, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 0;
}

/* Run LINE, a command of /usr/bin/env, in DIRECTORY (NULL: this one). */
static int start(WCHAR *line, const WCHAR *directory)
{
    static const WCHAR env[] = L"Z:\\usr\\bin\\env";
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;
    if (!CreateProcessW(env, line, NULL, NULL, FALSE, 0, NULL, directory, &startup, &process))
    {
        WCHAR message[160];
        DWORD error = GetLastError();
        _snwprintf(message, 160, T("The Linux program could not be started (error %lu).",
                                   "Linux のプログラムを起動できませんでした (エラー %lu)。"), error);
        message[159] = 0;
        MessageBoxW(NULL, message, L"Linux", MB_OK | MB_ICONERROR);
        return 1;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}

/* Run LINE (of /usr/bin/env) and wait for it; its exit status, or -1 when it
 * cannot start or takes longer than a minute. */
static int run_wait(WCHAR *line)
{
    static const WCHAR env[] = L"Z:\\usr\\bin\\env";
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;
    DWORD code = 0;

    if (!CreateProcessW(env, line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &process))
        return -1;
    CloseHandle(process.hThread);
    if (WaitForSingleObject(process.hProcess, 60000) == WAIT_TIMEOUT)
        TerminateProcess(process.hProcess, 1);
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    return (int)code;
}

/* Make Explorer read the associations and icons again (file-associations.c
 * runs after the shell starts). */
static int refresh_shell(void)
{
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    return 0;
}

static int refuse(const WCHAR *path, const WCHAR *reason)
{
    WCHAR message[640];
    _snwprintf(message, 640, T("%.400ls %ls, so it cannot be opened in a Linux terminal.",
                               "%.400ls %ls。Linux の端末では開けません。"), path, reason);
    message[639] = 0;
    MessageBoxW(NULL, message, T("Open in Linux Terminal", "Linux の端末で開く"),
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

/* Whether Wine would give a Unix program another working directory than PATH:
 * it drops a dot at the end of a folder's name, and spaces and dots at the end
 * of the path ("." and ".." mean what they say). */
static BOOL changed_by_wine(const WCHAR *path)
{
    const WCHAR *part = path, *end;
    size_t length = wcslen(path);

    if (length && path[length - 1] == ' ') return TRUE;
    for (; *part; part = *end ? end + 1 : end)
    {
        for (end = part; *end && *end != '\\' && *end != '/'; end++) {}
        if (end == part || end[-1] != '.') continue;
        if (end - part == 1 || (end - part == 2 && part[0] == '.')) continue;
        return TRUE;
    }
    return FALSE;
}

/* Whether the Unix program can start in the folder (shorter than MAX_PATH).
 * To look a name up, Wine changes to the folder as it does for the program, so
 * a folder that cannot be entered denies the access. Opening it is not enough:
 * one that may be listed but not entered opens. */
static BOOL can_enter(const WCHAR *folder)
{
    WIN32_FIND_DATAW data;
    WCHAR name[MAX_PATH + 16];
    HANDLE find;

    wcscpy(name, folder);
    if (name[wcslen(name) - 1] != '\\') wcscat(name, L"\\");
    wcscat(name, L"w4w-probe");
    if ((find = FindFirstFileW(name, &data)) == INVALID_HANDLE_VALUE) return GetLastError() != ERROR_ACCESS_DENIED;
    FindClose(find);
    return TRUE;
}

/* PATH, the rest of the command line, without the blanks at its end and the quotes around it. */
static WCHAR *unquoted(WCHAR *path)
{
    size_t length = wcslen(path);

    while (length && (path[length - 1] == ' ' || path[length - 1] == '\t')) path[--length] = 0;
    if (length >= 2 && path[0] == '"' && path[length - 1] == '"')
    {
        path[length - 1] = 0;
        path++;
    }
    return path;
}

typedef char *(CDECL *unix_file_name)(const WCHAR *);

/* The Unix name of the Windows path, to be freed with HeapFree, or NULL. */
static char *unix_name(const WCHAR *path)
{
    unix_file_name get = (unix_file_name)(void *)
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_unix_file_name");
    return get ? get(path) : NULL;
}

static BOOL append_argument(WCHAR *line, size_t size, const char *name);

static int failed_to_open(const WCHAR *path, DWORD error)
{
    WCHAR message[640];
    _snwprintf(message, 640, T("%.400ls could not be opened (error %lu).",
                               "%.400ls を開けませんでした (エラー %lu)。"), path, error);
    message[639] = 0;
    MessageBoxW(NULL, message, L"Linux", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

/* Whether PATH has the extension EXT, ignoring case. */
static BOOL has_extension(const WCHAR *path, const WCHAR *extension)
{
    size_t length = wcslen(path), extension_length = wcslen(extension);

    return length >= extension_length && !wcsicmp(path + length - extension_length, extension);
}

/* Whether PATH is a URI with a scheme (http:, mailto:, foo:bar), rather than a
 * drive path such as C:\file. */
static BOOL is_uri(const WCHAR *path)
{
    const WCHAR *p = path;

    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z'))) return FALSE;
    for (p++; (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
                *p == '+' || *p == '-' || *p == '.'; p++) {}
    if (*p != ':') return FALSE;
    /* C:file and C:\file are drive paths, not one-letter schemes. */
    if (p == path + 1) return FALSE;
    return TRUE;
}

/* Append NAME, a program in /usr/bin, to LINE as its Unix path; returns FALSE
 * when it is not there. */
static BOOL append_program(WCHAR *line, size_t size, const WCHAR *name)
{
    WCHAR path[MAX_PATH];
    char *unix;
    BOOL ok = FALSE;

    wcscpy(path, L"Z:\\usr\\bin\\");
    wcscat(path, name);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES && (unix = unix_name(path)))
    {
        ok = append_argument(line, size, unix);
        HeapFree(GetProcessHeap(), 0, unix);
    }
    return ok;
}

/* Open PATH, a file or URL, with the Linux desktop's association. A .desktop
 * file starts the application of its [Desktop Entry] group (linux-open beside
 * this program, or in C:\xp\linux-apps); another file goes to xdg-open, as do
 * URLs. */
/* linux-open beside this program, or in C:\xp\linux-apps, as its Unix name;
 * NULL without one. */
static char *open_helper(void)
{
    static WCHAR program[MAX_PATH];
    DWORD size;
    char *helper = NULL;

    size = GetModuleFileNameW(NULL, program, MAX_PATH);
    if (size && size < MAX_PATH - 16 && wcsrchr(program, '\\'))
    {
        wcscpy(wcsrchr(program, '\\') + 1, L"linux-open");
        if (GetFileAttributesW(program) != INVALID_FILE_ATTRIBUTES)
            helper = unix_name(program);
    }
    if (!helper && GetFileAttributesW(L"C:\\xp\\linux-apps\\linux-open") != INVALID_FILE_ATTRIBUTES)
    {
        wcscpy(program, L"C:\\xp\\linux-apps\\linux-open");
        helper = unix_name(program);
    }
    return helper;
}

static int open_path(WCHAR *path, BOOL force_desktop)
{
    static WCHAR line[20000];
    WCHAR full[MAX_PATH];
    DWORD size, attributes;
    char *name = NULL, *helper = open_helper(), *wide = NULL;
    BOOL desktop;

    path = unquoted(path);
    if (!*path) return 2;

    /* A URI is not a file: ShellExecute sends protocols here too. */
    if (is_uri(path))
    {
        size_t length = WideCharToMultiByte(CP_UNIXCP, 0, path, -1, NULL, 0, NULL, NULL);
        if (!length || !(wide = malloc(length))) return failed_to_open(path, ERROR_NOT_ENOUGH_MEMORY);
        WideCharToMultiByte(CP_UNIXCP, 0, path, -1, wide, length, NULL, NULL);
        wcscpy(line, L"/usr/bin/env -u WINEDEBUG ");
        if (helper)
        {
            if (!append_argument(line, 20000, helper) || !append_argument(line, 20000, wide))
            {
                free(wide);
                HeapFree(GetProcessHeap(), 0, helper);
                return failed_to_open(path, ERROR_BUFFER_OVERFLOW);
            }
        }
        else if (!append_program(line, 20000, L"xdg-open") &&
                 (!append_program(line, 20000, L"gio") || !append_argument(line, 20000, "open")))
        {
            free(wide);
            return failed_to_open(path, ERROR_FILE_NOT_FOUND);
        }
        if (!helper && !append_argument(line, 20000, wide))
        {
            free(wide);
            return failed_to_open(path, ERROR_BUFFER_OVERFLOW);
        }
        free(wide);
        HeapFree(GetProcessHeap(), 0, helper);
        return start(line, NULL);
    }

    size = GetFullPathNameW(path, MAX_PATH, full, NULL);
    attributes = size && size < MAX_PATH ? GetFileAttributesW(full) : INVALID_FILE_ATTRIBUTES;
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        HeapFree(GetProcessHeap(), 0, helper);
        return failed_to_open(path, GetLastError());
    }
    if (!(name = unix_name(full)))
    {
        HeapFree(GetProcessHeap(), 0, helper);
        return failed_to_open(path, ERROR_FILE_NOT_FOUND);
    }
    desktop = force_desktop ||
              (!(attributes & FILE_ATTRIBUTE_DIRECTORY) && has_extension(full, L".desktop"));

    wcscpy(line, L"/usr/bin/env -u WINEDEBUG ");
    if (helper)
    {
        /* linux-open decides between a .desktop entry and xdg-open, and falls
         * back to GIO where xdg-open cannot start the application. */
        if (!append_argument(line, 20000, helper) ||
            (force_desktop && !append_argument(line, 20000, "--desktop")) ||
            !append_argument(line, 20000, name))
        {
            HeapFree(GetProcessHeap(), 0, name);
            HeapFree(GetProcessHeap(), 0, helper);
            return failed_to_open(path, ERROR_BUFFER_OVERFLOW);
        }
    }
    else if (desktop)
    {
        if (!append_program(line, 20000, L"gio") || !append_argument(line, 20000, "launch") ||
            !append_argument(line, 20000, name))
        {
            HeapFree(GetProcessHeap(), 0, name);
            return failed_to_open(path, ERROR_BUFFER_OVERFLOW);
        }
    }
    else
    {
        if (!append_program(line, 20000, L"xdg-open") &&
            (!append_program(line, 20000, L"gio") || !append_argument(line, 20000, "open")))
        {
            HeapFree(GetProcessHeap(), 0, name);
            return failed_to_open(path, ERROR_FILE_NOT_FOUND);
        }
        if (!append_argument(line, 20000, name))
        {
            HeapFree(GetProcessHeap(), 0, name);
            return failed_to_open(path, ERROR_BUFFER_OVERFLOW);
        }
    }
    HeapFree(GetProcessHeap(), 0, name);
    HeapFree(GetProcessHeap(), 0, helper);
    return start(line, NULL);
}

static int terminal(WCHAR *path)
{
    /* The session's debug channels and font configuration are not for the
     * user's shell. Its Wine variables stay, so that "wine" there starts
     * programs as the shell does (session/wine.c). */
    static const WCHAR clean[] = L"/usr/bin/env -u WINEDEBUG -u FONTCONFIG_FILE ";
    WCHAR folder[MAX_PATH], line[96];
    DWORD size, attributes;
    char *name;

    path = unquoted(path);
    if (!*path) return 2;
    if (changed_by_wine(path))
        return refuse(path, T("has a name that ends with a dot or a space", "は名前の最後がピリオドかスペースです"));
    /* A folder on a drive: Wine can start a Unix program in no other. */
    size = GetFullPathNameW(path, MAX_PATH, folder, NULL);
    if (!size || size >= MAX_PATH || folder[1] != ':')
        return refuse(path, T("is not on the Linux file system", "は Linux のファイル システムにありません"));
    attributes = GetFileAttributesW(folder);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        !(name = unix_name(folder)))
        return refuse(path, T("is not on the Linux file system", "は Linux のファイル システムにありません"));
    HeapFree(GetProcessHeap(), 0, name);
    if (!can_enter(folder))
        return refuse(path, T("does not let you in", "には入るアクセス許可がありません"));

    wcscpy(line, clean);
    wcscat(line, GetFileAttributesW(L"Z:\\usr\\bin\\x-terminal-emulator") != INVALID_FILE_ATTRIBUTES ?
                 L"x-terminal-emulator" : L"xterm");
    return start(line, folder);
}

/* How long XP's Explorer gets, after a new drive has its letter, to take it in
 * before a window of it is asked for. A window asked for too early shows "D:\"
 * without the disc's label and an empty address bar, and keeps them. On the
 * EeePC 0.3 s and 0.8 s were too short and 1.5 s enough. */
#define SETTLE_MS 2000

/* Wine's own request to mountmgr.sys (include/ddk/mountmgr.h): what a drive letter stands for. */
#define IOCTL_MOUNTMGR_QUERY_UNIX_DRIVE CTL_CODE('m', 33, METHOD_BUFFERED, FILE_READ_ACCESS)
struct unix_drive
{
    ULONG size, type, fs_type;
    DWORD serial;
    ULONGLONG unix_dev;
    WCHAR letter;
    USHORT mount_point_offset, device_offset, label_offset;
};

static int not_mounted(const WCHAR *text)
{
    MessageBoxW(NULL, text, T("Mount", "マウント"), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return 1;
}

/* Append NAME, a Unix file name, to the command line as one argument, quoted by
 * the rules Wine splits a command line with. */
static BOOL append_argument(WCHAR *line, size_t size, const char *name)
{
    WCHAR wide[4096], *in, *out = line + wcslen(line);
    size_t backslashes = 0, i;

    if (!MultiByteToWideChar(CP_UNIXCP, 0, name, -1, wide, 4096)) return FALSE;
    if (out - line + 2 * wcslen(wide) + 4 > size) return FALSE;
    *out++ = ' ';
    *out++ = '"';
    for (in = wide; *in; *out++ = *in++)
    {
        if (*in == '\\') backslashes++;
        else
        {
            if (*in == '"') for (i = 0; i <= backslashes; i++) *out++ = '\\';
            backslashes = 0;
        }
    }
    for (i = 0; i < backslashes; i++) *out++ = '\\';
    *out++ = '"';
    *out = 0;
    return TRUE;
}

/* Wait for iso-mount to put its result into FILE, and read it. */
static BOOL read_result(const WCHAR *file, char *text, DWORD size)
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    DWORD waited, read = 0;
    HANDLE handle;

    for (waited = 0; waited < 60000; waited += 100, Sleep(100))
    {
        if (!GetFileAttributesExW(file, GetFileExInfoStandard, &data) || !data.nFileSizeLow) continue;
        handle = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
        if (handle == INVALID_HANDLE_VALUE) continue;
        if (!ReadFile(handle, text, size - 1, &read, NULL)) read = 0;
        CloseHandle(handle);
        text[read] = 0;
        return read != 0;
    }
    return FALSE;
}

/* The drive letter mountmgr.sys has given DEVICE, mounted on MOUNT_POINT, within
 * five seconds; 0 if none. */
static WCHAR drive_of(const char *device, const char *mount_point)
{
    union { struct unix_drive drive; char bytes[1024]; } out;
    struct unix_drive in = {0};
    HANDLE manager;
    DWORD waited, read;
    WCHAR letter, found = 0;

    manager = CreateFileW(L"\\\\.\\MountPointManager", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, 0, NULL);
    if (manager == INVALID_HANDLE_VALUE) return 0;
    for (waited = 0; !found && waited < 5000; waited += 100, Sleep(100))
    {
        for (letter = 'D'; !found && letter <= 'Z'; letter++)
        {
            in.letter = letter;
            memset(&out, 0, sizeof(out));
            if (!DeviceIoControl(manager, IOCTL_MOUNTMGR_QUERY_UNIX_DRIVE, &in, sizeof(in), &out, sizeof(out),
                                 &read, NULL)) continue;
            if (out.drive.device_offset && out.drive.mount_point_offset &&
                !strcmp(out.bytes + out.drive.device_offset, device) &&
                !strcmp(out.bytes + out.drive.mount_point_offset, mount_point))
                found = letter;
        }
    }
    CloseHandle(manager);
    return found;
}

/* Why a mounted disc has no drive, for the session's log. */
static void log_no_drive(const char *device, const char *mount_point)
{
    typedef int (CDECL *debug_output)(const char *);
    debug_output output = (debug_output)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "__wine_dbg_output");
    char message[640];

    snprintf(message, sizeof(message), "linux-launch: mountmgr gave %.64s (%.480s) no drive letter within 5 s; "
             "opening the folder\n", device, mount_point);
    if (output) output(message);
}

/* Open an Explorer window of the folder PATH. By starting XP's Explorer: opening
 * the folder as a document goes over DDE, which fails from a program that is not
 * the shell ("DDE failure"), and "explorer.exe" would be Wine's. */
static void open_folder(const WCHAR *path)
{
    WCHAR argument[MAX_PATH + 8], program[MAX_PATH];
    DWORD size;

    /* The shell's folder windows: the session names its program (C:\xp\xp-explorer.exe,
     * C:\ros\ros-explorer.exe, C:\w7\w7-explorer.exe); XP's without a session. */
    size = GetEnvironmentVariableW(L"WIN4WINE_FOLDER_SHELL", program, MAX_PATH);
    if (!size || size >= MAX_PATH) wcscpy(program, L"C:\\xp\\xp-explorer.exe");
    /* Quotes only around a path with spaces (a mount point's folder, which ends
     * in no backslash): XP's Explorer takes "E:\" as it is, ReactOS's reads the
     * backslash as escaping the quote. */
    _snwprintf(argument, MAX_PATH + 8, wcschr(path, ' ') ? L"\"%ls\"" : L"%ls", path);
    argument[MAX_PATH + 7] = 0;
    ShellExecuteW(NULL, NULL, program, argument, NULL, SW_SHOWNORMAL);
}

/* Whether a drive that arrives gets XP's AutoPlay: xptray.exe is there to hear
 * of it, and autoplay.exe beside this program. */
static BOOL autoplay_runs(void)
{
    WCHAR path[MAX_PATH];
    DWORD size = GetModuleFileNameW(NULL, path, MAX_PATH);

    if (!size || size >= MAX_PATH - 16 || !wcsrchr(path, '\\')) return FALSE;
    wcscpy(wcsrchr(path, '\\') + 1, L"autoplay.exe");
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES && FindWindowW(L"XPTrayHelper", NULL);
}

/* Whether Windows 2000's AutoRun (autoplay.exe --watch) runs ROOT's: it is
 * there, and the disc has an AutoRun. */
static BOOL autorun_runs(const WCHAR *root)
{
    WCHAR inf[16], line[8];

    if (!FindWindowW(L"Win4WineAutoRun", NULL)) return FALSE;
    wcscpy(inf, root);
    wcscat(inf, L"autorun.inf");
    if (GetPrivateProfileStringW(L"autorun", L"open", L"", line, ARRAYSIZE(line), inf)) return TRUE;
    return GetPrivateProfileStringW(L"autorun", L"shellexecute", L"", line, ARRAYSIZE(line), inf) > 0;
}

static void open_disc(const char *device, const char *mount_point, BOOL new)
{
    typedef WCHAR *(CDECL *dos_file_name)(const char *);
    WCHAR root[] = L"D:\\", *folder;
    dos_file_name get;

    if ((root[0] = drive_of(device, mount_point)))
    {
        /* A new disc is AutoPlay's: its AutoRun, its dialog or its window. */
        if (new && (autoplay_runs() || autorun_runs(root))) return;
        if (new) Sleep(SETTLE_MS);
        open_folder(root);
        return;
    }
    log_no_drive(device, mount_point);
    get = (dos_file_name)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_dos_file_name");
    if (get && (folder = get(mount_point)))
    {
        open_folder(folder);
        HeapFree(GetProcessHeap(), 0, folder);
    }
}

static int mount_iso(WCHAR *path)
{
    static WCHAR line[20000];
    static char result[8192];
    WCHAR full[MAX_PATH], script[MAX_PATH], temp[MAX_PATH], answer[MAX_PATH], message[2048], reason[1024], *name;
    char *image, *helper = NULL, *reply = NULL, *device, *mount_point, *end;
    DWORD size, attributes;
    BOOL new = FALSE;
    int started = 1;

    path = unquoted(path);
    if (!*path) return 2;
    size = GetFullPathNameW(path, MAX_PATH, full, NULL);
    attributes = size && size < MAX_PATH ? GetFileAttributesW(full) : INVALID_FILE_ATTRIBUTES;
    image = attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY) ?
            unix_name(full) : NULL;
    if (!image)
    {
        _snwprintf(message, 2048, T("%.400ls is not on the Linux file system, so it cannot be mounted.",
                                   "%.400ls は Linux のファイル システムにないので、マウントできません。"), path);
        message[2047] = 0;
        return not_mounted(message);
    }
    name = wcsrchr(full, '\\');
    name = name ? name + 1 : full;

    /* iso-mount lies beside this program; its result goes into a temporary file. */
    size = GetModuleFileNameW(NULL, script, MAX_PATH);
    if (size && size < MAX_PATH - 16 && wcsrchr(script, '\\'))
    {
        wcscpy(wcsrchr(script, '\\') + 1, L"iso-mount");
        helper = unix_name(script);
    }
    if (GetTempPathW(MAX_PATH, temp) && GetTempFileNameW(temp, L"iso", 0, answer))
        reply = unix_name(answer);
    wcscpy(line, L"/usr/bin/env -u WINEDEBUG");
    if (helper && reply && append_argument(line, 20000, helper) && append_argument(line, 20000, image) &&
        append_argument(line, 20000, reply))
        /* Not in the image's folder: that may be on a disc that is to be ejected. */
        started = start(line, L"C:\\");
    HeapFree(GetProcessHeap(), 0, image);
    if (started)
    {
        if (reply) DeleteFileW(answer);
        _snwprintf(message, 2048, T("%.400ls could not be mounted.", "%.400ls をマウントできませんでした。"), name);
        message[2047] = 0;
        return not_mounted(message);
    }

    if (!read_result(answer, result, sizeof(result))) strcpy(result, "error\nThere was no answer within a minute.\n");
    DeleteFileW(answer);
    if (!strncmp(result, "ok\n", 3) && (end = strchr(device = result + 3, '\n')))
    {
        *end = 0;
        mount_point = end + 1;
        if ((end = strchr(mount_point, '\n')))
        {
            *end = 0;
            new = !strncmp(end + 1, "new", 3);
        }
        open_disc(device, mount_point, new);
        return 0;
    }
    end = !strncmp(result, "error\n", 6) ? result + 6 : result;
    if (!MultiByteToWideChar(CP_UTF8, 0, end, -1, reason, 1024)) wcscpy(reason, T("The reason does not fit here.", "理由を表示できません。"));
    _snwprintf(message, 2048, T("%.400ls could not be mounted:\n\n%ls", "%.400ls をマウントできませんでした:\n\n%ls"), name, reason);
    message[2047] = 0;
    return not_mounted(message);
}

/* linux-launch.exe --app NAME FILE (or --associate NAME FILE): start the Linux
 * application NAME (a desktop entry ID) with FILE, or make it FILE's default
 * application; for "Open With" (session/open-with.c). */
static int app_action(BOOL associate)
{
    static WCHAR line[20000];
    int argc, result = 1, length;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    WCHAR full[MAX_PATH];
    DWORD size;
    char *helper = NULL, *file = NULL, *id = NULL;

    if (!argv || argc < 4)
    {
        LocalFree(argv);
        return 2;
    }
    size = GetFullPathNameW(argv[3], MAX_PATH, full, NULL);
    if (size && size < MAX_PATH)
        file = unix_name(full);
    length = WideCharToMultiByte(CP_UTF8, 0, argv[2], -1, NULL, 0, NULL, NULL);
    if (length)
    {
        id = malloc(length);
        WideCharToMultiByte(CP_UTF8, 0, argv[2], -1, id, length, NULL, NULL);
    }
    helper = open_helper();
    if (file && id && helper)
    {
        wcscpy(line, L"/usr/bin/env -u WINEDEBUG ");
        if (append_argument(line, 20000, helper) &&
            append_argument(line, 20000, associate ? "--associate" : "--app") &&
            append_argument(line, 20000, id) && append_argument(line, 20000, file))
            result = start(line, NULL);
    }
    HeapFree(GetProcessHeap(), 0, helper);
    HeapFree(GetProcessHeap(), 0, file);
    free(id);
    LocalFree(argv);
    return result;
}

/* linux-launch.exe --desktop-icon DESKTOP ICO: make ICO from the desktop
 * entry's Icon, for the icon handler (session/desktop-icon.c). The paths are
 * Windows ones; the native desktop-icon helper does the conversion. */
static int desktop_icon(void)
{
    static WCHAR line[20000], program[MAX_PATH];
    int argc;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    WCHAR full[MAX_PATH];
    DWORD size;
    char *helper = NULL, *desktop = NULL, *target = NULL;
    int result = 1;

    if (!argv || argc < 4)
    {
        LocalFree(argv);
        return 2;
    }
    size = GetFullPathNameW(argv[2], MAX_PATH, full, NULL);
    if (size && size < MAX_PATH)
        desktop = unix_name(full);
    size = GetFullPathNameW(argv[3], MAX_PATH, full, NULL);
    if (size && size < MAX_PATH)
        target = unix_name(full);
    if (!desktop || !target)
        goto done;

    size = GetModuleFileNameW(NULL, program, MAX_PATH);
    if (size && size < MAX_PATH - 16 && wcsrchr(program, '\\'))
    {
        wcscpy(wcsrchr(program, '\\') + 1, L"desktop-icon");
        if (GetFileAttributesW(program) != INVALID_FILE_ATTRIBUTES)
            helper = unix_name(program);
    }
    if (!helper && GetFileAttributesW(L"C:\\xp\\linux-apps\\desktop-icon") != INVALID_FILE_ATTRIBUTES)
    {
        wcscpy(program, L"C:\\xp\\linux-apps\\desktop-icon");
        helper = unix_name(program);
    }
    if (!helper)
        goto done;
    wcscpy(line, L"/usr/bin/env -u WINEDEBUG ");
    if (append_argument(line, 20000, helper) && append_argument(line, 20000, desktop) &&
        append_argument(line, 20000, target))
        result = run_wait(line) < 0 ? 1 : 0;
    else
        result = 1;

done:
    HeapFree(GetProcessHeap(), 0, helper);
    HeapFree(GetProcessHeap(), 0, desktop);
    HeapFree(GetProcessHeap(), 0, target);
    LocalFree(argv);
    return result;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, WCHAR *unused, int show)
{
    static const WCHAR unreachable_option[] = L"--unreachable ";
    static const WCHAR terminal_option[] = L"--terminal ";
    static const WCHAR mount_option[] = L"--mount-iso ";
    static const WCHAR open_option[] = L"--open ";
    static const WCHAR desktop_option[] = L"--desktop ";
    static const WCHAR desktop_icon_option[] = L"--desktop-icon ";
    static const WCHAR app_option[] = L"--app ";
    static const WCHAR associate_option[] = L"--associate ";
    static const WCHAR refresh_option[] = L"--refresh";
    /* The XP session's debug channels are for its own logs, not for Linux programs. */
    static const WCHAR prefix[] = L"/usr/bin/env -u WINEDEBUG ";
    WCHAR *rest = arguments(GetCommandLineW()), *line;
    size_t length = wcslen(prefix) + wcslen(rest) + 1;
    int result;
    (void)instance; (void)previous; (void)unused; (void)show;
    if (!wcsncmp(rest, unreachable_option, wcslen(unreachable_option)))
        return unreachable(rest + wcslen(unreachable_option));
    if (!wcsncmp(rest, terminal_option, wcslen(terminal_option)))
        return terminal(rest + wcslen(terminal_option));
    if (!wcsncmp(rest, mount_option, wcslen(mount_option)))
        return mount_iso(rest + wcslen(mount_option));
    if (!wcsncmp(rest, open_option, wcslen(open_option)))
        return open_path(rest + wcslen(open_option), FALSE);
    if (!wcsncmp(rest, desktop_option, wcslen(desktop_option)))
        return open_path(rest + wcslen(desktop_option), TRUE);
    if (!wcsncmp(rest, desktop_icon_option, wcslen(desktop_icon_option)))
        return desktop_icon();
    if (!wcsncmp(rest, app_option, wcslen(app_option)))
        return app_action(FALSE);
    if (!wcsncmp(rest, associate_option, wcslen(associate_option)))
        return app_action(TRUE);
    if (!wcscmp(rest, refresh_option))
        return refresh_shell();
    if (!*rest || !(line = malloc(length * sizeof(WCHAR)))) return 2;
    wcscpy(line, prefix);
    wcscat(line, rest);
    result = start(line, NULL);
    free(line);
    return result;
}
