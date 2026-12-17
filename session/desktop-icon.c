/* Show a .desktop file's own Icon in Explorer (an icon handler shell extension).
 *
 * A .desktop file is a shortcut on the Windows side (session/file-associations.c
 * gives it the Win4Wine.DesktopEntry class), but the shell shows the class's
 * icon for every entry. This handler is registered as that class's IconHandler
 * and returns a per-file .ico, converted from the [Desktop Entry] group's Icon
 * by linux-launch.exe --desktop-icon (session/desktop-icon.c, the native
 * helper, uses linux-apps --icon). The .ico is kept under the prefix's
 * C:\xp\linux-apps\desktop-icons and made again when the .desktop file is newer.
 *
 * bridge-wm/build.sh builds it into .local/bridge/desktop-icon.dll (32-bit) and
 * .local/bridge/desktop-icon64.dll (64-bit, for Windows 7's shell). */
#ifndef UNICODE
#define UNICODE
#endif
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stdio.h>
#include <wchar.h>

/* {6E6D3C8B-2F4A-4D7E-9E4B-5A1C7D2B8F31} */
static const GUID CLSID_DesktopIcon =
    {0x6e6d3c8b, 0x2f4a, 0x4d7e, {0x9e, 0x4b, 0x5a, 0x1c, 0x7d, 0x2b, 0x8f, 0x31}};

static HINSTANCE module;
static LONG objects;

typedef struct
{
    IExtractIconW extract;
    IPersistFile persist;
    LONG references;
    WCHAR *path;
} DesktopIcon;

static DesktopIcon *from_extract(IExtractIconW *iface)
{
    return CONTAINING_RECORD(iface, DesktopIcon, extract);
}

static DesktopIcon *from_persist(IPersistFile *iface)
{
    return CONTAINING_RECORD(iface, DesktopIcon, persist);
}

static ULONG WINAPI icon_AddRef(IExtractIconW *iface)
{
    return InterlockedIncrement(&from_extract(iface)->references);
}

static ULONG WINAPI persist_AddRef(IPersistFile *iface)
{
    return InterlockedIncrement(&from_persist(iface)->references);
}

static ULONG WINAPI icon_Release(IExtractIconW *iface)
{
    DesktopIcon *icon = from_extract(iface);
    ULONG left = InterlockedDecrement(&icon->references);
    if (!left)
    {
        free(icon->path);
        free(icon);
        InterlockedDecrement(&objects);
    }
    return left;
}

static ULONG WINAPI persist_Release(IPersistFile *iface)
{
    return icon_Release(&from_persist(iface)->extract);
}

static HRESULT WINAPI icon_QueryInterface(IExtractIconW *iface, REFIID iid, void **out)
{
    DesktopIcon *icon = from_extract(iface);
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IExtractIconW))
        *out = &icon->extract;
    else if (IsEqualIID(iid, &IID_IPersistFile))
        *out = &icon->persist;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    icon_AddRef(iface);
    return S_OK;
}

static HRESULT WINAPI persist_QueryInterface(IPersistFile *iface, REFIID iid, void **out)
{
    return icon_QueryInterface(&from_persist(iface)->extract, iid, out);
}

/* FNV-1a of the desktop file's path, so every item has a cache name. */
static DWORD hash_path(const WCHAR *text)
{
    DWORD hash = 2166136261u;
    for (; *text; text++)
    {
        hash ^= (unsigned short)*text;
        hash *= 16777619u;
    }
    return hash;
}

static void cache_paths(DesktopIcon *icon, WCHAR *directory, size_t directory_size, WCHAR *file, size_t file_size)
{
    WCHAR module_path[MAX_PATH], *slash;

    if (GetModuleFileNameW(module, module_path, MAX_PATH) && (slash = wcsrchr(module_path, '\\')))
    {
        *slash = 0;
        _snwprintf(directory, directory_size, L"%ls\\desktop-icons", module_path);
    }
    else
        wcsncpy(directory, L"C:\\xp\\linux-apps\\desktop-icons", directory_size);
    directory[directory_size - 1] = 0;
    _snwprintf(file, file_size, L"%ls\\%08lx.ico", directory, (unsigned long)hash_path(icon->path));
    file[file_size - 1] = 0;
}

/* Whether CACHE is at least as new as DESKTOP. */
static BOOL cache_is_current(const WCHAR *desktop, const WCHAR *cache)
{
    WIN32_FILE_ATTRIBUTE_DATA a, b;
    if (!GetFileAttributesExW(desktop, GetFileExInfoStandard, &a) ||
        !GetFileAttributesExW(cache, GetFileExInfoStandard, &b))
        return FALSE;
    return CompareFileTime(&b.ftLastWriteTime, &a.ftLastWriteTime) >= 0;
}

static BOOL make_icon(const WCHAR *desktop, const WCHAR *cache)
{
    WCHAR launcher[MAX_PATH], line[2 * MAX_PATH + 64], *slash;
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION process;
    DWORD waited;

    if (GetModuleFileNameW(module, launcher, MAX_PATH) && (slash = wcsrchr(launcher, '\\')))
    {
        wcscpy(slash + 1, L"linux-launch.exe");
        if (GetFileAttributesW(launcher) == INVALID_FILE_ATTRIBUTES)
            wcscpy(launcher, L"C:\\xp\\linux-apps\\linux-launch.exe");
    }
    else
        wcscpy(launcher, L"C:\\xp\\linux-apps\\linux-launch.exe");
    _snwprintf(line, ARRAYSIZE(line), L"\"%ls\" --desktop-icon \"%ls\" \"%ls\"", launcher, desktop, cache);
    line[ARRAYSIZE(line) - 1] = 0;
    if (!CreateProcessW(launcher, line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &process))
        return FALSE;
    /* The native helper converts the icon; waiting keeps the shell's request
     * synchronous and the next one cached. */
    waited = WaitForSingleObject(process.hProcess, 30000);
    if (waited == WAIT_TIMEOUT)
        TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return GetFileAttributesW(cache) != INVALID_FILE_ATTRIBUTES;
}

static HRESULT WINAPI icon_GetIconLocation(IExtractIconW *iface, UINT flags, WCHAR *file, UINT size, int *index,
                                           UINT *icon_flags)
{
    DesktopIcon *icon = from_extract(iface);
    WCHAR directory[MAX_PATH], cache[MAX_PATH];
    (void)flags;

    if (!icon->path || !*icon->path)
        return S_FALSE;
    cache_paths(icon, directory, ARRAYSIZE(directory), cache, ARRAYSIZE(cache));
    CreateDirectoryW(directory, NULL);
    if (!cache_is_current(icon->path, cache) && !make_icon(icon->path, cache) &&
        GetFileAttributesW(cache) == INVALID_FILE_ATTRIBUTES)
        return S_FALSE;
    if (!*cache || wcslen(cache) >= size)
        return S_FALSE;
    wcscpy(file, cache);
    *index = 0;
    *icon_flags = 0;
    return S_OK;
}

static HRESULT WINAPI icon_Extract(IExtractIconW *iface, LPCWSTR file, UINT index, HICON *large, HICON *small,
                                   UINT size)
{
    (void)iface; (void)file; (void)size;
    *large = *small = NULL;
    if (index) return S_FALSE;
    return S_FALSE;
}

static HRESULT WINAPI persist_GetClassID(IPersistFile *iface, CLSID *clsid)
{
    (void)iface;
    *clsid = CLSID_DesktopIcon;
    return S_OK;
}

static HRESULT WINAPI persist_IsDirty(IPersistFile *iface)
{
    (void)iface;
    return S_FALSE;
}

static HRESULT WINAPI persist_Load(IPersistFile *iface, LPCOLESTR file, DWORD mode)
{
    DesktopIcon *icon = from_persist(iface);
    (void)mode;
    free(icon->path);
    icon->path = file ? _wcsdup(file) : NULL;
    return S_OK;
}

static HRESULT WINAPI persist_Save(IPersistFile *iface, LPCOLESTR file, BOOL remember)
{
    (void)iface; (void)file; (void)remember;
    return E_NOTIMPL;
}

static HRESULT WINAPI persist_SaveCompleted(IPersistFile *iface, LPCOLESTR file)
{
    (void)iface; (void)file;
    return S_OK;
}

static HRESULT WINAPI persist_GetCurFile(IPersistFile *iface, LPOLESTR *file)
{
    DesktopIcon *icon = from_persist(iface);
    if (!icon->path)
    {
        *file = NULL;
        return S_FALSE;
    }
    *file = CoTaskMemAlloc((wcslen(icon->path) + 1) * sizeof(WCHAR));
    if (!*file) return E_OUTOFMEMORY;
    wcscpy(*file, icon->path);
    return S_OK;
}

/* mingw's IExtractIconWVtbl leaves the IUnknown methods to C++ inheritance;
 * the C vtable has them first, so name them here and cast where it is used. */
typedef struct
{
    HRESULT (WINAPI *QueryInterface)(IExtractIconW *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IExtractIconW *);
    ULONG (WINAPI *Release)(IExtractIconW *);
    HRESULT (WINAPI *GetIconLocation)(IExtractIconW *, UINT, WCHAR *, UINT, int *, UINT *);
    HRESULT (WINAPI *Extract)(IExtractIconW *, LPCWSTR, UINT, HICON *, HICON *, UINT);
} DesktopIconVtbl;

static DesktopIconVtbl extract_vtbl =
{
    icon_QueryInterface,
    icon_AddRef,
    icon_Release,
    icon_GetIconLocation,
    icon_Extract,
};

static IPersistFileVtbl persist_vtbl =
{
    persist_QueryInterface,
    persist_AddRef,
    persist_Release,
    persist_GetClassID,
    persist_IsDirty,
    persist_Load,
    persist_Save,
    persist_SaveCompleted,
    persist_GetCurFile,
};

typedef struct
{
    IClassFactory factory;
} Factory;

static HRESULT WINAPI factory_QueryInterface(IClassFactory *iface, REFIID iid, void **out)
{
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IClassFactory))
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    *out = iface;
    return S_OK;
}

static ULONG WINAPI factory_AddRef(IClassFactory *iface)
{
    (void)iface;
    return 2;
}

static ULONG WINAPI factory_Release(IClassFactory *iface)
{
    (void)iface;
    return 1;
}

static HRESULT WINAPI factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID iid, void **out)
{
    DesktopIcon *icon;
    HRESULT result;

    (void)iface;
    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    if (!(icon = calloc(1, sizeof(*icon)))) return E_OUTOFMEMORY;
    icon->extract.lpVtbl = (IExtractIconWVtbl *)&extract_vtbl;
    icon->persist.lpVtbl = &persist_vtbl;
    icon->references = 1;
    InterlockedIncrement(&objects);
    result = icon_QueryInterface(&icon->extract, iid, out);
    icon_Release(&icon->extract);
    return result;
}

static HRESULT WINAPI factory_LockServer(IClassFactory *iface, BOOL lock)
{
    (void)iface; (void)lock;
    return S_OK;
}

static IClassFactoryVtbl factory_vtbl =
{
    factory_QueryInterface,
    factory_AddRef,
    factory_Release,
    factory_CreateInstance,
    factory_LockServer,
};

static Factory class_factory = {{&factory_vtbl}};

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, LPVOID *out)
{
    if (!IsEqualCLSID(clsid, &CLSID_DesktopIcon))
    {
        *out = NULL;
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    return IClassFactory_QueryInterface(&class_factory.factory, iid, out);
}

STDAPI DllCanUnloadNow(void)
{
    return objects ? S_FALSE : S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
    {
        module = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
