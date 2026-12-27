// PukeyProbe.dll - tiny renderer probe: hooks IDXGISwapChain::Present (vtable slot 8)
// and logs whether the swapchain's device is D3D11 or D3D12.
// Used only for development to pick the right ImGui backend.

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dxgi1_4.h>
#include <d3d12.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

HMODULE g_self = nullptr;
HANDLE g_log = INVALID_HANDLE_VALUE;
std::wstring g_logPath;
void* g_origPresent = nullptr;
volatile LONG g_presentCount = 0;

std::wstring LogPath() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(g_self, buf, MAX_PATH);
    std::wstring s(buf, n ? n : 0);
    const size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s.resize(slash + 1);
    s += L"PukeyProbe.log";
    return s;
}

void Log(const char* fmt, ...) {
    char msg[1024]{};
    va_list ap; va_start(ap, fmt);
    vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);
    va_end(ap);
    char line[1200]{};
    _snprintf_s(line, sizeof(line), _TRUNCATE, "%s\r\n", msg);
    if (g_log == INVALID_HANDLE_VALUE) {
        g_log = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (g_log != INVALID_HANDLE_VALUE) {
        DWORD w = 0;
        WriteFile(g_log, line, (DWORD)strlen(line), &w, nullptr);
        FlushFileBuffers(g_log);
    }
    OutputDebugStringA(line);
}

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);

HRESULT STDMETHODCALLTYPE ProbePresent(IDXGISwapChain* swap, UINT sync, UINT flags) {
    const LONG n = InterlockedIncrement(&g_presentCount);
    if (n <= 3) {
        Log("Present #%ld this=%p sync=%u flags=%u", n, swap, sync, flags);
        if (swap) {
            DXGI_SWAP_CHAIN_DESC d{};
            if (SUCCEEDED(swap->GetDesc(&d))) {
                Log("  desc: %ux%u fmt=%d swapEffect=%d windowed=%d hwnd=%p",
                    d.BufferDesc.Width, d.BufferDesc.Height, (int)d.BufferDesc.Format,
                    (int)d.SwapEffect, (int)d.Windowed, d.OutputWindow);
            }
            ID3D11Device* d11 = nullptr;
            HRESULT hr11 = swap->GetDevice(__uuidof(ID3D11Device), (void**)&d11);
            Log("  QI/GetDevice ID3D11Device hr=%08lX ptr=%p", (unsigned long)hr11, d11);
            if (d11) d11->Release();
            ID3D12Device* d12 = nullptr;
            HRESULT hr12 = swap->GetDevice(__uuidof(ID3D12Device), (void**)&d12);
            Log("  QI/GetDevice ID3D12Device hr=%08lX ptr=%p", (unsigned long)hr12, d12);
            if (d12) d12->Release();
            ID3D12CommandQueue* q = nullptr;
            HRESULT hrq = swap->GetDevice(__uuidof(ID3D12CommandQueue), (void**)&q);
            Log("  QI/GetDevice ID3D12CommandQueue hr=%08lX ptr=%p", (unsigned long)hrq, q);
            if (q) q->Release();
        }
    }
    return reinterpret_cast<PresentFn>(g_origPresent)(swap, sync, flags);
}

void MakeDummySwapChain() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = g_self;
    wc.lpszClassName = L"PukeyProbeDummyWindow";
    RegisterClassExW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"probe", WS_POPUP, 10, 10, 32, 32,
                             nullptr, nullptr, g_self, nullptr);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = w;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                               nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev,
                                               &fl, &ctx);
    Log("dummy D3D11CreateDeviceAndSwapChain hr=%08lX sc=%p", (unsigned long)hr, sc);
    if (FAILED(hr) || !sc) return;

    void** vt = *reinterpret_cast<void***>(sc);
    g_origPresent = vt[8];
    Log("dummy vtable=%p Present(slot8)=%p", vt, g_origPresent);

    DWORD old = 0;
    if (VirtualProtect(&vt[8], sizeof(void*), PAGE_READWRITE, &old)) {
        vt[8] = reinterpret_cast<void*>(&ProbePresent);
        VirtualProtect(&vt[8], sizeof(void*), old, &old);
        Log("hooked vtable slot8; now=%p", vt[8]);
    } else {
        Log("VirtualProtect(vtable) failed err=%lu", GetLastError());
    }

    // Keep dummy objects alive (do not release; we need vtable memory & allocations stay).
    (void)dev; (void)ctx; (void)w;
}

DWORD WINAPI ProbeThread(LPVOID) {
    g_logPath = LogPath();
    Log("PukeyProbe.dll loaded; self=%p", g_self);
    MakeDummySwapChain();
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = h;
        DisableThreadLibraryCalls(h);
        HANDLE t = CreateThread(nullptr, 0, ProbeThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
