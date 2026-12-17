/* "Open With" for the shell's files: choose a Linux application (the Start
 * menu's Linux programs) or a Windows program, as XP's Open With dialog does.
 *
 *   open-with.exe FILE
 *
 * The Linux applications come from C:\xp\linux-apps\open-with.tsv, which
 * session/file-associations.c writes from the Start menu's state.json; the
 * chosen one is started through linux-launch.exe --app ID FILE. The Windows
 * programs come from HKEY_CLASSES_ROOT\Applications. "Browse..." starts any
 * program chosen from a file dialog. The checkbox makes the Linux application
 * the file type's default (linux-launch.exe --associate).
 *
 * bridge-wm/build.sh builds it into .local/bridge/open-with.exe. */
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define IDC_LIST 1001
#define IDC_ALWAYS 1002
#define IDC_BROWSE 1003
#define IDC_FILE 1004

typedef struct
{
    WCHAR name[160];
    WCHAR value[MAX_PATH];
    BOOL linux;
} Candidate;

static Candidate *candidates;
static int candidate_count;
static WCHAR file[MAX_PATH];

static void add_candidate(const WCHAR *name, const WCHAR *value, BOOL linux)
{
    Candidate *candidate;

    if (candidate_count >= 500 || !name || !*name || !value || !*value)
        return;
    candidate = &candidates[candidate_count++];
    lstrcpynW(candidate->name, name, ARRAYSIZE(candidate->name));
    lstrcpynW(candidate->value, value, ARRAYSIZE(candidate->value));
    candidate->linux = linux;
}

static WCHAR *module_file(WCHAR *buffer, DWORD size, const WCHAR *name)
{
    WCHAR *slash;

    if (!GetModuleFileNameW(NULL, buffer, size) || !(slash = wcsrchr(buffer, '\\')))
    {
        wcscpy(buffer, L"C:\\xp\\linux-apps\\");
        slash = buffer + wcslen(buffer);
    } else
        slash++;
    lstrcpynW(slash, name, size - (slash - buffer));
    return buffer;
}

/* The Linux applications of the Start menu (session/linux-apps.c). */
static void read_linux_apps(void)
{
    WCHAR path[MAX_PATH];
    HANDLE handle;
    DWORD size, read = 0;
    char *data;
    WCHAR *wide;

    module_file(path, ARRAYSIZE(path), L"open-with.tsv");
    if ((handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              0, NULL)) == INVALID_HANDLE_VALUE)
        return;
    size = GetFileSize(handle, NULL);
    if (size == INVALID_FILE_SIZE || size > 1024 * 1024 || !(data = malloc(size + 1)))
    {
        CloseHandle(handle);
        return;
    }
    if (!ReadFile(handle, data, size, &read, NULL))
        read = 0;
    CloseHandle(handle);
    data[read] = 0;
    wide = malloc((read + 1) * sizeof(WCHAR));
    if (wide && MultiByteToWideChar(CP_UTF8, 0, data, -1, wide, read + 1))
    {
        WCHAR *line = wide;
        while (*line)
        {
            WCHAR *next = wcschr(line, '\n'), *tab;
            if (next) *next++ = 0;
            if ((tab = wcschr(line, '\t')))
            {
                WCHAR *rest;
                *tab++ = 0;
                rest = wcschr(tab, '\t');
                if (rest) *rest = 0;
                if (line[0])
                    add_candidate(line, tab, TRUE);
            }
            line = next ? next : line + wcslen(line);
        }
    }
    free(wide);
    free(data);
}

/* The Windows programs registered in HKEY_CLASSES_ROOT\Applications. */
static void read_windows_apps(void)
{
    HKEY key;
    DWORD index = 0;
    WCHAR name[128];

    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Applications", 0, KEY_READ, &key) != ERROR_SUCCESS)
        return;
    for (;;)
    {
        DWORD length = ARRAYSIZE(name);
        WCHAR friendly[160], upper[128];
        DWORD size = sizeof(friendly);
        if (RegEnumKeyExW(key, index++, name, &length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        lstrcpynW(upper, name, ARRAYSIZE(upper));
        CharUpperW(upper);
        if (!wcsstr(upper, L".EXE"))
            continue;
        if (RegGetValueW(key, name, L"FriendlyAppName", RRF_RT_REG_SZ, NULL, friendly, &size) != ERROR_SUCCESS ||
            !*friendly)
            lstrcpynW(friendly, name, ARRAYSIZE(friendly));
        add_candidate(friendly, name, FALSE);
    }
    RegCloseKey(key);
}

static void fill_list(HWND dialog)
{
    int i;

    candidates = calloc(500, sizeof(*candidates));
    candidate_count = 0;
    read_linux_apps();
    read_windows_apps();
    for (i = 0; i < candidate_count; i++)
    {
        LRESULT item = SendDlgItemMessageW(dialog, IDC_LIST, LB_ADDSTRING, 0, (LPARAM)candidates[i].name);
        if (item != LB_ERR)
            SendDlgItemMessageW(dialog, IDC_LIST, LB_SETITEMDATA, item, (LPARAM)i);
    }
    if (candidate_count)
        SendDlgItemMessageW(dialog, IDC_LIST, LB_SETCURSEL, 0, 0);
}

static void start_linux(const WCHAR *id, const WCHAR *target)
{
    WCHAR launcher[MAX_PATH], line[2 * MAX_PATH + 64];
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;

    module_file(launcher, ARRAYSIZE(launcher), L"linux-launch.exe");
    swprintf(line, ARRAYSIZE(line), L"\"%ls\" --app \"%ls\" \"%ls\"", launcher, id, target);
    if (CreateProcessW(launcher, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
    {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

static void associate_linux(const WCHAR *id, const WCHAR *target)
{
    WCHAR launcher[MAX_PATH], line[2 * MAX_PATH + 64];
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;

    module_file(launcher, ARRAYSIZE(launcher), L"linux-launch.exe");
    swprintf(line, ARRAYSIZE(line), L"\"%ls\" --associate \"%ls\" \"%ls\"", launcher, id, target);
    if (CreateProcessW(launcher, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
    {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

static void open_with(const WCHAR *program, const WCHAR *target)
{
    WCHAR quoted[MAX_PATH + 4];
    _snwprintf(quoted, ARRAYSIZE(quoted), L"\"%ls\"", target);
    quoted[ARRAYSIZE(quoted) - 1] = 0;
    ShellExecuteW(NULL, L"open", program, quoted, NULL, SW_SHOWNORMAL);
}

static void browse(HWND dialog)
{
    OPENFILENAMEW info = {.lStructSize = sizeof(info)};
    WCHAR program[MAX_PATH] = {0};

    info.hwndOwner = dialog;
    info.lpstrFilter = L"Programs\0*.exe\0All files\0*.*\0";
    info.lpstrFile = program;
    info.nMaxFile = ARRAYSIZE(program);
    info.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&info))
    {
        open_with(program, file);
        EndDialog(dialog, IDOK);
    }
}

static void choose(HWND dialog)
{
    LRESULT item = SendDlgItemMessageW(dialog, IDC_LIST, LB_GETCURSEL, 0, 0);
    LRESULT data;
    Candidate *candidate;
    BOOL always;

    if (item == LB_ERR)
        return;
    data = SendDlgItemMessageW(dialog, IDC_LIST, LB_GETITEMDATA, item, 0);
    if (data == LB_ERR || data < 0 || data >= candidate_count)
        return;
    candidate = &candidates[data];
    always = IsDlgButtonChecked(dialog, IDC_ALWAYS) == BST_CHECKED;
    if (candidate->linux)
    {
        start_linux(candidate->value, file);
        if (always)
            associate_linux(candidate->value, file);
    } else
        open_with(candidate->value, file);
    EndDialog(dialog, IDOK);
}

static INT_PTR CALLBACK dialog_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
    (void)lparam;
    switch (message)
    {
    case WM_INITDIALOG:
        SetDlgItemTextW(dialog, IDC_FILE, file);
        fill_list(dialog);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wparam))
        {
        case IDOK: choose(dialog); return TRUE;
        case IDCANCEL: EndDialog(dialog, IDCANCEL); return TRUE;
        case IDC_BROWSE: browse(dialog); return TRUE;
        case IDC_LIST:
            if (HIWORD(wparam) == LBN_DBLCLK) choose(dialog);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, WCHAR *unused, int show)
{
    int argc;
    WCHAR **argv;
    (void)previous; (void)unused; (void)show;

    if (FAILED(CoInitialize(NULL))) return 2;
    if ((argv = CommandLineToArgvW(GetCommandLineW(), &argc)) && argc > 1)
        lstrcpynW(file, argv[1], ARRAYSIZE(file));
    LocalFree(argv);
    if (!*file)
        return 2;
    DialogBoxParamW(instance, MAKEINTRESOURCEW(1), NULL, dialog_proc, 0);
    free(candidates);
    CoUninitialize();
    return 0;
}
