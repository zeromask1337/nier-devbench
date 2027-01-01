// DevBench only. NieRAutomata's sole d3d11.dll import forwards to Proton's
// original system32 DLL. Load the independently staged optimizer once,
// outside loader lock, with no companion dependency or DXVK modifications.
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <wchar.h>

typedef const char *(WINAPI *Initialize)(void);
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static PFN_D3D11_CREATE_DEVICE create_device;

static BOOL CALLBACK initialize(PINIT_ONCE state, void *arg, void **context) {
    (void)state; (void)arg; (void)context;
    wchar_t path[2048];
    DWORD n = GetSystemDirectoryW(path, ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(path) - 16) return FALSE;
    wcscpy(path + n, L"\\d3d11.dll");
    HMODULE system = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!system) return FALSE;
    create_device = (PFN_D3D11_CREATE_DEVICE)(void *)GetProcAddress(system, "D3D11CreateDevice");
    if (!create_device || create_device == D3D11CreateDevice) return FALSE;

    n = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(path) - 24) return TRUE;
    wchar_t *base = wcsrchr(path, L'\\');
    if (!base || wcscmp(base + 1, L"NieRAutomata.exe")) return TRUE;
    wcscpy(base + 1, L"nier_engine_opt.dll");
    HMODULE host = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!host) return TRUE;
    wchar_t actual[2048];
    n = GetModuleFileNameW(host, actual, ARRAYSIZE(actual));
    if (!n || n >= ARRAYSIZE(actual) || _wcsicmp(actual, path)) {
        FreeLibrary(host);
        return TRUE;
    }
    Initialize init = (Initialize)(void *)GetProcAddress(host, "NvrEngineOptInitializeV1");
    const char *json = init ? init() : NULL;
    if (!json) {
        FreeLibrary(host);
        return TRUE;
    }
    if (strlen(json) > 4000) return TRUE;
    n = GetEnvironmentVariableW(L"NVR_ENGINE_STATUS_LOG", path, ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(path)) return TRUE;
    HANDLE log = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (log != INVALID_HANDLE_VALUE) {
        static const char prefix[] = "info:  nier_engine_opt ";
        DWORD wrote;
        WriteFile(log, prefix, sizeof(prefix)-1, &wrote, NULL);
        WriteFile(log, json, (DWORD)strlen(json), &wrote, NULL);
        WriteFile(log, "\n", 1, &wrote, NULL);
        CloseHandle(log);
    }
    return TRUE;
}

__declspec(dllexport) HRESULT WINAPI D3D11CreateDevice(
    IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT num_levels, UINT sdk, ID3D11Device **device,
    D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **immediate) {
    if (!InitOnceExecuteOnce(&once, initialize, NULL, NULL)) return E_FAIL;
    return create_device(adapter, type, software, flags, levels, num_levels, sdk, device, level, immediate);
}
