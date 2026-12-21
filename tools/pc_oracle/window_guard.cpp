// Windowed-only guarantee. Nothing here trusts the ini or the command line:
// the D3D9 present parameters are rewritten in process, the display mode API
// is replaced, and the process ends itself on anything unexpected.
#include "guard.h"
#include <d3d9.h>

namespace oracle {
namespace {
constexpr UINT kWidth = 640, kHeight = 360;

[[noreturn]] void fatal(const char* why) {
    logf("FATAL %s", why);
    TerminateProcess(GetCurrentProcess(), 95);
    for (;;) Sleep(1000);
}

// Replaces a whole function; there is no path back to the original.
bool replace(const wchar_t* dll, const char* name, const void* mine) {
    HMODULE m = LoadLibraryW(dll);
    auto* at = m ? reinterpret_cast<uint8_t*>(GetProcAddress(m, name)) : nullptr;
    DWORD old;
    if (!at || !VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    const int32_t rel = int32_t(reinterpret_cast<const uint8_t*>(mine) - (at + 5));
    at[0] = 0xe9;
    memcpy(at + 1, &rel, 4);
    VirtualProtect(at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    return at[0] == 0xe9 && !memcmp(at + 1, &rel, 4);
}

LONG WINAPI no_mode_2(void*, DWORD) { logf("blocked ChangeDisplaySettings"); return DISP_CHANGE_FAILED; }
LONG WINAPI no_mode_5(const void*, void*, HWND, DWORD, void*) { logf("blocked ChangeDisplaySettingsEx"); return DISP_CHANGE_FAILED; }
LONG WINAPI no_config(UINT32, void*, UINT32, void*, UINT32) { logf("blocked SetDisplayConfig"); return ERROR_ACCESS_DENIED; }
HRESULT WINAPI no_ex(UINT, void** out) { if (out) *out = nullptr; return D3DERR_NOTAVAILABLE; }
HRESULT WINAPI no_factory(const void*, void**) { fatal("DXGI requested; only D3D9 windowed is allowed"); }

void force_window(D3DPRESENT_PARAMETERS* p, const char* where) {
    if (!p) fatal("no present parameters");
    logf("%s asked windowed=%d %ux%u hz=%u", where, p->Windowed, p->BackBufferWidth, p->BackBufferHeight,
         p->FullScreen_RefreshRateInHz);
    p->Windowed = TRUE;
    p->FullScreen_RefreshRateInHz = 0;
    p->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    if (p->BackBufferWidth > kWidth || p->BackBufferHeight > kHeight || !p->BackBufferWidth)
        fatal("back buffer larger than 640x360");
}

template<class F> F hook_slot(void* object, int slot, F mine) {
    auto* table = *reinterpret_cast<uint32_t**>(object);
    const auto previous = reinterpret_cast<F>(table[slot]);
    if (previous == mine) return nullptr;
    if (!poke(uint32_t(table + slot), reinterpret_cast<void*>(mine)) ||
        table[slot] != uint32_t(mine)) fatal("could not hook D3D9");
    return previous;
}

// A desktop that is not on screen has no display mode for D3D9 to report.
using ModeFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDISPLAYMODE*);
ModeFn real_mode;
HRESULT WINAPI display_mode(IDirect3D9* self, UINT adapter, D3DDISPLAYMODE* m) {
    HRESULT hr = real_mode(self, adapter, m);
    static bool said;
    if (!said) logf("GetAdapterDisplayMode hr=%08lx format=%d %ux%u", hr, FAILED(hr) ? -1 : int(m->Format), FAILED(hr) ? 0 : m->Width, FAILED(hr) ? 0 : m->Height);
    said = true;
    if (FAILED(hr) || m->Format == D3DFMT_UNKNOWN) { *m = {1920, 1080, 60, D3DFMT_X8R8G8B8}; hr = D3D_OK; }
    return hr;
}

using CreateDeviceFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using ResetFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using SwapFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*, IDirect3DSwapChain9**);
CreateDeviceFn real_device;
ResetFn real_reset;
SwapFn real_swap;

HRESULT WINAPI reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p) { force_window(p, "Reset"); return real_reset(d, p); }
HRESULT WINAPI swap_chain(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p, IDirect3DSwapChain9** out) {
    force_window(p, "CreateAdditionalSwapChain");
    return real_swap(d, p, out);
}
HRESULT WINAPI device(IDirect3D9* self, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                      D3DPRESENT_PARAMETERS* p, IDirect3DDevice9** out) {
    force_window(p, "CreateDevice");
    const HRESULT hr = real_device(self, adapter, type, focus, flags, p, out);
    logf("CreateDevice hr=%08lx windowed=%d flags=%08lx", hr, p->Windowed, flags);
    if (!p->Windowed) fatal("device is not windowed");
    if (SUCCEEDED(hr) && out && *out) {
        if (auto f = hook_slot(*out, 16, reset)) real_reset = f;
        if (auto f = hook_slot(*out, 13, swap_chain)) real_swap = f;
    }
    return hr;
}
decltype(&Direct3DCreate9) real_create9;
IDirect3D9* WINAPI create9(UINT version) {
    IDirect3D9* d = real_create9(version);
    if (d) if (auto f = hook_slot(d, 16, device)) real_device = f;
    if (d) if (auto f = hook_slot(d, 8, display_mode)) real_mode = f;
    logf("Direct3DCreate9 hooked");
    return d;
}

uint32_t import_slot(const char* dll, const char* name) {
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + nt->OptionalHeader.DataDirectory[1].VirtualAddress);
    for (; d->Name; ++d) {
        if (_stricmp(reinterpret_cast<char*>(base + d->Name), dll)) continue;
        auto* names = reinterpret_cast<uint32_t*>(base + d->OriginalFirstThunk);
        for (int i = 0; names[i]; ++i)
            if (!(names[i] >> 31) && !strcmp(reinterpret_cast<char*>(base + names[i] + 2), name))
                return uint32_t(base) + d->FirstThunk + 4 * i;
    }
    return 0;
}
}  // namespace

bool install_window_guard() {
    // The launcher starts us on a desktop that is never switched to, except for
    // a rendered run, whose window guard.cpp keeps outside every monitor.
    wchar_t desktop[64] = L"";
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof desktop, nullptr);
    STARTUPINFOW si{sizeof si};
    GetStartupInfoW(&si);
    logf("desktop %ls startup %ls", desktop, si.lpDesktop ? si.lpDesktop : L"-");
    if (!off_screen() && _wcsicmp(desktop, L"pc_oracle")) return logf("REFUSED: not on the private desktop"), false;
    const uint32_t slot = import_slot("d3d9.dll", "Direct3DCreate9");
    if (!slot) return logf("REFUSED: no Direct3DCreate9 import"), false;
    real_create9 = *reinterpret_cast<decltype(real_create9)*>(slot);
    if (!poke(slot, reinterpret_cast<void*>(create9)) || *reinterpret_cast<uint32_t*>(slot) != uint32_t(create9))
        return logf("REFUSED: D3D9 hook not in place"), false;
    const struct { const wchar_t* dll; const char* name; const void* fn; } gone[] = {
        {L"user32.dll", "ChangeDisplaySettingsA", no_mode_2}, {L"user32.dll", "ChangeDisplaySettingsW", no_mode_2},
        {L"user32.dll", "ChangeDisplaySettingsExA", no_mode_5}, {L"user32.dll", "ChangeDisplaySettingsExW", no_mode_5},
        {L"user32.dll", "SetDisplayConfig", no_config},
        {L"d3d9.dll", "Direct3DCreate9Ex", no_ex},
        {L"dxgi.dll", "CreateDXGIFactory", no_factory},
    };
    for (const auto& g : gone)
        if (!replace(g.dll, g.name, g.fn)) return logf("REFUSED: %s not blocked", g.name), false;
    logf("WINDOW GUARD OK");
    return true;
}
}  // namespace oracle
