// PukeyTrainerUI.dll - ImGui control panel for PUKEY GODDESS SHOT TRICK 1.0.2.3104 (x64)
//
// A standalone, always-on-top Win32 window is created inside the injected process.
// ImGui renders into its own D3D11 swap chain (it does NOT hook the game's renderer).
// Insert toggles the panel. The panel remains topmost over the borderless game window.
//
// Features:
//   - shows live player/opponent AlcoholCurrent, AlcoholMax, percent (ProgressBar)
//   - editable InputInt fields + clamped sliders for both sides
//   - buttons: sober, tipsy +5, set max 99, opponent to max, opponent max+1, etc.
//   - optional auto-sober (poll current -> 0 every loop) and auto-max-99 (poll max -> 99)
//   - candidate list: manually bind a status component as player/opponent if auto-pick is wrong
//
// Addresses:
//   status vtable RVA 0x78C05B8, player actor vtable 0x78C1940, opponent actor vtable 0x78C0C48
//   fields: +0x120 busted(byte), +0x124 current, +0x128 previous, +0x12C max, +0x130 pct(float)

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

constexpr uintptr_t kStatusVtableRva = 0x78C05B8ull;
constexpr uintptr_t kPlayerActorVtableRva = 0x78C1940ull;
constexpr uintptr_t kEnemyActorVtableRva = 0x78C0C48ull;
constexpr int kPlausibleMax = 1000000;
constexpr int kMaxFieldLimit = 1000000;
const wchar_t* kWindowClass = L"PukeyTrainerUiWindowClass";
const wchar_t* kWindowTitle = L"Pukey Trainer · 酒鬼女神的酒诡";

// ---------- logging ----------
HMODULE g_self = nullptr;
HANDLE g_logHandle = INVALID_HANDLE_VALUE;
std::wstring g_logPath;

std::wstring GetDllLogPath() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(g_self, buf, MAX_PATH);
    std::wstring s(buf, n);
    const size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s.resize(slash + 1);
    s += L"PukeyTrainerUI.log";
    return s;
}

void Log(const char* fmt, ...) {
    char msg[1024]{};
    va_list ap;
    va_start(ap, fmt);
    vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);
    va_end(ap);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char line[1280]{};
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "[%02u:%02u:%02u.%03u][tid=%lu] %s\r\n",
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                GetCurrentThreadId(), msg);
    if (g_logHandle == INVALID_HANDLE_VALUE) {
        g_logHandle = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (g_logHandle != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_logHandle, line, static_cast<DWORD>(strlen(line)), &written, nullptr);
        FlushFileBuffers(g_logHandle);
    }
    OutputDebugStringA(line);
}

// ---------- memory helpers ----------
bool SafeRead(uintptr_t addr, void* out, size_t size) {
    if (addr == 0) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), out,
                             size, &got) != FALSE && got == size;
}

template <typename T>
bool ReadValue(uintptr_t addr, T& out) {
    return SafeRead(addr, &out, sizeof(T));
}

bool WriteInt32(uintptr_t addr, int value) {
    int* field = reinterpret_cast<int*>(addr);
    DWORD oldProtect = 0;
    if (!VirtualProtect(field, sizeof(int), PAGE_READWRITE, &oldProtect)) return false;
    *reinterpret_cast<volatile int*>(field) = value;
    VirtualProtect(field, sizeof(int), oldProtect, &oldProtect);
    int back = 0;
    return ReadValue(reinterpret_cast<uintptr_t>(field), back) && back == value;
}

bool WriteFloat32(uintptr_t addr, float value) {
    float* field = reinterpret_cast<float*>(addr);
    DWORD oldProtect = 0;
    if (!VirtualProtect(field, sizeof(float), PAGE_READWRITE, &oldProtect)) return false;
    *reinterpret_cast<volatile float*>(field) = value;
    VirtualProtect(field, sizeof(float), oldProtect, &oldProtect);
    float back = 0.0f;
    return ReadValue(reinterpret_cast<uintptr_t>(field), back) && back == value;
}

bool IsReadableProtection(DWORD protect) {
    if (protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    switch (protect & 0xFF) {
        case PAGE_READONLY:
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return true;
        default:
            return false;
    }
}

// ---------- status discovery ----------
struct Candidate {
    uintptr_t addr = 0;
    uintptr_t outer = 0;
    uintptr_t actorVt = 0;
    uintptr_t actorVtRva = 0;
    int current = 0;
    int previous = 0;
    int max = 0;
    int busted = 0;
    float pct = 0.0f;
};

struct StatusView {
    bool valid = false;
    int current = 0;
    int previous = 0;
    int max = 0;
    int busted = 0;
    float pct = 0.0f;
};

uintptr_t g_moduleBase = 0;
uintptr_t g_statusVtableAbs = 0;
std::vector<Candidate> g_candidates;  // only player-class / enemy-class status components
uintptr_t g_playerAddr = 0;
uintptr_t g_enemyAddr = 0;
bool g_rescanRequested = false;

// optional persistent helpers
bool g_autoSober = false;        // player current -> 0 every loop
bool g_lockPlayerMax99 = false;  // player max -> 99 every loop

const char* RoleName(const Candidate& c) {
    if (c.actorVtRva == kPlayerActorVtableRva) return "YOU";
    if (c.actorVtRva == kEnemyActorVtableRva) return "FEMME";
    return "OTHER";
}

bool LoadStatus(uintptr_t addr, StatusView& s) {
    s = StatusView{};
    if (addr == 0) return false;
    if (!ReadValue(addr + 0x124, s.current)) return false;
    if (!ReadValue(addr + 0x128, s.previous)) return false;
    if (!ReadValue(addr + 0x12C, s.max)) return false;
    if (!ReadValue(addr + 0x130, s.pct)) return false;
    int32_t b = 0;
    if (ReadValue(addr + 0x120, b)) s.busted = b & 0xFF;
    s.valid = true;
    return true;
}

std::vector<Candidate> ScanCandidates() {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t minAddr = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    const uintptr_t maxAddr = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);

    std::vector<uintptr_t> hits;
    constexpr size_t kChunk = 1u << 20;
    std::vector<uint8_t> buffer(kChunk + 8);

    uintptr_t addr = std::max<uintptr_t>(minAddr, 0x10000);
    while (addr < maxAddr) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
        const uintptr_t regionBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const size_t regionSize = mbi.RegionSize;
        const uintptr_t next = regionBase + regionSize;
        if (next <= addr) break;

        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && IsReadableProtection(mbi.Protect)) {
            size_t off = 0;
            while (off < regionSize) {
                const size_t want = std::min(kChunk, regionSize - off);
                SIZE_T got = 0;
                const uintptr_t chunkBase = regionBase + off;
                if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(chunkBase),
                                      buffer.data(), want, &got) && got >= 8) {
                    for (size_t i = 0; i + 8 <= got; i += 8) {
                        uint64_t value = 0;
                        memcpy(&value, buffer.data() + i, sizeof(value));
                        if (value == g_statusVtableAbs) hits.push_back(chunkBase + i);
                    }
                }
                off += want;
            }
        }
        addr = next;
    }

    std::vector<Candidate> result;
    for (uintptr_t h : hits) {
        Candidate c{};
        c.addr = h;
        if (!ReadValue(h + 0x20, c.outer) || c.outer == 0) continue;
        if (!ReadValue(c.outer, c.actorVt) || c.actorVt == 0) continue;
        if (c.actorVt >= g_moduleBase) c.actorVtRva = c.actorVt - g_moduleBase;
        if (c.actorVtRva != kPlayerActorVtableRva && c.actorVtRva != kEnemyActorVtableRva) continue;
        if (!ReadValue(h + 0x124, c.current)) continue;
        if (!ReadValue(h + 0x128, c.previous)) continue;
        if (!ReadValue(h + 0x12C, c.max)) continue;
        if (!ReadValue(h + 0x130, c.pct)) continue;
        int32_t b = 0;
        if (ReadValue(h + 0x120, b)) c.busted = b & 0xFF;
        result.push_back(c);
    }
    return result;
}

bool HasCandidate(uintptr_t addr) {
    for (const Candidate& c : g_candidates) if (c.addr == addr) return true;
    return false;
}

void PickBestCandidate(uintptr_t& slot, uintptr_t wantedActorRva) {
    const Candidate* best = nullptr;
    for (const Candidate& c : g_candidates) {
        if (c.actorVtRva != wantedActorRva) continue;
        if (c.max <= 0 || c.max > kPlausibleMax) continue;
        if (!best || c.max > best->max || (c.max == best->max && c.addr > best->addr)) best = &c;
    }
    slot = best ? best->addr : 0;
}

void RescanAll() {
    std::vector<Candidate> all = ScanCandidates();
    g_candidates = all;

    if (!HasCandidate(g_playerAddr)) g_playerAddr = 0;
    if (!HasCandidate(g_enemyAddr)) g_enemyAddr = 0;
    if (g_playerAddr == 0) PickBestCandidate(g_playerAddr, kPlayerActorVtableRva);
    if (g_enemyAddr == 0) PickBestCandidate(g_enemyAddr, kEnemyActorVtableRva);

    Log("rescan: %zu role candidates; player=%llX enemy=%llX", g_candidates.size(),
        static_cast<unsigned long long>(g_playerAddr),
        static_cast<unsigned long long>(g_enemyAddr));
    for (const Candidate& c : g_candidates) {
        Log("  [%s] status=%llX outer=%llX cur=%d prev=%d max=%d pct=%.5f busted=%d",
            RoleName(c), static_cast<unsigned long long>(c.addr),
            static_cast<unsigned long long>(c.outer), c.current, c.previous, c.max,
            c.pct, c.busted);
    }
}

// ---------- modification helpers ----------
float ClampPct(int current, int max) {
    if (max <= 0) return 0.0f;
    float f = static_cast<float>(current) / static_cast<float>(max);
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    return f;
}

bool SetCurrent(uintptr_t addr, int value) {
    if (value < 0) value = 0;
    if (value > kMaxFieldLimit) value = kMaxFieldLimit;
    StatusView s;
    if (!LoadStatus(addr, s)) return false;
    const bool ok = WriteInt32(addr + 0x124, value);
    WriteFloat32(addr + 0x130, ClampPct(value, s.max));
    return ok;
}

bool SetMax(uintptr_t addr, int value) {
    if (value < 1) value = 1;
    if (value > kMaxFieldLimit) value = kMaxFieldLimit;
    StatusView s;
    if (!LoadStatus(addr, s)) return false;
    const bool ok = WriteInt32(addr + 0x12C, value);
    WriteFloat32(addr + 0x130, ClampPct(s.current, value));
    return ok;
}

// ---------- ImGui / D3D11 state ----------
HWND g_hwnd = nullptr;
ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swapChain = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
bool g_quit = false;
bool g_visible = true;
bool g_lastInsertDown = false;

void CreateRenderTarget() {
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
    if (!g_swapChain) return;
    ID3D11Texture2D* backBuffer = nullptr;
    if (SUCCEEDED(g_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) && backBuffer) {
        g_device->CreateRenderTargetView(backBuffer, nullptr, &g_rtv);
        backBuffer->Release();
    }
}

void CleanupRenderTarget() {
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
}

LRESULT CALLBACK UiWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui::GetCurrentContext() != nullptr) {
        if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return 1;
    }
    switch (msg) {
        case WM_SIZE:
            if (g_swapChain && wParam != SIZE_MINIMIZED) {
                const UINT w = LOWORD(lParam), h = HIWORD(lParam);
                if (w > 0 && h > 0) {
                    CleanupRenderTarget();
                    g_swapChain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
                    CreateRenderTarget();
                }
            }
            return 0;
        case WM_SYSCOMMAND:
            if ((wParam & 0xFFF0) == SC_KEYMENU) return 0;
            break;
        case WM_CLOSE:
            DestroyWindow(hWnd);
            return 0;
        case WM_DESTROY:
            g_quit = true;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

void ApplyTrainerColors() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(14.0f, 12.0f);
    style.FramePadding = ImVec2(8.0f, 5.0f);
    style.ItemSpacing = ImVec2(9.0f, 7.0f);
    style.ItemInnerSpacing = ImVec2(6.0f, 5.0f);
    style.FrameRounding = 6.0f;
    style.GrabRounding = 6.0f;
    style.ChildRounding = 8.0f;
    style.WindowRounding = 0.0f;
    style.ScrollbarRounding = 8.0f;
    style.WindowBorderSize = 0.0f;

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.070f, 0.055f, 0.085f, 1.00f);
    c[ImGuiCol_ChildBg] = ImVec4(0.115f, 0.090f, 0.130f, 0.92f);
    c[ImGuiCol_PopupBg] = ImVec4(0.12f, 0.09f, 0.14f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.38f, 0.24f, 0.36f, 0.70f);
    c[ImGuiCol_Text] = ImVec4(0.96f, 0.93f, 0.96f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.65f, 0.57f, 0.66f, 1.00f);
    c[ImGuiCol_FrameBg] = ImVec4(0.20f, 0.14f, 0.22f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.30f, 0.19f, 0.32f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.39f, 0.21f, 0.38f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.43f, 0.20f, 0.35f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.93f, 0.30f, 0.53f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.80f, 0.17f, 0.40f, 1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.95f, 0.34f, 0.58f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.00f, 0.48f, 0.67f, 1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(1.00f, 0.44f, 0.64f, 1.00f);
    c[ImGuiCol_PlotHistogram] = ImVec4(0.95f, 0.33f, 0.58f, 1.00f);
    c[ImGuiCol_PlotHistogramHovered] = ImVec4(1.00f, 0.48f, 0.67f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.36f, 0.18f, 0.32f, 1.00f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.61f, 0.25f, 0.43f, 1.00f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.80f, 0.27f, 0.48f, 1.00f);
    c[ImGuiCol_Separator] = ImVec4(0.38f, 0.24f, 0.36f, 0.80f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(0.75f, 0.25f, 0.45f, 0.45f);
}

void SectionTitle(const char* text, const ImVec4& color) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

const char* RoleLabel(bool player) { return player ? "我方 YOU" : "对方 FEMME"; }

void DrawSide(bool player) {
    const uintptr_t addr = player ? g_playerAddr : g_enemyAddr;
    const ImVec4 accent = player ? ImVec4(0.42f, 0.88f, 0.78f, 1.0f) : ImVec4(1.00f, 0.42f, 0.60f, 1.0f);
    StatusView s;
    if (!LoadStatus(addr, s)) {
        ImGui::TextDisabled("%s：未绑定（请点“重新扫描”或在候选列表中手动绑定）", RoleLabel(player));
        return;
    }

    ImGui::PushID(player ? 0x594F55 : 0x46454D4D);
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    ImGui::Text("%s", RoleLabel(player));
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("status 0x%llX%s", static_cast<unsigned long long>(addr),
                        s.busted ? "  [busted]" : "");

    const float frac = ClampPct(s.current, s.max);
    char barText[96];
    _snprintf_s(barText, sizeof(barText), _TRUNCATE, "%d / %d  (%.1f%%)", s.current, s.max, frac * 100.0f);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, accent);
    ImGui::ProgressBar(frac, ImVec2(-1.0f, 25.0f), barText);
    ImGui::PopStyleColor();

    int cur = s.current;
    int mx = s.max;
    ImGui::SetNextItemWidth(122.0f);
    const bool chCur = ImGui::InputInt("当前##cur", &cur, 1, 5);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(122.0f);
    const bool chMax = ImGui::InputInt("上限##max", &mx, 1, 5);
    ImGui::SameLine();
    ImGui::TextDisabled("直接输入");

    if (chCur || chMax) {
        if (cur < 0) cur = 0;
        if (cur > kMaxFieldLimit) cur = kMaxFieldLimit;
        if (mx < 1) mx = 1;
        if (mx > kMaxFieldLimit) mx = kMaxFieldLimit;
        if (chCur) WriteInt32(addr + 0x124, cur);
        if (chMax) WriteInt32(addr + 0x12C, mx);
        WriteFloat32(addr + 0x130, ClampPct(cur, mx));
        s.current = cur;
        s.max = mx;
    }

    int slid = s.current;
    int hi = std::max(s.max, s.current);
    if (hi < 1) hi = 1;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderInt("##cur_slider", &slid, 0, hi, "拖动当前酒精: %d", ImGuiSliderFlags_AlwaysClamp)) {
        if (slid < 0) slid = 0;
        WriteInt32(addr + 0x124, slid);
        WriteFloat32(addr + 0x130, ClampPct(slid, s.max));
    }

    if (player) {
        if (ImGui::Button("立即清醒 (current=0)")) { SetCurrent(addr, 0); }
        ImGui::SameLine();
        if (ImGui::Button("微醺 +5")) { SetCurrent(addr, s.current + 5); }
        ImGui::SameLine();
        if (ImGui::Button("上限设为 99")) { SetMax(addr, 99); }
    } else {
        if (ImGui::Button("清空对方")) { SetCurrent(addr, 0); }
        ImGui::SameLine();
        if (ImGui::Button("灌到上限 (=max)")) { SetCurrent(addr, s.max); }
        ImGui::SameLine();
        if (ImGui::Button("爆表 +1")) { SetCurrent(addr, s.max + 1); }
    }
    ImGui::PopID();
}

void DrawTrainerUI() {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(io.DisplaySize);
    const ImGuiWindowFlags rootFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("##PukeyTrainerRoot", nullptr, rootFlags);

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 0.56f, 0.74f, 1.0f));
    ImGui::PushFont(nullptr, 24.0f);
    ImGui::TextUnformatted("酒鬼女神的酒诡 · 科技面板");
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("v0.2 · ImGui %s", IMGUI_VERSION);
    ImGui::TextDisabled("Insert 隐藏/显示 · 独立置顶窗口 · 修改读的是实时内存");
    if (g_playerAddr == 0 || g_enemyAddr == 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.35f, 1.0f), "尚未找到完整的状态组件，请进入对局后点“重新扫描”。");
    }
    ImGui::Separator();

    // ----- player -----
    ImGui::BeginChild("##playerBox", ImVec2(0.0f, 185.0f), ImGuiChildFlags_Borders);
    DrawSide(true);
    ImGui::EndChild();

    // ----- enemy -----
    ImGui::BeginChild("##enemyBox", ImVec2(0.0f, 185.0f), ImGuiChildFlags_Borders);
    DrawSide(false);
    ImGui::EndChild();

    ImGui::Checkbox("自动保持我方清醒（每帧 current → 0）", &g_autoSober);
    ImGui::SameLine();
    ImGui::TextDisabled("(轮询)");
    ImGui::Checkbox("自动保持我方上限 = 99", &g_lockPlayerMax99);
    ImGui::SameLine();
    ImGui::TextDisabled("(每帧检查)");

    ImGui::SeparatorText("快捷操作");
    if (ImGui::Button("我方 → 0")) { SetCurrent(g_playerAddr, 0); }
    ImGui::SameLine();
    if (ImGui::Button("我方 → 上限99")) { SetMax(g_playerAddr, 99); }
    ImGui::SameLine();
    if (ImGui::Button("对方 → 上限")) { StatusView e; if (LoadStatus(g_enemyAddr, e)) SetCurrent(g_enemyAddr, e.max); }
    ImGui::SameLine();
    if (ImGui::Button("对方 → 上限+1")) { StatusView e; if (LoadStatus(g_enemyAddr, e)) SetCurrent(g_enemyAddr, e.max + 1); }
    if (ImGui::Button("双方归零")) { SetCurrent(g_playerAddr, 0); SetCurrent(g_enemyAddr, 0); }
    ImGui::SameLine();
    if (ImGui::Button("重新扫描状态组件")) { g_rescanRequested = true; }
    ImGui::SameLine();
    ImGui::TextDisabled("(未绑定时点这里)");

    ImGui::SeparatorText("提示");
    ImGui::TextWrapped("游戏 HUD 的数字文字有缓存，改完可能要等下一次饮酒/换回合才刷新；本面板直接读内存，会立即反映真实值。");
    ImGui::TextWrapped("“自动保持我方清醒”是靠渲染线程轮询写 0（不是内核级钩子），配合上限 99 最稳。");
    ImGui::TextWrapped("取消勾选自动项即可停止自动改值；按钮和输入框都是一次性写入。");

    if (ImGui::CollapsingHeader("调试 / 候选状态组件")) {
        ImGui::TextDisabled("自动选择：我方 0x%llX  对方 0x%llX",
                            static_cast<unsigned long long>(g_playerAddr),
                            static_cast<unsigned long long>(g_enemyAddr));
        for (size_t i = 0; i < g_candidates.size(); ++i) {
            const Candidate& c = g_candidates[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::Text("%s 0x%llX  cur=%d prev=%d max=%d pct=%.3f", RoleName(c),
                        static_cast<unsigned long long>(c.addr), c.current, c.previous, c.max, c.pct);
            ImGui::SameLine();
            if (ImGui::SmallButton("设为我方")) g_playerAddr = c.addr;
            ImGui::SameLine();
            if (ImGui::SmallButton("设为对方")) g_enemyAddr = c.addr;
            ImGui::PopID();
        }
    }

    ImGui::Separator();
    if (ImGui::Button("隐藏面板 (Insert 再显示)")) {
        g_visible = false;
        ShowWindow(g_hwnd, SW_HIDE);
    }
    ImGui::SameLine();
    if (ImGui::Button("关闭面板")) {
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("DLL: PukeyTrainerUI.dll");

    ImGui::End();
}

void UpdateAutoLocks() {
    if (g_playerAddr != 0) {
        StatusView p;
        if (LoadStatus(g_playerAddr, p)) {
            if (g_autoSober && (p.current != 0 || p.pct != 0.0f)) {
                WriteInt32(g_playerAddr + 0x124, 0);
                WriteFloat32(g_playerAddr + 0x130, 0.0f);
            }
            if (g_lockPlayerMax99 && p.max != 99) {
                SetMax(g_playerAddr, 99);
            }
        }
    }
}

bool CreateUiWindowAndDevice() {
    HINSTANCE hInstance = g_self;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = UiWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Log("RegisterClassExW failed err=%lu", GetLastError());
        return false;
    }

    RECT rc{0, 0, 500, 720};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    int x = 40;
    int y = std::max(20, (screenH - h) / 2);
    if (y + h > screenH - 30) y = std::max(10, screenH - h - 30);
    if (y < 10) y = 10;

    g_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_APPWINDOW, kWindowClass, kWindowTitle,
                             WS_OVERLAPPEDWINDOW, x, y, w, h, nullptr, nullptr, hInstance, nullptr);
    if (!g_hwnd) {
        Log("CreateWindowExW failed err=%lu", GetLastError());
        return false;
    }
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 0;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = g_hwnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL gotLevel = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
        static_cast<UINT>(sizeof(levels) / sizeof(levels[0])), D3D11_SDK_VERSION, &sd,
        &g_swapChain, &g_device, &gotLevel, &g_context);
    if (FAILED(hr)) {
        Log("D3D11CreateDeviceAndSwapChain failed hr=%08lX", static_cast<unsigned long>(hr));
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
        return false;
    }
    CreateRenderTarget();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImFont* font = io.Fonts->AddFontFromFileTTF(
        "C:\\Windows\\Fonts\\msyh.ttc", 18.0f, nullptr, io.Fonts->GetGlyphRangesChineseFull());
    if (!font) {
        Log("warning: failed to load msyh.ttc, using default font");
        io.Fonts->AddFontDefault();
    }
    ImGui::StyleColorsDark();
    ApplyTrainerColors();
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);
    return true;
}

void CleanupUi() {
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupRenderTarget();
    if (g_swapChain) { g_swapChain->Release(); g_swapChain = nullptr; }
    if (g_context) { g_context->Release(); g_context = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
    UnregisterClassW(kWindowClass, g_self);
}

DWORD WINAPI UiThread(LPVOID) {
    g_logPath = GetDllLogPath();
    wchar_t hostPath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, hostPath, MAX_PATH);
    g_moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    g_statusVtableAbs = g_moduleBase + kStatusVtableRva;

    Log("PukeyTrainerUI.dll loaded. host=%ls base=%llX statusVtable=%llX self=%p",
        hostPath, static_cast<unsigned long long>(g_moduleBase),
        static_cast<unsigned long long>(g_statusVtableAbs), g_self);
    if (wcsstr(hostPath, L"PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe") == nullptr) {
        Log("ERROR: wrong host process, aborting UI thread.");
        return 1;
    }
    Log("ImGui %s", IMGUI_VERSION);

    if (!CreateUiWindowAndDevice()) {
        Log("CreateUiWindowAndDevice failed, aborting.");
        return 1;
    }
    Log("window created hwnd=%p", g_hwnd);
    RescanAll();

    while (!g_quit) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { g_quit = true; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (g_quit) break;

        const bool insertDown = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
        if (insertDown && !g_lastInsertDown) {
            g_visible = !g_visible;
            ShowWindow(g_hwnd, g_visible ? SW_SHOW : SW_HIDE);
            if (g_visible) SetForegroundWindow(g_hwnd);
            Log("Insert -> %s", g_visible ? "show" : "hide");
        }
        g_lastInsertDown = insertDown;

        if (g_rescanRequested) {
            g_rescanRequested = false;
            RescanAll();
        }

        UpdateAutoLocks();

        if (!g_visible) {
            Sleep(10);
            continue;
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        DrawTrainerUI();
        ImGui::Render();
        if (g_rtv && g_context) {
            const float clearColor[4] = {0.07f, 0.055f, 0.085f, 1.0f};
            g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_context->ClearRenderTargetView(g_rtv, clearColor);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            g_swapChain->Present(1, 0);
        } else {
            Sleep(10);
        }
    }

    Log("UI thread exiting.");
    CleanupUi();
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE h = CreateThread(nullptr, 0, UiThread, nullptr, 0, nullptr);
        if (h) CloseHandle(h);
    }
    return TRUE;
}
