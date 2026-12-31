// PukeyTrainerOverlay.dll - true in-game ImGui overlay + active DrinkStatus hook.
// Target: PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe 1.0.2.3104 (x64, D3D11).
//
// Architecture:
//   1. Hook IDXGISwapChain::Present (vtable slot 8, same table for D3D11/D3D12) via a
//      dummy D3D11 swapchain. In the hook, initialize ImGui (Win32 + DX11 backend) on
//      the game's device and render the panel into the game's backbuffer before Present.
//   2. Hook WndProc of the game window so ImGui receives mouse/keyboard. Input is
//      swallowed only when ImGui wants capture (WantCaptureMouse / WantCaptureKeyboard).
//   3. Passive inline hook at RVA 0x4DAA258 (unique AOB) records the active drinker's
//      UBCS_DrinkerStatusComponent pointer (RSI) into a nearby allocated code cave.
//      RSI is classified by comparing it to previously captured pointers, else by the
//      owner actor's vtable (player actor RVA 0x78C1940; opponent RVA 0x78C0C48).
//      ONLY when the UI switch "自动保持我方酒精=0" is ON does the hook replace EAX
//      with 0 before the original write [rsi+0x124]=eax. With switch OFF the original
//      value is written unchanged (hook is observation-only).
//   4. All modification switches default OFF after injection; presses are manual.
//   5. A background discovery thread scans for status components periodically until
//      the hook has captured both. It prevents showing wrong placeholder values when
//      the game is still at the title/warning screen (the v0.2 bug).
//
// Insert toggles overlay visibility.

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wincodec.h>
#include <gdiplus.h>
#include <wrl/client.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "lua.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Declared outside the anonymous namespace: the MASM thunks reference the exact
// unmangled symbol names, so these must have external linkage.
extern "C" int32_t LuaDrinkPreValue(int side, int32_t original);
extern "C" void LuaDrinkPreThunkPlayer();
extern "C" void LuaDrinkPreThunkOther();

namespace {

constexpr uintptr_t kStatusVtableRva = 0x78C05B8ull;
constexpr uintptr_t kPlayerActorVtableRva = 0x78C1940ull;
constexpr uintptr_t kEnemyActorVtableRva = 0x78C0C48ull;
constexpr uintptr_t kDrinkHookRva = 0x4DAA258ull;
// UE5.8 core globals / object layout for PUKEY GODDESS SHOT TRICK 1.0.2.3104.
// (FNamePool is a struct at this RVA; GObjects is { chunkTable*, int32 num, ... }.)
constexpr uintptr_t kRvaFNamePool = 0x884DB00ull;
constexpr uintptr_t kRvaGUObjectArray = 0x891BB00ull;
constexpr int32_t kObjectChunkSize = 65536;
constexpr size_t kObjectItemSize = 0x18;
constexpr size_t kObjectClassOffset = 0x10;
constexpr size_t kObjectNameOffset = 0x18;
constexpr size_t kStructSuperOffset = 0x40;
constexpr int kPlausibleMax = 1000000;
constexpr int kCupFieldLimit = 9999;
constexpr int kMaxFieldLimit = 1000000;
constexpr int kMaxSuggest99 = 99;

// ---------- logging ----------
HMODULE g_self = nullptr;
HANDLE g_logHandle = INVALID_HANDLE_VALUE;
std::wstring g_logPath;
std::mutex g_logMutex;

std::wstring GetDllLogPath() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(g_self, buf, MAX_PATH);
    std::wstring s(buf, n);
    const size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s.resize(slash + 1);
    s += L"PukeyTrainerOverlay.log";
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
    std::lock_guard<std::mutex> lock(g_logMutex);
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

bool WriteU8(uintptr_t addr, uint8_t value) {
    uint8_t* field = reinterpret_cast<uint8_t*>(addr);
    DWORD oldProtect = 0;
    if (!VirtualProtect(field, 1, PAGE_READWRITE, &oldProtect)) return false;
    *reinterpret_cast<volatile uint8_t*>(field) = value;
    VirtualProtect(field, 1, oldProtect, &oldProtect);
    uint8_t back = 0;
    return ReadValue(reinterpret_cast<uintptr_t>(field), back) && back == value;
}

bool WriteU64(uintptr_t addr, uint64_t value) {
    uint64_t* field = reinterpret_cast<uint64_t*>(addr);
    DWORD oldProtect = 0;
    if (!VirtualProtect(field, sizeof(uint64_t), PAGE_READWRITE, &oldProtect)) return false;
    *reinterpret_cast<volatile uint64_t*>(field) = value;
    VirtualProtect(field, sizeof(uint64_t), oldProtect, &oldProtect);
    uint64_t back = 0;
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
uintptr_t g_playerActorVtableAbs = 0;

// Status addresses captured by the drink hook (inside a near code cave).
// These are zero until the first relevant drink.
volatile uintptr_t* g_hookPlayerSlot = nullptr;
volatile uintptr_t* g_hookOtherSlot = nullptr;
volatile uintptr_t* g_hookLastSlot = nullptr;
volatile int32_t* g_hookOriginalPlayerValue = nullptr;
volatile int32_t* g_hookOriginalOtherValue = nullptr;
// v0.28.0: results of the write-before Lua trampoline (before the static lock override).
volatile int32_t* g_hookLuaPlayerValue = nullptr;
volatile int32_t* g_hookLuaOtherValue = nullptr;
volatile uint32_t* g_hookPreHookHits = nullptr;
volatile uint8_t* g_hookPlayerLockFlag = nullptr;
volatile uint8_t* g_hookOtherLockFlag = nullptr;
volatile int32_t* g_hookPlayerLockValue = nullptr;
volatile int32_t* g_hookOtherLockValue = nullptr;
uintptr_t g_hookSite = 0;
uintptr_t g_hookCave = 0;
bool g_drinkHookInstalled = false;
uint8_t g_originalHookBytes[6]{};

// Fallback discovery state
std::mutex g_candidatesMutex;
std::vector<Candidate> g_candidates;
std::atomic<uintptr_t> g_scanPlayerAddr{0};
std::atomic<uintptr_t> g_scanEnemyAddr{0};
std::atomic<bool> g_rescanRequested{true};
std::atomic<bool> g_discoveryStop{false};
std::atomic<bool> g_discoveryExited{false};
std::atomic<bool> g_unloadRequested{false};
std::atomic<bool> g_unloading{false};
std::atomic<int> g_presentInFlight{0};
std::thread g_discoveryThread;

// Compact per-side controls. Defaults: inputs only, every override OFF.
struct SideUi {
    int curField = 0;
    int maxField = 0;
    bool fieldsInit = false;
    uintptr_t fieldsFor = 0;
    bool lockCurrent = false;   // generalize the old auto-zero: override the value at every drink write
    bool forceMax = false;      // checked => re-assert maxField every frame
    bool curEditing = false;    // true while the user is actively typing in the "当前" InputInt
    bool maxEditing = false;    // true while the user is actively typing in the "上限" InputInt
};
SideUi g_ui[2];                 // 0 = YOU, 1 = FEMME
bool g_showOverlay = true;
bool g_showIndicator = true;    // standalone, display-only left/center/right HUD; unaffected by Insert
bool g_showEspBoxes = true;      // green cups boxes; independent toggle and also unaffected by Insert
bool g_forceInspect = false;     // checkbox: reveal all current cups via BCS_Glass::OpenToPlayer
uintptr_t g_openToPlayerFn = 0;
bool g_openToPlayerResolveTried = false;
// C:\ root is not writable from an unelevated game process (CreateFile err=5).
// Everything PGST Mod owns lives in C:\Users\Public\PGSTMod (writable, shared):
// config.ini and *.lua scripts are side by side.
char g_configPath[512] = "C:\\Users\\Public\\PGSTMod\\config.ini";
std::string g_configStatus;

// ---------- P1 / player progress (UBCS_PlayerProgressSubsystem) ----------
struct ProgressFieldUi {
    int value = 0;
    bool hold = false;
    bool editing = false;
};
struct ProgressFieldDef {
    const char* label;
    size_t offset;
    int minValue;
    int maxValue;
};
constexpr int kProgressFieldCount = 7;
const ProgressFieldDef kProgressFieldDefs[kProgressFieldCount] = {
    {"等级", 0x24C, 1, 99},
    {"总经验", 0x250, 0, 9999999},
    {"醉酒度上限", 0x23C, 0, 999},
    {"初始手牌数", 0x278, 0, 99},
    {"手牌上限", 0x234, 1, 99},
    {"剩余生命（蜡烛数）", 0x244, 0, 99},
    {"硬币", 0x238, 0, 9999999},
};
ProgressFieldUi g_progressUi[kProgressFieldCount];
std::atomic<uintptr_t> g_progressAddr{0};
std::unordered_map<uintptr_t, bool> g_progressClassCache;

// ---------- v0.29.0 round/phase state (BCS_MainGameSubsystem) ----------
// Verified field layout (v0.29.0 discovery probes):
//   +0x58  bool  bIsGamePhase (inherited game-phase gate)
//   +0xC0  int32 CurrentPhase
//   +0x378 bool  bIsFinished1stCheer
//   +0x37C int32 CurrentTurn
//   +0x458 bool  bIsEventScene
//   +0x630 int32 FamRuleGauge
struct RoundStateView {
    bool valid = false;
    int phase = 0;
    int turn = 0;
    bool inGame = false;
    bool firstCheerDone = false;
    bool eventScene = false;
    int famRuleGauge = 0;
};
std::atomic<uintptr_t> g_mainGameAddr{0};
std::unordered_map<uintptr_t, bool> g_mainGameClassCache;

// ---------- current hand (PlayerProgressSubsystem::CurrentSkillItems) ----------
// Observed live TArray<BCS_SkillItemDataAsset*> at PP+0x300 (Num at +8, Max at +C).
constexpr size_t kProgressCurrentSkillItems = 0x300;
constexpr size_t kProgressUnlockedSkillItems = 0x2F0;
struct SkillAssetOption {
    int id = 0;
    uintptr_t asset = 0;
    std::string objectName;
};
std::mutex g_skillCatalogMutex;
std::vector<SkillAssetOption> g_skillCatalog;
std::atomic<uintptr_t> g_mainUiWidgetAddr{0};
std::unordered_map<uintptr_t, bool> g_skillAssetClassCache;
std::unordered_map<uintptr_t, bool> g_handWidgetClassCache;
std::atomic<uintptr_t> g_kismetTextCdo{0};
std::atomic<uintptr_t> g_convTextToStringFn{0};
bool g_convTextToStringTried = false;
std::unordered_map<int, std::string> g_skillZhNameCache;

// ---------- "酒透视" (glass ESP) ----------
struct GlassInfo {
    uintptr_t glass = 0;
    uintptr_t drinkData = 0;
    int drinkId = 0;
    int alcohol = 0;       // UBCS_DrinkDataAsset +0x4C: base degree actually used by the game
    int finalAlcohol = 0;  // +0x50
    int resultAlcohol = 0; // +0x58
    int tp = 0;            // +0x5C
    int fieldA8 = 0;       // +0xA8 (raw debug value)
    int fieldB0 = 0;       // +0xB0 (raw debug value; often the pre-modifier/base degree)
    bool isFocused = false;       // +0x2EC
    bool isOpenedToPlayer = false; // +0x2ED (game's "already inspected" flag)
    bool isKnownToPlayer = false;  // +0x2EE
    bool isKnownToBartender = false; // +0x2EF
    double lateral = 0.0;  // RootComponent +0x110: world X relative to the row center
    double height = 0.0;   // RootComponent +0x118: world Y (observed -140)
    double worldZ = 0.0;   // RootComponent +0x120: world Z (observed 141)
    bool hasPosition = false;
};

struct CupUiState {
    int field[3] = {0, 0, 0};          // left / center / right target-or-current value
    bool hold[3] = {false, false, false}; // checked = keep forcing; unchecked = only display
    bool editing[3] = {false, false, false}; // true while that InputInt is being typed into
};
CupUiState g_cupUi;

std::mutex g_glassesMutex;
std::vector<GlassInfo> g_glasses;      // sorted left -> right by lateral coordinate
// True only while the raw list is exactly 3 valid cups settled at -26/0/+26.
// Used for the confidence label, green-box visibility and cup-lock write gate.
std::atomic<bool> g_cupsDisplayReady{false};
std::atomic<bool> g_cupsAwaitShuffle{false};
std::mutex g_testMutex;
std::string g_testLastConsumed;
struct TestConsumedInfo {
    uintptr_t glass = 0;
    uintptr_t asset = 0;
    uintptr_t addr4C = 0;
    int degree = 0;
    bool valid = false;
};
TestConsumedInfo g_testLastConsumedInfo;       // protected by g_testMutex
std::atomic<bool> g_testHighlightActive{false}; // true from a consumed event until next high-confidence selection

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

const char* RoleName(const Candidate& c) {
    if (c.actorVtRva == kPlayerActorVtableRva) return "YOU";
    if (c.actorVtRva == kEnemyActorVtableRva) return "FEMME";
    return "OTHER";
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

// ---------- UE5 object scan for "酒透视" ----------
// ABCS_Glass instances are standard UObjects. We resolve their UClass chain through
// FNamePool, read UBCS_DrinkDataAsset (+0x4C = actual alcohol degree), and the cup's
// root lateral coordinate (+0x110 double, ascending = screen left -> right).
std::unordered_map<uintptr_t, bool> g_glassClassCache;
std::string g_lastGlassSummary;

bool IsCanonicalPtr(uintptr_t p) {
    return p >= 0x10000ull && p <= 0x00007FFFFFFFFFFFull && (p & 7) == 0;
}

bool GetFNameText(uint32_t compIndex, std::string& out) {
    out.clear();
    const uint32_t blockIndex = compIndex >> 16;
    const uint32_t offset = compIndex & 0xFFFF;
    if (blockIndex >= 8192) return false;
    uintptr_t blockPtr = 0;
    if (!ReadValue(g_moduleBase + kRvaFNamePool + 0x10 + (uintptr_t)blockIndex * 8, blockPtr) ||
        blockPtr == 0) return false;
    uint8_t headerBytes[2]{};
    if (!SafeRead(blockPtr + (uintptr_t)offset * 2, headerBytes, 2)) return false;
    const uint16_t header = static_cast<uint16_t>(headerBytes[0] | (headerBytes[1] << 8));
    const bool wide = (header & 1) != 0;
    const int length = header >> 6;
    if (length <= 0 || length > 256) return false;
    uint8_t raw[512]{};
    if (!SafeRead(blockPtr + (uintptr_t)offset * 2 + 2, raw, wide ? (size_t)length * 2 : (size_t)length)) {
        return false;
    }
    if (wide) {
        char utf8[1024]{};
        const int n = WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<const wchar_t*>(raw), length,
                                          utf8, sizeof(utf8) - 1, nullptr, nullptr);
        if (n <= 0) return false;
        out.assign(utf8, n);
    } else {
        out.assign(reinterpret_cast<const char*>(raw), length);
    }
    return true;
}

// v0.23.0: string -> FName lookup. The pool is walkable by 16-bit offset units;
// each entry starts with a 16-bit header (bit0 wide, bits6+ length).
std::unordered_map<std::string, uint32_t> g_luaFNameLookup;
bool g_luaFNameLookupBuilt = false;

bool LuaBuildFNameLookup() {
    if (g_luaFNameLookupBuilt) return !g_luaFNameLookup.empty();
    g_luaFNameLookupBuilt = true;
    for (uint32_t blockIndex = 0; blockIndex < 8192; ++blockIndex) {
        uintptr_t blockPtr = 0;
        if (!ReadValue(g_moduleBase + kRvaFNamePool + 0x10 + static_cast<uintptr_t>(blockIndex) * 8, blockPtr) || blockPtr == 0) continue;
        uint32_t offset = 0;
        for (uint32_t guard = 0; guard < 100000 && offset < 65536; ++guard) {
            uint16_t header = 0;
            if (!ReadValue(blockPtr + static_cast<uintptr_t>(offset) * 2, header) || header == 0) break;
            const uint32_t length = header >> 6;
            if (length == 0 || length > 256) break;
            const uint32_t compIndex = (blockIndex << 16) | offset;
            std::string text;
            if (GetFNameText(compIndex, text) && g_luaFNameLookup.find(text) == g_luaFNameLookup.end()) g_luaFNameLookup.emplace(std::move(text), compIndex);
            offset += 1 + ((header & 1) ? length : (length + 1) / 2);
        }
    }
    Log("LUA: FName lookup built entries=%zu", g_luaFNameLookup.size());
    return !g_luaFNameLookup.empty();
}

bool LuaResolveFNameString(const std::string& value, uint32_t& compIndex, int32_t& number) {
    if (!LuaBuildFNameLookup()) return false;
    auto it = g_luaFNameLookup.find(value);
    if (it != g_luaFNameLookup.end()) { compIndex = it->second; number = 0; return true; }
    const size_t underscore = value.find_last_of('_');
    if (underscore != std::string::npos && underscore + 1 < value.size()) {
        bool digits = true;
        for (size_t i = underscore + 1; i < value.size(); ++i) if (value[i] < '0' || value[i] > '9') { digits = false; break; }
        if (digits) {
            char* end = nullptr;
            const long suffix = std::strtol(value.c_str() + underscore + 1, &end, 10);
            if (suffix >= 0 && suffix < 100000) {
                auto base = g_luaFNameLookup.find(value.substr(0, underscore));
                if (base != g_luaFNameLookup.end()) { compIndex = base->second; number = static_cast<int32_t>(suffix + 1); return true; }
            }
        }
    }
    return false;
}

bool GetUObjectName(uintptr_t obj, std::string& out) {
    out.clear();
    uint32_t compIndex = 0;
    int32_t number = 0;
    if (!ReadValue(obj + kObjectNameOffset, compIndex) || !ReadValue(obj + kObjectNameOffset + 4, number)) return false;
    if (!GetFNameText(compIndex, out)) return false;
    if (number > 0) out += "_" + std::to_string(number - 1);
    return true;
}

bool IsGlassClassCached(uintptr_t cls) {
    auto it = g_glassClassCache.find(cls);
    if (it != g_glassClassCache.end()) return it->second;
    bool result = false;
    uintptr_t walk = cls;
    for (int depth = 0; depth < 24 && walk != 0; ++depth) {
        std::string name;
        if (GetUObjectName(walk, name) && name == "BCS_Glass") { result = true; break; }
        uintptr_t super = 0;
        if (!ReadValue(walk + kStructSuperOffset, super) || super == 0 || super == walk) break;
        walk = super;
    }
    g_glassClassCache.emplace(cls, result);
    return result;
}

bool IsProgressClassCached(uintptr_t cls) {
    auto it = g_progressClassCache.find(cls);
    if (it != g_progressClassCache.end()) return it->second;
    bool result = false;
    uintptr_t walk = cls;
    for (int depth = 0; depth < 24 && walk != 0; ++depth) {
        std::string name;
        if (GetUObjectName(walk, name) && name == "BCS_PlayerProgressSubsystem") { result = true; break; }
        uintptr_t super = 0;
        if (!ReadValue(walk + kStructSuperOffset, super) || super == 0 || super == walk) break;
        walk = super;
    }
    g_progressClassCache.emplace(cls, result);
    return result;
}

bool IsMainGameClassCached(uintptr_t cls) {
    auto it = g_mainGameClassCache.find(cls);
    if (it != g_mainGameClassCache.end()) return it->second;
    bool result = false;
    uintptr_t walk = cls;
    for (int depth = 0; depth < 24 && walk != 0; ++depth) {
        std::string name;
        if (GetUObjectName(walk, name) && name == "BCS_MainGameSubsystem") { result = true; break; }
        uintptr_t super = 0;
        if (!ReadValue(walk + kStructSuperOffset, super) || super == 0 || super == walk) break;
        walk = super;
    }
    g_mainGameClassCache.emplace(cls, result);
    return result;
}

bool ReadRoundState(RoundStateView& s) {
    s = RoundStateView{};
    const uintptr_t a = g_mainGameAddr.load();
    if (!IsCanonicalPtr(a)) return false;
    int phase = 0, turn = 0, gauge = 0;
    uint8_t inGame = 0, cheer = 0, eventScene = 0;
    if (!ReadValue(a + 0xC0, phase) || !ReadValue(a + 0x37C, turn) || !ReadValue(a + 0x58, inGame)) return false;
    if (phase < -1 || phase > 100 || turn < -1 || turn > 100000) return false;
    ReadValue(a + 0x378, cheer);
    ReadValue(a + 0x458, eventScene);
    ReadValue(a + 0x630, gauge);
    s.phase = phase;
    s.turn = turn;
    s.inGame = inGame != 0;
    s.firstCheerDone = cheer != 0;
    s.eventScene = eventScene != 0;
    s.famRuleGauge = gauge;
    s.valid = true;
    return true;
}

bool IsSkillAssetClassCached(uintptr_t cls) {
    auto it = g_skillAssetClassCache.find(cls);
    if (it != g_skillAssetClassCache.end()) return it->second;
    bool result = false;
    uintptr_t walk = cls;
    for (int depth = 0; depth < 24 && walk != 0; ++depth) {
        std::string name;
        if (GetUObjectName(walk, name) && name == "BCS_SkillItemDataAsset") { result = true; break; }
        uintptr_t super = 0;
        if (!ReadValue(walk + kStructSuperOffset, super) || super == 0 || super == walk) break;
        walk = super;
    }
    g_skillAssetClassCache.emplace(cls, result);
    return result;
}

bool IsHandWidgetClassCached(uintptr_t cls) {
    auto it = g_handWidgetClassCache.find(cls);
    if (it != g_handWidgetClassCache.end()) return it->second;
    bool result = false;
    uintptr_t walk = cls;
    for (int depth = 0; depth < 24 && walk != 0; ++depth) {
        std::string name;
        if (GetUObjectName(walk, name) && name == "BCS_HandCardsWidget") { result = true; break; }
        uintptr_t super = 0;
        if (!ReadValue(walk + kStructSuperOffset, super) || super == 0 || super == walk) break;
        walk = super;
    }
    g_handWidgetClassCache.emplace(cls, result);
    return result;
}

std::vector<GlassInfo> ScanGlassesNow() {
    std::vector<GlassInfo> out;
    std::vector<SkillAssetOption> rawSkillAssets;
    uintptr_t handWidget = 0;
    uintptr_t chunkTable = 0;
    int32_t num = 0;
    if (!ReadValue(g_moduleBase + kRvaGUObjectArray, chunkTable) || !IsCanonicalPtr(chunkTable)) return out;
    if (!ReadValue(g_moduleBase + kRvaGUObjectArray + 8, num) || num <= 0 || num > 2000000) return out;

    const int32_t chunks = (num + kObjectChunkSize - 1) / kObjectChunkSize;
    for (int32_t c = 0; c < chunks; ++c) {
        uintptr_t chunk = 0;
        if (!ReadValue(chunkTable + (uintptr_t)c * 8, chunk) || !IsCanonicalPtr(chunk)) continue;
        const int32_t count = std::min<int32_t>(kObjectChunkSize, num - c * kObjectChunkSize);
        for (int32_t i = 0; i < count; ++i) {
            const uintptr_t item = chunk + (uintptr_t)i * kObjectItemSize;
            uintptr_t obj = 0;
            if (!ReadValue(item + 8, obj) || !IsCanonicalPtr(obj)) continue;
            struct ObjHead { uint32_t flags; uint32_t index; uintptr_t cls; } head{};
            if (!ReadValue(obj + 8, head)) continue;
            if (g_kismetTextCdo.load() == 0 && (head.flags & 0x10u) != 0) {
                std::string cdoName;
                if (GetUObjectName(obj, cdoName) && cdoName == "Default__KismetTextLibrary") {
                    g_kismetTextCdo.store(obj);
                    Log("KismetTextLibrary CDO found obj=%llX", (unsigned long long)obj);
                }
            }
            if ((head.flags & 0x30u) != 0) continue; // CDO / archetype
            if (!IsCanonicalPtr(head.cls)) continue;
            if (g_progressAddr.load() == 0 && IsProgressClassCached(head.cls)) {
                g_progressAddr.store(obj);
                Log("PlayerProgressSubsystem found obj=%llX", (unsigned long long)obj);
            }
            if (g_mainGameAddr.load() == 0 && IsMainGameClassCached(head.cls)) {
                g_mainGameAddr.store(obj);
                RoundStateView rs;
                if (ReadRoundState(rs)) {
                    Log("MainGameSubsystem found obj=%llX phase=%d turn=%d in_game=%d cheer=%d event=%d gauge=%d",
                        (unsigned long long)obj, rs.phase, rs.turn, rs.inGame ? 1 : 0,
                        rs.firstCheerDone ? 1 : 0, rs.eventScene ? 1 : 0, rs.famRuleGauge);
                } else {
                    Log("MainGameSubsystem found obj=%llX (state read failed)", (unsigned long long)obj);
                }
            }
            if (IsSkillAssetClassCached(head.cls)) {
                int skillId = 0;
                if (ReadValue(obj + 0x34, skillId) && skillId > 0 && skillId < 100000) {
                    std::string objectName;
                    if (GetUObjectName(obj, objectName)) {
                        rawSkillAssets.push_back({skillId, obj, objectName});
                    }
                }
            }
            if (IsHandWidgetClassCached(head.cls)) {
                std::string widgetName;
                if (GetUObjectName(obj, widgetName) &&
                    widgetName.rfind("WB_MainGame_BeforeStart_V2_C", 0) == 0) {
                    handWidget = obj;
                }
            }
            if (!IsGlassClassCached(head.cls)) continue;

            uintptr_t drinkData = 0;
            if (!ReadValue(obj + 0x2E0, drinkData) || !IsCanonicalPtr(drinkData)) continue;
            int alcohol = 0;
            if (!ReadValue(drinkData + 0x4C, alcohol) || alcohol < -1000000 || alcohol > 1000000) continue;

            GlassInfo g;
            g.glass = obj;
            g.drinkData = drinkData;
            ReadValue(drinkData + 0x34, g.drinkId);
            g.alcohol = alcohol;
            ReadValue(drinkData + 0x50, g.finalAlcohol);
            ReadValue(drinkData + 0x58, g.resultAlcohol);
            ReadValue(drinkData + 0x5C, g.tp);
            ReadValue(drinkData + 0xA8, g.fieldA8);
            ReadValue(drinkData + 0xB0, g.fieldB0);
            uint8_t flag = 0;
            if (ReadValue(obj + 0x2EC, flag)) g.isFocused = flag != 0;
            if (ReadValue(obj + 0x2ED, flag)) g.isOpenedToPlayer = flag != 0;
            if (ReadValue(obj + 0x2EE, flag)) g.isKnownToPlayer = flag != 0;
            if (ReadValue(obj + 0x2EF, flag)) g.isKnownToBartender = flag != 0;

            uintptr_t root = 0;
            if (ReadValue(obj + 0x1B8, root) && IsCanonicalPtr(root)) {
                double lateral = 0.0, height = 0.0, worldZ = 0.0;
                if (ReadValue(root + 0x110, lateral) && ReadValue(root + 0x118, height) &&
                    ReadValue(root + 0x120, worldZ) &&
                    lateral > -10000.0 && lateral < 10000.0 && height > -100000.0 && height < 100000.0 &&
                    worldZ > -100000.0 && worldZ < 100000.0) {
                    g.lateral = lateral;
                    g.height = height;
                    g.worldZ = worldZ;
                    g.hasPosition = true;
                }
            }
            out.push_back(g);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const GlassInfo& a, const GlassInfo& b) {
        if (a.hasPosition != b.hasPosition) return a.hasPosition;
        if (a.hasPosition && a.lateral != b.lateral) return a.lateral < b.lateral;
        return a.glass < b.glass;
    });
    if (handWidget != 0) {
        const uintptr_t previous = g_mainUiWidgetAddr.exchange(handWidget);
        if (previous != handWidget) {
            Log("Hand widget found obj=%llX", (unsigned long long)handWidget);
        }
    }
    if (!rawSkillAssets.empty()) {
        // The game keeps both official DA_SkillItemV2_* templates and temporary copies.
        // Prefer the official player templates, skip enemy DA_FamSkillItem_* copies, then
        // expose one stable option per skill ID.
        std::sort(rawSkillAssets.begin(), rawSkillAssets.end(), [](const SkillAssetOption& a, const SkillAssetOption& b) {
            const bool aOfficial = a.objectName.rfind("DA_SkillItemV2_", 0) == 0;
            const bool bOfficial = b.objectName.rfind("DA_SkillItemV2_", 0) == 0;
            if (a.id != b.id) return a.id < b.id;
            if (aOfficial != bOfficial) return aOfficial;
            return a.asset < b.asset;
        });
        std::vector<SkillAssetOption> catalog;
        for (const SkillAssetOption& option : rawSkillAssets) {
            if (option.objectName.find("FamSkillItem") != std::string::npos) continue;
            bool exists = false;
            for (const SkillAssetOption& selected : catalog) {
                if (selected.id == option.id) { exists = true; break; }
            }
            if (!exists) catalog.push_back(option);
        }
        std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
        g_skillCatalog = std::move(catalog);
    }
    return out;
}

std::vector<GlassInfo> SelectNewestGlassSet(const std::vector<GlassInfo>& raw) {
    // v0.31.3: when the next round starts the previous round's 3 BCS_Glass objects
    // stay alive until the game clears them, so GUObjectArray temporarily contains
    // 6 (sometimes more) glasses. drinkData+0xA8 is a monotonically increasing
    // per-round sequence: old round 9/10/11, new round 12/13/14 in the captured log.
    // Pick the three highest A8 values (tie-break by pointer, newest first).
    if (raw.size() <= 3) return raw;
    std::vector<size_t> order(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (raw[a].fieldA8 != raw[b].fieldA8) return raw[a].fieldA8 > raw[b].fieldA8;
        return raw[a].glass > raw[b].glass;
    });
    std::vector<GlassInfo> selected;
    selected.reserve(3);
    for (int i = 0; i < 3; ++i) selected.push_back(raw[order[i]]);
    std::stable_sort(selected.begin(), selected.end(), [](const GlassInfo& a, const GlassInfo& b) {
        if (a.hasPosition != b.hasPosition) return a.hasPosition;
        if (a.hasPosition && a.lateral != b.lateral) return a.lateral < b.lateral;
        return a.glass < b.glass;
    });
    return selected;
}

void GlassesDiscoveryStep() {
    std::vector<GlassInfo> raw = ScanGlassesNow();
    std::vector<GlassInfo> all = SelectNewestGlassSet(raw);
    static std::string lastA8Pick;
    if (raw.size() > 3) {
        std::string pick = "Glass A8 filter: raw=" + std::to_string(raw.size()) + " selected:";
        char one[160];
        for (const GlassInfo& g : all) {
            _snprintf_s(one, sizeof(one), _TRUNCATE, " glass=%llX A8=%d lat=%.1f;",
                        static_cast<unsigned long long>(g.glass), g.fieldA8, g.lateral);
            pick += one;
        }
        if (pick != lastA8Pick) { lastA8Pick = pick; Log("%s", pick.c_str()); }
    } else if (!lastA8Pick.empty()) {
        lastA8Pick.clear();
    }
    // ---- read-only diagnostic test: which Glass got consumed after a click? ----
    // Compare the new scan with the previous scan. A cup that was consumed has its
    // +0x50/+0x58 filled by the game (for example 0/0 -> 5/5). We log the exact Glass
    // object, its DrinkData pointer and the +0x4C address/value, without writing.
    {
        static std::vector<GlassInfo> previousScan;
        for (const GlassInfo& now : raw) {
            for (const GlassInfo& before : previousScan) {
                if (before.glass != now.glass) continue;
                const bool changed = before.finalAlcohol != now.finalAlcohol ||
                                     before.resultAlcohol != now.resultAlcohol;
                const bool consumed = changed && (now.finalAlcohol != 0 || now.resultAlcohol != 0);
                if (consumed) {
                    char line[400];
                    _snprintf_s(line, sizeof(line), _TRUNCATE,
                                "glass=%llX asset=%llX addr4C=%llX deg4C=%d lat=%.1f 50:%d->%d 58:%d->%d",
                                (unsigned long long)now.glass, (unsigned long long)now.drinkData,
                                (unsigned long long)(now.drinkData + 0x4C), now.alcohol, now.lateral,
                                before.finalAlcohol, now.finalAlcohol, before.resultAlcohol, now.resultAlcohol);
                    Log("TEST consumed: %s", line);
                    std::lock_guard<std::mutex> lock(g_testMutex);
                    g_testLastConsumed = line;
                    g_testLastConsumedInfo.glass = now.glass;
                    g_testLastConsumedInfo.asset = now.drinkData;
                    g_testLastConsumedInfo.addr4C = now.drinkData + 0x4C;
                    g_testLastConsumedInfo.degree = now.alcohol;
                    g_testLastConsumedInfo.valid = true;
                    g_testHighlightActive.store(true);
                }
                break;
            }
        }
        previousScan = raw;
    }
    // Restored "洗牌中" gate: the UI only treats the list as ready when there are
    // exactly three cups settled at lateral -26 / 0 / +26. During the shuffle the game
    // temporarily has 6/9 glass objects or still-moving lateral values, so that state
    // is not ready (main menu rows and indicator show 洗牌中…, green boxes hide).
    const bool settled = all.size() == 3 && all[0].hasPosition && all[1].hasPosition && all[2].hasPosition &&
                         std::fabs(all[0].lateral + 26.0) < 0.3 && std::fabs(all[1].lateral) < 0.3 &&
                         std::fabs(all[2].lateral - 26.0) < 0.3;
    static bool sawTransition = false;
    if (g_cupsAwaitShuffle.load()) {
        if (!settled) sawTransition = true;
        else if (sawTransition) {
            g_cupsAwaitShuffle.store(false);
            sawTransition = false;
        }
        g_cupsDisplayReady.store(settled && !g_cupsAwaitShuffle.load());
    } else {
        g_cupsDisplayReady.store(settled);
        sawTransition = false;
    }
    static bool lastReadyLogged = false;
    if (lastReadyLogged != g_cupsDisplayReady.load()) {
        lastReadyLogged = g_cupsDisplayReady.load();
        if (lastReadyLogged) g_testHighlightActive.store(false);
        Log("Cups display ready -> %d (glasses=%zu settled=%d await=%d)",
            lastReadyLogged ? 1 : 0, all.size(), settled ? 1 : 0, g_cupsAwaitShuffle.load() ? 1 : 0);
    }
    std::string summary;
    char one[512];
    _snprintf_s(one, sizeof(one), _TRUNCATE, "Glasses raw scan: %zu glasses", all.size());
    summary += one;
    for (const GlassInfo& g : all) {
        _snprintf_s(one, sizeof(one), _TRUNCATE,
                    " | glass=%llX asset=%llX 4C=%d 50=%d 58=%d 34=%d 5C=%d A8=%d B0=%d focus=%d opened=%d knownP=%d knownB=%d lat=%.1f",
                    (unsigned long long)g.glass, (unsigned long long)g.drinkData, g.alcohol,
                    g.finalAlcohol, g.resultAlcohol, g.drinkId, g.tp, g.fieldA8, g.fieldB0,
                    g.isFocused ? 1 : 0, g.isOpenedToPlayer ? 1 : 0, g.isKnownToPlayer ? 1 : 0,
                    g.isKnownToBartender ? 1 : 0, g.lateral);
        summary += one;
    }
    if (summary != g_lastGlassSummary) {
        g_lastGlassSummary = summary;
        Log("%s", summary.c_str());
    }
    {
        std::lock_guard<std::mutex> lock(g_glassesMutex);
        g_glasses.swap(all);
    }
}

std::vector<GlassInfo> SnapshotGlasses() {
    std::lock_guard<std::mutex> lock(g_glassesMutex);
    return g_glasses;
}

// ---------- optional "already inspected" helper ----------
// LastCall's auto-reveal does not just set bIsOpenedToPlayer: it also calls the
// reflected UFUNCTION BCS_Glass::OpenToPlayer. We locate that UFunction through the
// actual Glass class's UStruct children chain, then invoke it through ProcessEvent.
uintptr_t FindGlassFunction(uintptr_t anyGlass, const char* funcName) {
    if (!IsCanonicalPtr(anyGlass)) return 0;
    uintptr_t cls = 0;
    if (!ReadValue(anyGlass + kObjectClassOffset, cls) || !IsCanonicalPtr(cls)) return 0;
    for (int depth = 0; depth < 24 && IsCanonicalPtr(cls); ++depth) {
        uintptr_t child = 0;
        if (ReadValue(cls + 0x48, child) && IsCanonicalPtr(child)) {
            for (int guard = 0; guard < 512 && IsCanonicalPtr(child); ++guard) {
                std::string name;
                if (GetUObjectName(child, name) && name == funcName) {
                    uintptr_t childClass = 0;
                    std::string className;
                    if (ReadValue(child + kObjectClassOffset, childClass) && IsCanonicalPtr(childClass) &&
                        GetUObjectName(childClass, className) && className == "Function") {
                        return child;
                    }
                }
                uintptr_t next = 0;
                if (!ReadValue(child + 0x28, next) || next == child) break;
                child = next;
            }
        }
        uintptr_t super = 0;
        if (!ReadValue(cls + kStructSuperOffset, super) || super == cls) break;
        cls = super;
    }
    return 0;
}

bool CallGlassOpenToPlayer(uintptr_t glass) {
    if (!IsCanonicalPtr(glass) || g_openToPlayerFn == 0) return false;
    uintptr_t vtable = 0;
    if (!ReadValue(glass, vtable) || !IsCanonicalPtr(vtable)) return false;
    // UObject::ProcessEvent is vtable slot 74 on this UE 5.8 build (also matches LastCall).
    uintptr_t processEvent = 0;
    if (!ReadValue(vtable + 74 * sizeof(uintptr_t), processEvent) || !IsCanonicalPtr(processEvent)) return false;
    struct OpenToPlayerParams {
        bool bUseSkillEffect;
        uint8_t pad[7];
        uintptr_t SkillEffectFlipbook;
    } params{};
    params.bUseSkillEffect = false;
    params.SkillEffectFlipbook = 0;
    bool called = false;
    __try {
        using ProcessEventFn = void(*)(void*, void*, void*);
        reinterpret_cast<ProcessEventFn>(processEvent)(reinterpret_cast<void*>(glass),
                                                         reinterpret_cast<void*>(g_openToPlayerFn), &params);
        called = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("Reveal: OpenToPlayer(%llX) raised code=%08lX", (unsigned long long)glass,
            (unsigned long)GetExceptionCode());
        return false;
    }
    return called;
}

bool CallObjectUFunction(uintptr_t object, uintptr_t function, void* params) {
    if (!IsCanonicalPtr(object) || !IsCanonicalPtr(function)) return false;
    uintptr_t vtable = 0;
    if (!ReadValue(object, vtable) || !IsCanonicalPtr(vtable)) return false;
    uintptr_t processEvent = 0;
    if (!ReadValue(vtable + 74 * sizeof(uintptr_t), processEvent) || !IsCanonicalPtr(processEvent)) return false;
    bool called = false;
    __try {
        using ProcessEventFn = void(*)(void*, void*, void*);
        reinterpret_cast<ProcessEventFn>(processEvent)(reinterpret_cast<void*>(object),
                                                         reinterpret_cast<void*>(function), params);
        called = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("HAND: UFunction %llX on %llX raised code=%08lX", (unsigned long long)function,
            (unsigned long long)object, (unsigned long)GetExceptionCode());
        return false;
    }
    return called;
}

const char* SkillDisplayName(int id);

// The game's FText only resolves for already-unlocked skills; locked entries return
// "<MISSING STRING TABLE ENTRY>". These Chinese names are the in-game names confirmed
// by the unlocked cards and community card lists, used as the display fallback.
const char* SkillDisplayNameZhFallback(int id) {
    switch (id) {
        case 1: return "查验";
        case 2: return "双杯双饮";
        case 3: return "冷静";
        case 4: return "恶魔的祝福";
        case 5: return "错乱之钟";
        case 6: return "破杯碎局";
        case 7: return "兴奋剂";
        case 8: return "天堂地狱";
        case 9: return "呕吐之吻";
        case 10: return "重置枪一饮";
        case 101: return "恶魔之肝 Lv.1";
        case 102: return "恶魔之肝 Lv.2";
        case 103: return "恶魔之肝 Lv.3";
        case 104: return "恶魔之肝 MAX";
        case 201: return "烂醉 Lv.1";
        case 202: return "烂醉 Lv.2";
        case 203: return "烂醉 Lv.3";
        case 204: return "烂醉 MAX";
        default: return nullptr;
    }
}

struct SkillNameFString {
    wchar_t* data;
    int32_t num;
    int32_t max;
};

std::string ResolveFTextUtf8(uintptr_t ftextAddr) {
    const uintptr_t cdo = g_kismetTextCdo.load();
    if (cdo == 0 || !IsCanonicalPtr(ftextAddr)) return {};
    uintptr_t fn = g_convTextToStringFn.load();
    if (fn == 0 && !g_convTextToStringTried) {
        fn = FindGlassFunction(cdo, "Conv_TextToString");
        g_convTextToStringFn.store(fn);
        g_convTextToStringTried = true;
        Log("KismetTextLibrary::Conv_TextToString fn=%llX", (unsigned long long)fn);
    }
    if (fn == 0) fn = g_convTextToStringFn.load();
    if (fn == 0) return {};
    struct RawFText { uint8_t bytes[0x10]; };
    struct ConvTextParams {
        RawFText inText;
        SkillNameFString returnValue;
    };
    static_assert(offsetof(ConvTextParams, returnValue) == 0x10);
    ConvTextParams params{};
    if (!ReadValue(ftextAddr, params.inText)) return {};
    if (!CallObjectUFunction(cdo, fn, &params)) return {};
    if (!params.returnValue.data || params.returnValue.num <= 1 || params.returnValue.num > 512) return {};
    const int length = params.returnValue.num - 1;
    std::wstring wide(static_cast<size_t>(length), L'\0');
    if (!SafeRead(reinterpret_cast<uintptr_t>(params.returnValue.data), wide.data(),
                  static_cast<size_t>(length) * sizeof(wchar_t))) return {};
    const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return {};
    std::string result(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, result.data(), utf8Len, nullptr, nullptr);
    return result;
}

std::string GetSkillDisplayNameZh(int id, uintptr_t asset) {
    auto it = g_skillZhNameCache.find(id);
    if (it != g_skillZhNameCache.end()) return it->second;
    std::string result;
    if (asset != 0) result = ResolveFTextUtf8(asset + 0x38);
    if (result.empty() || result.find("MISSING STRING TABLE") != std::string::npos) {
        if (const char* zh = SkillDisplayNameZhFallback(id)) result = zh;
    }
    if (result.empty()) result = SkillDisplayName(id); // English fallback if FText unavailable
    g_skillZhNameCache.emplace(id, result);
    Log("SKILLNAME id=%d name=%s", id, result.c_str());
    return result;
}

void EnforceReveal() {
    if (!g_forceInspect) return;
    std::vector<uintptr_t> targets;
    {
        std::lock_guard<std::mutex> lock(g_glassesMutex);
        for (const GlassInfo& g : g_glasses) {
            if (!g.isOpenedToPlayer) targets.push_back(g.glass);
        }
    }
    if (targets.empty()) return;
    if (!g_openToPlayerResolveTried) {
        g_openToPlayerFn = FindGlassFunction(targets.front(), "OpenToPlayer");
        g_openToPlayerResolveTried = true;
        Log("Reveal: BCS_Glass::OpenToPlayer fn=%llX", (unsigned long long)g_openToPlayerFn);
    }
    if (g_openToPlayerFn == 0) return;
    static ULONGLONG lastAttempt = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - lastAttempt < 400) return;
    lastAttempt = now;
    for (uintptr_t glass : targets) {
        // KnownToPlayer is set before the call, matching the reference implementation.
        WriteU8(glass + 0x2EE, 1);
        const bool called = CallGlassOpenToPlayer(glass);
        Log("Reveal: OpenToPlayer(%llX) called=%d", (unsigned long long)glass, called ? 1 : 0);
    }
}

void PickBestCandidate(const std::vector<Candidate>& all, uintptr_t wantedActorRva,
                       uintptr_t& out) {
    const Candidate* best = nullptr;
    for (const Candidate& c : all) {
        if (c.actorVtRva != wantedActorRva) continue;
        if (c.max <= 0 || c.max > kPlausibleMax) continue;
        if (!best || c.max > best->max || (c.max == best->max && c.addr > best->addr)) best = &c;
    }
    out = best ? best->addr : 0;
}

void DiscoveryScan() {
    static bool firstScan = true;
    if (firstScan) { Log("DiscoveryScan start"); firstScan = false; }
    std::vector<Candidate> all = ScanCandidates();
    uintptr_t hp = *g_hookPlayerSlot;
    uintptr_t ho = *g_hookOtherSlot;
    uintptr_t sp = hp ? hp : 0;
    uintptr_t se = ho ? ho : 0;
    if (sp == 0) PickBestCandidate(all, kPlayerActorVtableRva, sp);
    if (se == 0) PickBestCandidate(all, kEnemyActorVtableRva, se);
    g_scanPlayerAddr.store(sp);
    g_scanEnemyAddr.store(se);
    {
        std::lock_guard<std::mutex> lock(g_candidatesMutex);
        g_candidates = all;
    }
    Log("scan: %zu role candidates; selected YOU=%llX FEMME=%llX (hook YOU=%llX FEMME=%llX)",
        all.size(), (unsigned long long)sp, (unsigned long long)se,
        (unsigned long long)hp, (unsigned long long)ho);
}

void DiscoveryLoop() {
    ULONGLONG lastScan = 0;
    ULONGLONG lastGlassScan = 0;
    for (;;) {
        if (g_discoveryStop.load()) break;
        const bool requested = g_rescanRequested.exchange(false);
        const bool missingHook = (*g_hookPlayerSlot == 0 || *g_hookOtherSlot == 0);
        const ULONGLONG now = GetTickCount64();
        bool need = requested;
        if (!need && missingHook && now - lastScan >= 2500) need = true;
        if (need) {
            lastScan = now;
            DiscoveryScan();
        }
        if (now - lastGlassScan >= 300) {
            lastGlassScan = now;
            GlassesDiscoveryStep();
        }
        Sleep(100);
    }
    g_discoveryExited.store(true);
}

// ---------- in-process code hook for active status capture / auto-zero ----------
void Put32(uint8_t* p, int32_t v) { memcpy(p, &v, 4); }
void Put64(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); }
void PutJcc32(uint8_t* code, size_t off, uintptr_t cave, size_t targetOff) {
    code[off] = 0x0F; code[off + 1] = 0x84;
    Put32(code + off + 2, static_cast<int32_t>((int64_t)(cave + targetOff) - (int64_t)(cave + off + 6)));
}
void PutJmp32(uint8_t* code, size_t off, uintptr_t cave, uintptr_t targetAbs) {
    code[off] = 0xE9;
    Put32(code + off + 1, static_cast<int32_t>((int64_t)targetAbs - (int64_t)(cave + off + 5)));
}

void* AllocNear(uintptr_t target, size_t size) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
    const uintptr_t base = target & ~(gran - 1);
    const uintptr_t minAddr = 0x10000;
    const uintptr_t maxAddr = (uintptr_t)si.lpMaximumApplicationAddress;
    for (uintptr_t delta = 0; delta < 0x70000000ull; delta += gran) {
        for (int sign = 0; sign < 2; ++sign) {
            if (delta == 0 && sign == 1) continue;
            const uintptr_t cand = sign == 0 ? base + delta : base - delta;
            if (cand < minAddr || cand + size > maxAddr) continue;
            if (cand < (uintptr_t)si.lpMinimumApplicationAddress) continue;
            void* p = VirtualAlloc(reinterpret_cast<void*>(cand), size,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (p) return p;
        }
    }
    return nullptr;
}

uintptr_t FindPatternInMainModule(const uint8_t* pattern, size_t patternLen) {
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_moduleBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(g_moduleBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    const uintptr_t end = g_moduleBase + nt->OptionalHeader.SizeOfImage;
    uintptr_t addr = g_moduleBase;
    while (addr < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
        const uintptr_t rb = (uintptr_t)mbi.BaseAddress;
        const size_t rs = mbi.RegionSize;
        const uintptr_t next = rb + rs;
        if (next <= addr) break;
        if (mbi.State == MEM_COMMIT && IsReadableProtection(mbi.Protect) && rs >= patternLen) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(rb);
            for (size_t i = 0; i + patternLen <= rs; ++i) {
                if (p[i] == pattern[0] && memcmp(p + i, pattern, patternLen) == 0) {
                    return rb + i;
                }
            }
        }
        addr = next;
    }
    return 0;
}

bool InstallDrinkHook() {
    const uint8_t pattern[] = {0x89, 0x86, 0x24, 0x01, 0x00, 0x00,
                               0x85, 0xC9, 0x7E, 0x34, 0x66, 0x0F, 0x6E, 0xC8};
    // Prefer the known RVA (verified against the AOB) to avoid a whole-image scan.
    uintptr_t site = g_moduleBase + kDrinkHookRva;
    uint8_t check[sizeof(pattern)]{};
    if (!SafeRead(site, check, sizeof(check)) || memcmp(check, pattern, sizeof(pattern)) != 0) {
        Log("fixed RVA did not match; falling back to AOB scan");
        site = FindPatternInMainModule(pattern, sizeof(pattern));
    }
    if (site == 0) {
        Log("InstallDrinkHook: AOB not found!");
        return false;
    }
    g_hookSite = site;
    Log("drink hook site=%llX (rva=%llX)", (unsigned long long)site,
        (unsigned long long)(site - g_moduleBase));

    // Allocate code cave near the site so a 5-byte relative jmp is enough.
    uint8_t* cave = reinterpret_cast<uint8_t*>(AllocNear(site, 0x1000));
    if (!cave) {
        Log("InstallDrinkHook: AllocNear failed");
        return false;
    }
    g_hookCave = reinterpret_cast<uintptr_t>(cave);

    // Data slots inside the cave (all within +-2GB of code, so RIP-relative works).
    const uintptr_t slotPlayer = g_hookCave + 0x300;
    const uintptr_t slotOther  = g_hookCave + 0x308;
    const uintptr_t slotLast   = g_hookCave + 0x310;
    const uintptr_t slotPlayerLock = g_hookCave + 0x318; // u8: override player's incoming value?
    const uintptr_t slotOtherLock  = g_hookCave + 0x319; // u8
    const uintptr_t slotPlayerValue = g_hookCave + 0x320; // int32 target when player lock is on
    const uintptr_t slotOtherValue  = g_hookCave + 0x324; // int32 target when other lock is on
    const uintptr_t slotOriginalPlayer = g_hookCave + 0x328; // original EAX before lock override
    const uintptr_t slotOriginalOther  = g_hookCave + 0x32C;
    const uintptr_t slotThunkPlayer = g_hookCave + 0x330; // u64: LuaDrinkPreThunkPlayer pointer
    const uintptr_t slotThunkOther  = g_hookCave + 0x338; // u64
    const uintptr_t slotLuaPlayer = g_hookCave + 0x340;   // i32: value returned by the Lua trampoline
    const uintptr_t slotLuaOther  = g_hookCave + 0x344;
    const uintptr_t slotPreHits  = g_hookCave + 0x348;    // u32: how often the trampoline ran
    g_hookPlayerSlot = reinterpret_cast<volatile uintptr_t*>(slotPlayer);
    g_hookOtherSlot = reinterpret_cast<volatile uintptr_t*>(slotOther);
    g_hookLastSlot = reinterpret_cast<volatile uintptr_t*>(slotLast);
    g_hookPlayerLockFlag = reinterpret_cast<volatile uint8_t*>(slotPlayerLock);
    g_hookOtherLockFlag = reinterpret_cast<volatile uint8_t*>(slotOtherLock);
    g_hookPlayerLockValue = reinterpret_cast<volatile int32_t*>(slotPlayerValue);
    g_hookOtherLockValue = reinterpret_cast<volatile int32_t*>(slotOtherValue);
    g_hookOriginalPlayerValue = reinterpret_cast<volatile int32_t*>(slotOriginalPlayer);
    g_hookOriginalOtherValue = reinterpret_cast<volatile int32_t*>(slotOriginalOther);
    g_hookLuaPlayerValue = reinterpret_cast<volatile int32_t*>(slotLuaPlayer);
    g_hookLuaOtherValue = reinterpret_cast<volatile int32_t*>(slotLuaOther);
    g_hookPreHookHits = reinterpret_cast<volatile uint32_t*>(slotPreHits);
    *g_hookPlayerSlot = 0;
    *g_hookOtherSlot = 0;
    *g_hookLastSlot = 0;
    *g_hookPlayerLockFlag = 0;
    *g_hookOtherLockFlag = 0;
    *g_hookPlayerLockValue = 0;
    *g_hookOtherLockValue = 0;
    *g_hookOriginalPlayerValue = 0;
    *g_hookOriginalOtherValue = 0;
    *reinterpret_cast<volatile uint64_t*>(slotThunkPlayer) =
        reinterpret_cast<uint64_t>(&LuaDrinkPreThunkPlayer);
    *reinterpret_cast<volatile uint64_t*>(slotThunkOther) =
        reinterpret_cast<uint64_t>(&LuaDrinkPreThunkOther);
    *g_hookLuaPlayerValue = 0;
    *g_hookLuaOtherValue = 0;
    *g_hookPreHookHits = 0;

    // Build a small x64 stub with a tiny runtime emitter. Both sides get a generalized
    // "lock": before the original mov [rsi+0x124],eax, if that side's lock byte is 1,
    // load eax from its target slot. Lock byte 0 leaves the original game value alone.
    uint8_t code[512]{};
    size_t p = 0;
    auto u8 = [&](uint8_t v) { code[p++] = v; };
    auto u32 = [&](uint32_t v) { memcpy(code + p, &v, 4); p += 4; };
    auto u64 = [&](uint64_t v) { memcpy(code + p, &v, 8); p += 8; };
    auto rip32 = [&](uintptr_t target) {
        const int32_t d = static_cast<int32_t>((int64_t)target - (int64_t)(g_hookCave + p + 4));
        u32(static_cast<uint32_t>(d));
    };
    auto storeRsi = [&](uintptr_t slot) { u8(0x48); u8(0x89); u8(0x35); rip32(slot); };
    auto cmpRsi = [&](uintptr_t slot) { u8(0x48); u8(0x3B); u8(0x35); rip32(slot); };
    auto jccPlaceholder = [&]() -> size_t { u8(0x0F); u8(0x84); const size_t pos = p; u32(0); return pos; };
    auto jmpPlaceholder = [&]() -> size_t { u8(0xE9); const size_t pos = p; u32(0); return pos; };
    auto patchAbs = [&](size_t pos, uintptr_t targetAbs) {
        const int32_t rel = static_cast<int32_t>((int64_t)targetAbs - (int64_t)(g_hookCave + pos + 4));
        Put32(code + pos, rel);
    };
    auto cmpByteZero = [&](uintptr_t slot) {
        // CMP byte ptr [rip+disp32], imm8: next RIP is after the trailing imm8 (p+5),
        // NOT after the displacement (using rip32 here made both checks off by one).
        u8(0x80); u8(0x3D);
        const int32_t d = static_cast<int32_t>((int64_t)slot - (int64_t)(g_hookCave + p + 5));
        u32(static_cast<uint32_t>(d));
        u8(0x00);
    };
    auto movEaxFromSlot = [&](uintptr_t slot) {
        u8(0x8B); u8(0x05); rip32(slot);
    };
    auto storeEaxIntoCurrent = [&]() {
        u8(0x89); u8(0x86); u8(0x24); u8(0x01); u8(0x00); u8(0x00);
    };
    auto storeOriginalEax = [&](uintptr_t slot) {
        u8(0x89); u8(0x05); rip32(slot); // mov [rip+disp32], eax
    };
    // v0.28.0: call the C++ pre-write helper through a pointer stored in the cave.
    // FF 15 disp32 = call qword ptr [rip+disp32] touches no register but RSP/RIP.
    auto callSlot = [&](uintptr_t slot) { u8(0xFF); u8(0x15); rip32(slot); };
    auto incDwordSlot = [&](uintptr_t slot) { u8(0xFF); u8(0x05); rip32(slot); };

    storeRsi(slotLast);
    cmpRsi(slotPlayer);
    const size_t jPlayer1 = jccPlaceholder();
    cmpRsi(slotOther);
    const size_t jOther1 = jccPlaceholder();

    // Unknown pointer: classify by owner actor vtable (preserve rax/r11 around the test).
    u8(0x50);                                   // push rax
    u8(0x41); u8(0x53);                         // push r11
    u8(0x48); u8(0x8B); u8(0x46); u8(0x20);   // mov rax,[rsi+0x20] (Outer actor)
    u8(0x48); u8(0x8B); u8(0x00);              // mov rax,[rax] (actor vtable)
    u8(0x49); u8(0xBB); u64(g_playerActorVtableAbs); // mov r11, player actor vtable
    u8(0x4C); u8(0x39); u8(0xD8);              // cmp rax,r11
    u8(0x41); u8(0x5B);                         // pop r11
    u8(0x58);                                   // pop rax
    const size_t jPlayer2 = jccPlaceholder();

    // ---- other / opponent path ----
    storeRsi(slotOther);
    // v0.28.1: fall through to otherPath for a first-sighting opponent too, so the
    // trampoline (and the old lock) also runs on that very first drink. Previously
    // this classification branch jumped straight to site+6 and skipped the override.
    const size_t otherPath = p;
    storeOriginalEax(slotOriginalOther);
    callSlot(slotThunkOther);       // eax = LuaDrinkPreValue(1, original)
    storeOriginalEax(slotLuaOther);
    incDwordSlot(slotPreHits);
    cmpByteZero(slotOtherLock);
    const size_t jOtherSkip = jccPlaceholder();
    movEaxFromSlot(slotOtherValue);
    const size_t otherWrite = p;
    patchAbs(jOtherSkip, g_hookCave + otherWrite);
    storeEaxIntoCurrent();
    const size_t jAfterOther = jmpPlaceholder();

    // ---- player path ----
    const size_t playerPath = p;
    storeRsi(slotPlayer);
    storeOriginalEax(slotOriginalPlayer);
    callSlot(slotThunkPlayer);      // eax = LuaDrinkPreValue(0, original)
    storeOriginalEax(slotLuaPlayer);
    incDwordSlot(slotPreHits);
    cmpByteZero(slotPlayerLock);
    const size_t jPlayerSkip = jccPlaceholder();
    movEaxFromSlot(slotPlayerValue);
    const size_t playerWrite = p;
    patchAbs(jPlayerSkip, g_hookCave + playerWrite);
    storeEaxIntoCurrent();
    const size_t jAfterPlayer = jmpPlaceholder();

    patchAbs(jPlayer1, g_hookCave + playerPath);
    patchAbs(jPlayer2, g_hookCave + playerPath);
    patchAbs(jOther1, g_hookCave + otherPath);
    patchAbs(jAfterOther, site + 6);
    patchAbs(jAfterPlayer, site + 6);
    memcpy(cave, code, p);

    // Save original 6 bytes and patch with E9 rel32 + NOP.
    memcpy(g_originalHookBytes, reinterpret_cast<const void*>(site), 6);
    DWORD oldProtect = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(site), 6, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("InstallDrinkHook: VirtualProtect site failed err=%lu", GetLastError());
        return false;
    }
    uint8_t* psite = reinterpret_cast<uint8_t*>(site);
    const int32_t rel = static_cast<int32_t>((int64_t)g_hookCave - (int64_t)(site + 5));
    psite[0] = 0xE9; Put32(psite + 1, rel); psite[5] = 0x90;
    VirtualProtect(reinterpret_cast<void*>(site), 6, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<LPCVOID>(site), 6);

    Log("InstallDrinkHook OK: cave=%llX stubLen=%zu slotPlayer=%llX slotOther=%llX lockP=%llX lockO=%llX valP=%llX valO=%llX origBytes=%02X %02X %02X %02X %02X %02X thunkP=%llX thunkO=%llX",
        (unsigned long long)g_hookCave, p, (unsigned long long)slotPlayer,
        (unsigned long long)slotOther,
        (unsigned long long)slotPlayerLock, (unsigned long long)slotOtherLock,
        (unsigned long long)slotPlayerValue, (unsigned long long)slotOtherValue,
        g_originalHookBytes[0], g_originalHookBytes[1], g_originalHookBytes[2],
        g_originalHookBytes[3], g_originalHookBytes[4], g_originalHookBytes[5],
        (unsigned long long)reinterpret_cast<uintptr_t>(&LuaDrinkPreThunkPlayer),
        (unsigned long long)reinterpret_cast<uintptr_t>(&LuaDrinkPreThunkOther));
    g_drinkHookInstalled = true;
    return true;
}

// ---------- Present hook + ImGui overlay ----------
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
PresentFn g_origPresent = nullptr;
void** g_presentVtableSlot = nullptr;

ID3D11Device* g_d3dDevice = nullptr;
ID3D11DeviceContext* g_d3dContext = nullptr;
HWND g_gameHwnd = nullptr;
WNDPROC g_origWndProc = nullptr;
bool g_imguiInited = false;
bool g_lastInsertDown = false;
uintptr_t g_lastLoggedHookValue = 0;
uint64_t g_lastHookHitLog = 0;
bool g_renderFailed = false;
int g_traceStage = 0;

void ApplyTrainerColors() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(12.0f, 10.0f);
    style.FramePadding = ImVec2(7.0f, 3.0f);
    style.ItemSpacing = ImVec2(8.0f, 5.0f);
    style.ItemInnerSpacing = ImVec2(5.0f, 4.0f);
    style.FrameRounding = 5.0f;
    style.GrabRounding = 5.0f;
    style.ChildRounding = 7.0f;
    style.WindowRounding = 10.0f;
    style.ScrollbarRounding = 8.0f;
    style.WindowBorderSize = 1.0f;

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.065f, 0.05f, 0.085f, 0.94f);
    c[ImGuiCol_ChildBg] = ImVec4(0.13f, 0.10f, 0.15f, 0.82f);
    c[ImGuiCol_PopupBg] = ImVec4(0.12f, 0.09f, 0.14f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.58f, 0.28f, 0.46f, 0.82f);
    c[ImGuiCol_Text] = ImVec4(0.96f, 0.93f, 0.96f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.67f, 0.59f, 0.70f, 1.00f);
    c[ImGuiCol_FrameBg] = ImVec4(0.21f, 0.15f, 0.24f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.32f, 0.20f, 0.35f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.44f, 0.23f, 0.42f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.43f, 0.20f, 0.36f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.95f, 0.32f, 0.56f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.80f, 0.17f, 0.40f, 1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.96f, 0.35f, 0.60f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.00f, 0.50f, 0.69f, 1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(1.00f, 0.46f, 0.66f, 1.00f);
    c[ImGuiCol_PlotHistogram] = ImVec4(0.45f, 0.92f, 0.78f, 1.00f);
    c[ImGuiCol_PlotHistogramHovered] = ImVec4(0.57f, 1.00f, 0.86f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.38f, 0.19f, 0.35f, 1.00f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.62f, 0.26f, 0.46f, 1.00f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.80f, 0.28f, 0.51f, 1.00f);
    c[ImGuiCol_Separator] = ImVec4(0.38f, 0.24f, 0.38f, 0.85f);
    c[ImGuiCol_SeparatorHovered] = ImVec4(0.85f, 0.30f, 0.54f, 1.0f);
    c[ImGuiCol_SeparatorActive] = ImVec4(1.00f, 0.40f, 0.64f, 1.0f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(0.75f, 0.25f, 0.45f, 0.45f);
}

float ClampPct(int current, int max) {
    if (max <= 0) return 0.0f;
    float f = static_cast<float>(current) / static_cast<float>(max);
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    return f;
}

bool SetCurrent(uintptr_t addr, int value) {
    if (addr == 0) return false;
    if (value < 0) value = 0;
    if (value > kMaxFieldLimit) value = kMaxFieldLimit;
    StatusView s;
    if (!LoadStatus(addr, s)) return false;
    const bool ok = WriteInt32(addr + 0x124, value);
    WriteFloat32(addr + 0x130, ClampPct(value, s.max));
    Log("SetCurrent(%llX) -> %d (ok=%d)", (unsigned long long)addr, value, ok ? 1 : 0);
    return ok;
}

bool SetMax(uintptr_t addr, int value) {
    if (addr == 0) return false;
    if (value < 1) value = 1;
    if (value > kMaxFieldLimit) value = kMaxFieldLimit;
    StatusView s;
    if (!LoadStatus(addr, s)) return false;
    const bool ok = WriteInt32(addr + 0x12C, value);
    WriteFloat32(addr + 0x130, ClampPct(s.current, value));
    Log("SetMax(%llX) -> %d (ok=%d)", (unsigned long long)addr, value, ok ? 1 : 0);
    return ok;
}

uintptr_t ActivePlayerAddr() {
    const uintptr_t h = *g_hookPlayerSlot;
    return h ? h : g_scanPlayerAddr.load();
}
uintptr_t ActiveEnemyAddr() {
    const uintptr_t h = *g_hookOtherSlot;
    return h ? h : g_scanEnemyAddr.load();
}

uintptr_t ActiveAddrForSide(int side) {
    return side == 0 ? ActivePlayerAddr() : ActiveEnemyAddr();
}

int ClampTypedInt(int v, int lo, int hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

// Change the actual alcohol degree of the cup currently occupying slot 0/1/2.
// Empirically verified: editing +0x4C changes the damage the game applies when that
// cup is chosen (and the game then fills FinalAlcohol/ResultAlcohol from it).
bool WriteCupAlcohol(int slot, int value) {
    value = ClampTypedInt(value, 0, kCupFieldLimit);
    std::lock_guard<std::mutex> lock(g_glassesMutex);
    if (slot < 0 || slot >= static_cast<int>(g_glasses.size())) return false;
    GlassInfo& g = g_glasses[slot];
    if (g.glass == 0 || g.drinkData == 0) return false;
    uintptr_t currentAsset = 0;
    if (!ReadValue(g.glass + 0x2E0, currentAsset) || currentAsset != g.drinkData) return false;
    if (g.alcohol == value) return true;
    const int old = g.alcohol;
    const bool ok = WriteInt32(g.drinkData + 0x4C, value);
    if (ok) g.alcohol = value;
    Log("SetCupDegree[%d] asset=%llX degree %d -> %d ok=%d",
        slot, (unsigned long long)g.drinkData, old, value, ok ? 1 : 0);
    return ok;
}

void EnforceCupLocks() {
    if (!g_cupsDisplayReady.load()) return; // "洗牌中": wait for three settled cups again
    for (int i = 0; i < 3; ++i) {
        if (!g_cupUi.hold[i]) continue;
        int target = ClampTypedInt(g_cupUi.field[i], 0, kCupFieldLimit);
        bool need = false;
        {
            std::lock_guard<std::mutex> lock(g_glassesMutex);
            if (i < static_cast<int>(g_glasses.size()) && g_glasses[i].alcohol != target) need = true;
        }
        if (need) WriteCupAlcohol(i, target);
    }
}

void DrawCupControls(const std::vector<GlassInfo>& cups) {
    const ImVec4 green(0.30f, 1.00f, 0.55f, 1.0f);
    const ImVec4 amber(1.00f, 0.72f, 0.36f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, green);
    ImGui::TextUnformatted("酒透视");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("左 / 中 / 右 真实度数");
    ImGui::SameLine();
    const bool highConfidence = g_cupsDisplayReady.load() && cups.size() == 3;
    if (highConfidence) ImGui::TextColored(green, "置信度高");
    else ImGui::TextColored(amber, "置信度低");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("置信度高：恰好3只有效杯，且位置已稳定在 -26 / 0 / +26。\n置信度低：正在洗牌、有重复/移动中的杯子，或对象尚未读全；数值仍显示原始扫描的前3项。");
    }

    // Direct raw display, always: show the first three valid objects in the sorted raw
    // list immediately, even while the shuffle has 6/9 objects or moving positions.
    // The confidence text is advisory only and never hides the numbers.
    const int available = std::min<int>(3, static_cast<int>(cups.size()));
    for (int i = 0; i < available; ++i) {
        const int actual = ClampTypedInt(cups[i].alcohol, 0, kCupFieldLimit);
        // When idle and unlocked the box mirrors the live value. While the user is
        // typing, keep exactly what they typed so auto-sync never fights the edit.
        if (!g_cupUi.hold[i] && !g_cupUi.editing[i]) g_cupUi.field[i] = actual;
    }
    for (int i = available; i < 3; ++i) g_cupUi.editing[i] = false;

    static const char* names[3] = {"左", "中", "右"};
    for (int i = 0; i < 3; ++i) {
        ImGui::PushID(0xC0 + i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(green, "%s", names[i]);
        ImGui::SameLine();
        if (i >= available) {
            ImGui::TextDisabled("—");
            ImGui::PopID();
            continue;
        }
        ImGui::SetNextItemWidth(112.0f);
        if (ImGui::InputInt("##cupTarget", &g_cupUi.field[i], 0, 0)) {
            g_cupUi.field[i] = ClampTypedInt(g_cupUi.field[i], 0, kCupFieldLimit);
            if (g_cupUi.hold[i]) WriteCupAlcohol(i, g_cupUi.field[i]);
        }
        g_cupUi.editing[i] = ImGui::IsItemActive();
        ImGui::SameLine();
        if (ImGui::Checkbox("##cupHold", &g_cupUi.hold[i])) {
            g_cupUi.field[i] = ClampTypedInt(g_cupUi.field[i], 0, kCupFieldLimit);
            if (g_cupUi.hold[i]) {
                WriteCupAlcohol(i, g_cupUi.field[i]);
                Log("UI cup HOLD ON slot=%d target=%d", i, g_cupUi.field[i]);
            } else {
                Log("UI cup RELEASE=APPLY slot=%d value=%d", i, g_cupUi.field[i]);
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("勾选：立刻写入并持续锁定这只杯的度数\n取消：停止锁定（已写入的值保留）");
        }
        ImGui::PopID();
    }
    // Two independent view-only toggles. Both survive Insert hiding the main window.
    ImGui::Checkbox("显示独立酒度指示器", &g_showIndicator);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("只读顶部指示器的独立开关；勾选后即使按 Insert 隐藏主菜单也会保留。");
    }
    ImGui::Checkbox("显示绿色透视框", &g_showEspBoxes);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("绿色方框的独立开关；勾选后即使按 Insert 隐藏主菜单也会保留。");
    }
    ImGui::Checkbox("强制已查验（游戏直接显示度数）", &g_forceInspect);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("调用 BCS_Glass::OpenToPlayer 把当前场上的杯设为已查验，让游戏自己显示真实度数。\n这是游戏状态修改，建议只在选杯前使用。");
    }
}

// Display-only HUD controlled by the main menu checkbox above. It is intentionally
// independent of g_showOverlay (Insert), so hiding the trainer menu does not hide it.
void DrawCupIndicator(const std::vector<GlassInfo>& cups) {
    if (!g_showIndicator || cups.size() != 3) return;
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, 10.0f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.040f, 0.055f, 0.060f, 0.88f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.30f, 1.00f, 0.55f, 0.70f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 7.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav;
    ImGui::Begin("##PukeyDegreeIndicator", nullptr, flags);
    const ImVec4 green(0.30f, 1.00f, 0.55f, 1.0f);
    const ImVec4 amber(1.00f, 0.72f, 0.36f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, green);
    ImGui::TextUnformatted("酒度");
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, 12.0f);
    static const char* names[3] = {"左", "中", "右"};
    const int available = std::min<int>(3, static_cast<int>(cups.size()));
    for (int i = 0; i < 3; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 14.0f);
        ImGui::TextColored(green, "%s", names[i]);
        ImGui::SameLine(0.0f, 4.0f);
        if (i < available) ImGui::Text("%d", cups[i].alcohol);
        else ImGui::TextDisabled("—");
    }
    ImGui::SameLine(0.0f, 16.0f);
    const bool highConfidence = g_cupsDisplayReady.load() && cups.size() == 3;
    if (highConfidence) ImGui::TextColored(green, "置信度高");
    else ImGui::TextColored(amber, "置信度低");
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

bool LuaGetFFieldName(uintptr_t field, std::string& out);  // defined later (ue.* helpers)

// v0.31.0 ESP: real world->screen projection using PlayerController::ProjectWorldLocationToScreen.
// The old calibrated box was at world offsets top=-5.68 / bottom=-18.79 and half width=5.06
// around the glass RootComponent world location (observed -26/0/+26, -140, 141).
struct EspProjectionLayout {
    int worldOffset = -1, worldSize = 0;
    int screenOffset = -1, screenSize = 0;
    int relativeOffset = -1;
    int returnOffset = -1;
    int totalSize = 0;
    bool valid() const {
        return worldOffset >= 0 && worldSize == 24 && screenOffset >= 0 && screenSize == 16 &&
               totalSize > 0 && totalSize <= 256;
    }
};

uintptr_t FindEspPlayerController() {
    static uintptr_t cached = 0;
    static ULONGLONG lastTry = 0;
    if (cached && IsCanonicalPtr(cached)) {
        uintptr_t cls = 0;
        std::string cn;
        if (ReadValue(cached + kObjectClassOffset, cls) && IsCanonicalPtr(cls) &&
            GetUObjectName(cls, cn) && cn == "BP_PlayerController_MainGame_C") return cached;
        cached = 0;
    }
    const ULONGLONG now = GetTickCount64();
    if (lastTry != 0 && now - lastTry < 1000) return 0;
    lastTry = now;
    if (g_moduleBase == 0) return 0;
    uintptr_t chunkTable = 0;
    int32_t num = 0;
    if (!ReadValue(g_moduleBase + kRvaGUObjectArray, chunkTable) || !IsCanonicalPtr(chunkTable)) return 0;
    if (!ReadValue(g_moduleBase + kRvaGUObjectArray + 8, num) || num <= 0 || num > 2000000) return 0;
    const int32_t chunks = (num + kObjectChunkSize - 1) / kObjectChunkSize;
    for (int32_t c = 0; c < chunks; ++c) {
        uintptr_t chunk = 0;
        if (!ReadValue(chunkTable + static_cast<uintptr_t>(c) * 8, chunk) || !IsCanonicalPtr(chunk)) continue;
        const int32_t items = std::min<int32_t>(kObjectChunkSize, num - c * kObjectChunkSize);
        for (int32_t i = 0; i < items; ++i) {
            uintptr_t obj = 0;
            if (!ReadValue(chunk + static_cast<uintptr_t>(i) * kObjectItemSize + 8, obj) || !IsCanonicalPtr(obj)) continue;
            uintptr_t cls = 0;
            std::string cn;
            if (!ReadValue(obj + kObjectClassOffset, cls) || !IsCanonicalPtr(cls) || !GetUObjectName(cls, cn) ||
                cn != "BP_PlayerController_MainGame_C") continue;
            std::string nm;
            if (!GetUObjectName(obj, nm) || nm.rfind("Default__", 0) == 0) continue;
            cached = obj;
            Log("ESP: projection PlayerController found obj=%llX", static_cast<unsigned long long>(obj));
            return obj;
        }
    }
    return 0;
}

EspProjectionLayout GetEspProjectionLayout(uintptr_t fn) {
    EspProjectionLayout L;
    uintptr_t prop = 0;
    if (!ReadValue(fn + 0x50, prop) || !IsCanonicalPtr(prop)) return L;
    for (int guard = 0; guard < 128 && IsCanonicalPtr(prop); ++guard) {
        std::string name;
        if (LuaGetFFieldName(prop, name)) {
            int off = 0, size = 0;
            if (ReadValue(prop + 0x44, off) && ReadValue(prop + 0x34, size)) {
                L.totalSize = std::max(L.totalSize, off + size);
                if (name == "WorldLocation") { L.worldOffset = off; L.worldSize = size; }
                else if (name == "ScreenLocation") { L.screenOffset = off; L.screenSize = size; }
                else if (name.rfind("bPlayerViewportRelative", 0) == 0) L.relativeOffset = off;
                else if (name == "ReturnValue") L.returnOffset = off;
            }
        }
        uintptr_t next = 0;
        if (!ReadValue(prop + 0x18, next) || next == prop) break;
        prop = next;
    }
    return L;
}

bool EspProjectWorld(uintptr_t pc, uintptr_t fn, double x, double y, double z, float& outX, float& outY) {
    if (!pc || !fn) return false;
    static uintptr_t layoutFn = 0;
    static EspProjectionLayout layout;
    if (layoutFn != fn) {
        layoutFn = fn;
        layout = GetEspProjectionLayout(fn);
        Log("ESP: projection layout world=%d/%d screen=%d/%d rel=%d ret=%d total=%d valid=%d",
            layout.worldOffset, layout.worldSize, layout.screenOffset, layout.screenSize,
            layout.relativeOffset, layout.returnOffset, layout.totalSize, layout.valid() ? 1 : 0);
    }
    if (!layout.valid()) return false;
    uint8_t buf[256]{};
    memcpy(buf + layout.worldOffset, &x, 8);
    memcpy(buf + layout.worldOffset + 8, &y, 8);
    memcpy(buf + layout.worldOffset + 16, &z, 8);
    if (layout.relativeOffset >= 0) buf[layout.relativeOffset] = 0;
    if (!CallObjectUFunction(pc, fn, buf)) return false;
    if (layout.returnOffset >= 0 && buf[layout.returnOffset] == 0) return false;
    double sx = 0, sy = 0;
    memcpy(&sx, buf + layout.screenOffset, 8);
    memcpy(&sy, buf + layout.screenOffset + 8, 8);
    if (!std::isfinite(sx) || !std::isfinite(sy)) return false;
    outX = static_cast<float>(sx);
    outY = static_cast<float>(sy);
    return true;
}

void DrawCupEspBoxes(const std::vector<GlassInfo>& cups) {
    // Requested simplification: only draw anything while there are exactly 3 cups.
    if (!g_showEspBoxes || cups.size() != 3) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    if (ds.x < 10.0f || ds.y < 10.0f) return;
    const ImU32 green = IM_COL32(65, 255, 130, 255);
    const ImU32 dark = IM_COL32(8, 24, 16, 210);
    static const char* names[3] = {"左", "中", "右"};

    uintptr_t pc = FindEspPlayerController();
    uintptr_t projectFn = pc ? FindGlassFunction(pc, "ProjectWorldLocationToScreen") : 0;
    static bool loggedProjectionOk = false;
    static double kTopOffset = -5.68, kBottomOffset = -18.79, kHalfWidth = 5.06;

    for (int i = 0; i < 3; ++i) {
        const GlassInfo& g = cups[i];
        if (!g.hasPosition) continue;
        float cx = 0.0f, top = 0.0f, bottom = 0.0f, halfW = 0.0f;
        bool projected = false;
        if (projectFn) {
            const double midZ = g.worldZ + (kTopOffset + kBottomOffset) * 0.5;
            float px = 0, py = 0, tx = 0, ty = 0, bx = 0, by = 0, lx = 0, ly = 0, rx = 0, ry = 0;
            if (EspProjectWorld(pc, projectFn, g.lateral, g.height, g.worldZ, px, py) &&
                EspProjectWorld(pc, projectFn, g.lateral, g.height, g.worldZ + kTopOffset, tx, ty) &&
                EspProjectWorld(pc, projectFn, g.lateral, g.height, g.worldZ + kBottomOffset, bx, by) &&
                EspProjectWorld(pc, projectFn, g.lateral - kHalfWidth, g.height, midZ, lx, ly) &&
                EspProjectWorld(pc, projectFn, g.lateral + kHalfWidth, g.height, midZ, rx, ry)) {
                if (by > ty && rx > lx) {
                    cx = px; top = ty; bottom = by; halfW = (rx - lx) * 0.5f;
                    projected = true;
                    if (!loggedProjectionOk) {
                        loggedProjectionOk = true;
                        Log("ESP: projection active cup=%d center=(%.1f,%.1f) box=(%.1f..%.1f x %.1f..%.1f)",
                            i, cx, py, cx - halfW, cx + halfW, top, bottom);
                    }
                }
            }
        }
        if (!projected) {
            // Fallback: old static calibration for 1298x728 selection screen.
            cx = ds.x * (0.49923f + static_cast<float>(g.lateral) * (0.14830f / 26.0f));
            top = ds.y * 0.6003f;
            bottom = ds.y * 0.7363f;
            halfW = ds.x * 0.0295f;
        }
        const ImVec2 p1(cx - halfW, top), p2(cx + halfW, bottom);
        dl->AddRect(p1, p2, green, 3.0f, 0, 2.2f);
        const float tick = std::min(14.0f, (p2.x - p1.x) * 0.25f);
        dl->AddLine(p1, ImVec2(p1.x + tick, p1.y), green, 3.0f);
        dl->AddLine(p1, ImVec2(p1.x, p1.y + tick), green, 3.0f);
        dl->AddLine(p2, ImVec2(p2.x - tick, p2.y), green, 3.0f);
        dl->AddLine(p2, ImVec2(p2.x, p2.y - tick), green, 3.0f);

        char label[96];
        _snprintf_s(label, sizeof(label), _TRUNCATE, "%s %d度", names[i], g.alcohol);
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const ImVec2 tp(cx - ts.x * 0.5f, top - ts.y - 5.0f);
        dl->AddRectFilled(ImVec2(tp.x - 4.0f, tp.y - 2.0f), ImVec2(tp.x + ts.x + 4.0f, tp.y + ts.y + 2.0f),
                          dark, 3.0f);
        dl->AddText(tp, green, label);
    }
}

// ---------- P1 player progress controls ----------
bool ReadProgressField(int idx, int& out) {
    if (idx < 0 || idx >= kProgressFieldCount) return false;
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    return ReadValue(pp + kProgressFieldDefs[idx].offset, out);
}

bool WriteProgressField(int idx, int value) {
    if (idx < 0 || idx >= kProgressFieldCount) return false;
    const ProgressFieldDef& def = kProgressFieldDefs[idx];
    value = ClampTypedInt(value, def.minValue, def.maxValue);
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    int old = -1;
    ReadValue(pp + def.offset, old);
    const bool ok = WriteInt32(pp + def.offset, value);
    static ULONGLONG lastLog[kProgressFieldCount]{};
    const ULONGLONG now = GetTickCount64();
    if (lastLog[idx] == 0 || now - lastLog[idx] >= 1000) {
        lastLog[idx] = now;
        Log("UI P1 SET %s offset=%X old=%d new=%d ok=%d", def.label, (unsigned)def.offset,
            old, value, ok ? 1 : 0);
    }
    return ok;
}

void EnforceProgressLocks() {
    if (g_progressAddr.load() == 0) return;
    for (int i = 0; i < kProgressFieldCount; ++i) {
        ProgressFieldUi& u = g_progressUi[i];
        if (!u.hold) continue;
        u.value = ClampTypedInt(u.value, kProgressFieldDefs[i].minValue, kProgressFieldDefs[i].maxValue);
        int actual = 0;
        if (!ReadProgressField(i, actual)) continue;
        if (actual != u.value) WriteProgressField(i, u.value);
    }
}

void DrawPlayerProgress() {
    const ImVec4 green(0.30f, 1.00f, 0.55f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, green);
    ImGui::TextUnformatted("玩家成长");
    ImGui::PopStyleColor();
    if (g_progressAddr.load() == 0) {
        ImGui::TextDisabled("尚未发现 BCS_PlayerProgressSubsystem…");
        return;
    }
    for (int i = 0; i < kProgressFieldCount; ++i) {
        const ProgressFieldDef& def = kProgressFieldDefs[i];
        ProgressFieldUi& u = g_progressUi[i];
        int actual = 0;
        const bool readable = ReadProgressField(i, actual);
        if (!readable) {
            ImGui::TextDisabled("%s  —", def.label);
            continue;
        }
        actual = ClampTypedInt(actual, def.minValue, def.maxValue);
        if (!u.hold && !u.editing) u.value = actual;

        ImGui::PushID(0xE0 + i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(def.label);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(92.0f);
        if (ImGui::InputInt("##p1Value", &u.value, 0, 0)) {
            u.value = ClampTypedInt(u.value, def.minValue, def.maxValue);
            if (u.hold) WriteProgressField(i, u.value);
        }
        u.editing = ImGui::IsItemActive();
        ImGui::SameLine();
        if (ImGui::Checkbox("##p1Hold", &u.hold)) {
            if (u.hold) {
                u.value = ClampTypedInt(u.value, def.minValue, def.maxValue);
                WriteProgressField(i, u.value);
                Log("UI P1 HOLD ON %s target=%d", def.label, u.value);
            } else {
                Log("UI P1 RELEASE=APPLY %s value=%d", def.label, u.value);
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("勾选：立刻写入并持续保持该值\n取消：停止强制（已写入的值保留）");
        }
        ImGui::PopID();
    }
}

// ---------- current hand (BCS_PlayerProgressSubsystem::CurrentSkillItems) ----------
const char* SkillDisplayName(int id) {
    switch (id) {
        case 1: return "Check";
        case 2: return "Double-Fist";
        case 3: return "Cool Off";
        case 4: return "Demon's Blessing";
        case 5: return "Bell of Confusion";
        case 6: return "Breakthrough";
        case 7: return "Doping";
        case 8: return "Heaven or Hell";
        case 9: return "Pukey Kiss";
        case 10: return "Resetting Shot";
        case 101: return "Demon's Liver Lv.1";
        case 102: return "Demon's Liver Lv.2";
        case 103: return "Demon's Liver Lv.3";
        case 104: return "Demon's Liver MAX";
        case 201: return "Bad Buzz Lv.1";
        case 202: return "Bad Buzz Lv.2";
        case 203: return "Bad Buzz Lv.3";
        case 204: return "Bad Buzz MAX";
        default: return "Unknown";
    }
}

int ReadSkillId(uintptr_t asset) {
    if (!IsCanonicalPtr(asset)) return 0;
    int id = 0;
    return ReadValue(asset + 0x34, id) ? id : 0;
}

bool ReadCurrentHand(std::vector<uintptr_t>& items, int& num, int& maxCapacity) {
    items.clear();
    num = 0;
    maxCapacity = 0;
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    uintptr_t data = 0;
    int32_t n = 0;
    int32_t cap = 0;
    if (!ReadValue(pp + kProgressCurrentSkillItems, data)) return false;
    if (!ReadValue(pp + kProgressCurrentSkillItems + 8, n)) return false;
    if (!ReadValue(pp + kProgressCurrentSkillItems + 12, cap)) return false;
    if (n < 0 || n > 64 || cap < n || cap > 1024) return false;
    if (n > 0 && !IsCanonicalPtr(data)) return false;
    items.assign(static_cast<size_t>(n), 0);
    for (int i = 0; i < n; ++i) {
        if (!ReadValue(data + static_cast<uintptr_t>(i) * sizeof(uintptr_t), items[i])) {
            items.clear();
            n = 0;
            return false;
        }
    }
    num = n;
    maxCapacity = cap;
    return true;
}

void RefreshHandUI() {
    const uintptr_t pp = g_progressAddr.load();
    const uintptr_t ui = g_mainUiWidgetAddr.load();
    if (pp == 0) return;
    static uintptr_t fnNotify = 0;
    static uintptr_t fnSync = 0;
    if (fnNotify == 0) fnNotify = FindGlassFunction(pp, "NotifyCurrentSkillItemsRearranged");
    if (fnSync == 0 && ui != 0) fnSync = FindGlassFunction(ui, "SyncHandCards");
    const bool notifyOk = (fnNotify != 0) && CallObjectUFunction(pp, fnNotify, nullptr);
    // SyncHandCards(TArray<BCS_SkillItemDataAsset*> HandItems) has one by-value TArray
    // parameter (16 bytes: Data, Num, Max). Null params caused an access violation.
    struct HandSyncParams {
        uintptr_t data;
        int32_t num;
        int32_t max;
    } params{};
    bool syncOk = false;
    if (fnSync != 0 && ui != 0) {
        uintptr_t data = 0;
        int32_t n = 0;
        int32_t cap = 0;
        if (ReadValue(pp + kProgressCurrentSkillItems, data) &&
            ReadValue(pp + kProgressCurrentSkillItems + 8, n) &&
            ReadValue(pp + kProgressCurrentSkillItems + 12, cap) &&
            IsCanonicalPtr(data) && n > 0 && cap >= n) {
            params.data = data;
            params.num = n;
            params.max = cap;
            syncOk = CallObjectUFunction(ui, fnSync, &params);
        }
    }
    Log("HAND: refresh notify=%d(%llX) sync=%d(%llX) ui=%llX",
        notifyOk ? 1 : 0, (unsigned long long)fnNotify, syncOk ? 1 : 0,
        (unsigned long long)fnSync, (unsigned long long)ui);
}

bool ReplaceCurrentHandSlot(int index, const SkillAssetOption& option) {
    if (index < 0 || option.asset == 0) return false;
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    uintptr_t data = 0;
    int32_t n = 0;
    int32_t cap = 0;
    if (!ReadValue(pp + kProgressCurrentSkillItems, data) ||
        !ReadValue(pp + kProgressCurrentSkillItems + 8, n) ||
        !ReadValue(pp + kProgressCurrentSkillItems + 12, cap)) return false;
    if (index >= n || !IsCanonicalPtr(data)) return false;
    uintptr_t old = 0;
    ReadValue(data + static_cast<uintptr_t>(index) * sizeof(uintptr_t), old);
    const bool ok = WriteU64(data + static_cast<uintptr_t>(index) * sizeof(uintptr_t), option.asset);
    Log("HAND: replace slot=%d old=%llX(id=%d) new=%llX(id=%d) ok=%d",
        index, (unsigned long long)old, ReadSkillId(old), (unsigned long long)option.asset,
        option.id, ok ? 1 : 0);
    if (ok) RefreshHandUI();
    return ok;
}

bool RemoveCurrentHandSlot(int index) {
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    uintptr_t data = 0;
    int32_t n = 0;
    int32_t cap = 0;
    if (!ReadValue(pp + kProgressCurrentSkillItems, data) ||
        !ReadValue(pp + kProgressCurrentSkillItems + 8, n) ||
        !ReadValue(pp + kProgressCurrentSkillItems + 12, cap)) return false;
    if (index < 0 || index >= n || !IsCanonicalPtr(data)) return false;
    uintptr_t item = 0;
    if (!ReadValue(data + static_cast<uintptr_t>(index) * sizeof(uintptr_t), item)) return false;
    static uintptr_t fnRemove = 0;
    if (fnRemove == 0) fnRemove = FindGlassFunction(pp, "RemoveCurrentSkillItem");
    if (fnRemove == 0) {
        Log("HAND: RemoveCurrentSkillItem UFunction not found");
        return false;
    }
    struct RemoveParams { uintptr_t SkillItem; };
    RemoveParams params{item};
    const bool called = CallObjectUFunction(pp, fnRemove, &params);
    int32_t after = n;
    ReadValue(pp + kProgressCurrentSkillItems + 8, after);
    Log("HAND: remove slot=%d item=%llX(id=%d) called=%d num=%d->%d",
        index, (unsigned long long)item, ReadSkillId(item), called ? 1 : 0, n, after);
    if (called) RefreshHandUI();
    return called;
}

bool AddCurrentHandCard(const SkillAssetOption& option) {
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0 || option.asset == 0) return false;
    int32_t before = 0;
    if (!ReadValue(pp + kProgressCurrentSkillItems + 8, before)) return false;
    if (before < 0 || before >= 64) {
        Log("HAND: add refused, current num=%d", before);
        return false;
    }
    static uintptr_t fnAdd = 0;
    if (fnAdd == 0) fnAdd = FindGlassFunction(pp, "AddCurrentSkillItemAllowOverLimit");
    if (fnAdd == 0) {
        Log("HAND: AddCurrentSkillItemAllowOverLimit UFunction not found");
        return false;
    }
    struct AddParams { uintptr_t SourceSkillItem; };
    AddParams params{option.asset};
    const bool called = CallObjectUFunction(pp, fnAdd, &params);
    int32_t after = before;
    ReadValue(pp + kProgressCurrentSkillItems + 8, after);
    Log("HAND: add id=%d asset=%llX called=%d num=%d->%d",
        option.id, (unsigned long long)option.asset, called ? 1 : 0, before, after);
    if (called) RefreshHandUI();
    return called;
}

bool IsSkillUnlockedById(int id) {
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    uintptr_t data = 0;
    int32_t n = 0;
    int32_t cap = 0;
    if (!ReadValue(pp + kProgressUnlockedSkillItems, data) ||
        !ReadValue(pp + kProgressUnlockedSkillItems + 8, n) ||
        !ReadValue(pp + kProgressUnlockedSkillItems + 12, cap)) return false;
    if (n < 0 || n > 64 || !IsCanonicalPtr(data)) return false;
    for (int i = 0; i < n; ++i) {
        uintptr_t asset = 0;
        if (ReadValue(data + static_cast<uintptr_t>(i) * sizeof(uintptr_t), asset) &&
            ReadSkillId(asset) == id) return true;
    }
    return false;
}

uintptr_t FindCatalogSkillAsset(int id) {
    std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
    for (const SkillAssetOption& option : g_skillCatalog) {
        if (option.id == id) return option.asset;
    }
    return 0;
}

bool IsSkillUnlockedByFunction(uintptr_t asset) {
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0 || asset == 0) return false;
    static uintptr_t fnIsUnlocked = 0;
    if (fnIsUnlocked == 0) fnIsUnlocked = FindGlassFunction(pp, "IsSkillItemUnlocked");
    if (fnIsUnlocked == 0) return false;
    struct IsUnlockedParams {
        uintptr_t SkillItem;
        uint8_t ReturnValue;
        uint8_t pad[7];
    } params{asset, 0, {}};
    if (!CallObjectUFunction(pp, fnIsUnlocked, &params)) return false;
    return params.ReturnValue != 0;
}

int ReadSkillRankById(int id) {
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return -1;
    static uintptr_t fnGet = 0;
    if (fnGet == 0) fnGet = FindGlassFunction(pp, "GetSkillRank");
    if (fnGet == 0) return -1;
    struct GetRankParams {
        int32_t SkillItemID;
        int32_t ReturnValue;
    } params{id, 0};
    if (!CallObjectUFunction(pp, fnGet, &params)) return -1;
    return params.ReturnValue;
}

bool SetSkillRankById(int id, int rank) {
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    static uintptr_t fnSet = 0;
    if (fnSet == 0) fnSet = FindGlassFunction(pp, "SetSkillRank");
    if (fnSet == 0) {
        Log("SKILL: SetSkillRank UFunction not found");
        return false;
    }
    struct SetRankParams {
        int32_t SkillItemID;
        int32_t NewRank;
    } params{id, rank};
    const bool called = CallObjectUFunction(pp, fnSet, &params);
    const int after = ReadSkillRankById(id);
    const bool unlocked = IsSkillUnlockedById(id);
    const bool fnUnlocked = IsSkillUnlockedByFunction(FindCatalogSkillAsset(id));
    Log("SKILL: SetSkillRank id=%d target=%d called=%d readback=%d unlockedArray=%d isUnlocked=%d",
        id, rank, called ? 1 : 0, after, unlocked ? 1 : 0, fnUnlocked ? 1 : 0);
    return called;
}

struct SkillArrayHeader {
    uintptr_t data;
    int32_t num;
    int32_t max;
};
static_assert(sizeof(SkillArrayHeader) == 16);

bool WriteSkillArrayHeader(uintptr_t addr, const SkillArrayHeader& h) {
    return WriteU64(addr, h.data) && WriteInt32(addr + 8, h.num) && WriteInt32(addr + 12, h.max);
}

// SetSkillRank changes the rank only; it does NOT insert into UnlockedSkillItems
// (verified live: isUnlocked stayed 0). We grow UnlockedSkillItems by temporarily lending
// it the game's own CurrentSkillItems slot and calling the game's own
// AddCurrentSkillItemAllowOverLimit repeatedly. That UFunction appends using the game
// allocator, so the resulting TArray is valid game memory. Then the two headers are
// swapped back. CurrentSkillItems itself is restored byte-for-byte.
bool AppendUnlockedSkillItems(const std::vector<SkillAssetOption>& missing) {
    if (missing.empty()) return true;
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    SkillArrayHeader unlocked{}, current{};
    if (!ReadValue(pp + kProgressUnlockedSkillItems, unlocked) ||
        !ReadValue(pp + kProgressCurrentSkillItems, current)) return false;
    if (unlocked.num < 0 || unlocked.num > 64 || unlocked.max < unlocked.num ||
        current.num < 0 || current.num > 64 || current.max < current.num) {
        Log("SKILL: append unlock aborted, bad array header U=(%llX,%d,%d) C=(%llX,%d,%d)",
            (unsigned long long)unlocked.data, unlocked.num, unlocked.max,
            (unsigned long long)current.data, current.num, current.max);
        return false;
    }
    if (unlocked.data != 0 && unlocked.data == current.data) {
        Log("SKILL: append unlock aborted, arrays alias");
        return false;
    }
    static uintptr_t fnAdd = 0;
    if (fnAdd == 0) fnAdd = FindGlassFunction(pp, "AddCurrentSkillItemAllowOverLimit");
    if (fnAdd == 0) {
        Log("SKILL: AddCurrentSkillItemAllowOverLimit UFunction not found");
        return false;
    }

    // 1) clear unlocked (so it cannot dangle if the append reallocates the buffer),
    //    lend that buffer to CurrentSkillItems.
    WriteSkillArrayHeader(pp + kProgressUnlockedSkillItems, SkillArrayHeader{0, 0, 0});
    if (!WriteSkillArrayHeader(pp + kProgressCurrentSkillItems, unlocked)) {
        WriteSkillArrayHeader(pp + kProgressUnlockedSkillItems, unlocked);
        return false;
    }
    for (const SkillAssetOption& option : missing) {
        struct AddParams { uintptr_t SourceSkillItem; };
        AddParams params{option.asset};
        CallObjectUFunction(pp, fnAdd, &params);
    }
    SkillArrayHeader grown{};
    const bool readGrown = ReadValue(pp + kProgressCurrentSkillItems, grown);
    // 2) put the grown game-owned buffer back into UnlockedSkillItems and restore the
    //    original CurrentSkillItems header exactly as it was before the operation.
    const bool putU = readGrown && grown.num <= 64 && grown.max >= grown.num &&
                      WriteSkillArrayHeader(pp + kProgressUnlockedSkillItems, grown);
    const bool putC = WriteSkillArrayHeader(pp + kProgressCurrentSkillItems, current);
    Log("SKILL: append unlocked requested=%zu oldNum=%d newNum=%d putU=%d restoreCurrent=%d",
        missing.size(), unlocked.num, readGrown ? grown.num : -1, putU ? 1 : 0, putC ? 1 : 0);
    if (putU && putC) {
        RefreshHandUI();
        const bool sampleUnlocked = missing.empty() ? false :
            IsSkillUnlockedByFunction(missing.front().asset);
        Log("SKILL: append unlocked new unlocked-array count=%d sampleIsUnlocked=%d",
            grown.num, sampleUnlocked ? 1 : 0);
        return true;
    }
    return false;
}

bool RemoveSkillFromUnlockedList(int id) {
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return false;
    uintptr_t data = 0;
    int32_t n = 0;
    int32_t cap = 0;
    if (!ReadValue(pp + kProgressUnlockedSkillItems, data) ||
        !ReadValue(pp + kProgressUnlockedSkillItems + 8, n) ||
        !ReadValue(pp + kProgressUnlockedSkillItems + 12, cap)) return false;
    if (n <= 0 || n > 64 || !IsCanonicalPtr(data)) return false;
    for (int i = 0; i < n; ++i) {
        uintptr_t asset = 0;
        ReadValue(data + static_cast<uintptr_t>(i) * sizeof(uintptr_t), asset);
        if (ReadSkillId(asset) != id) continue;
        for (int j = i; j + 1 < n; ++j) {
            uintptr_t next = 0;
            ReadValue(data + static_cast<uintptr_t>(j + 1) * sizeof(uintptr_t), next);
            WriteU64(data + static_cast<uintptr_t>(j) * sizeof(uintptr_t), next);
        }
        WriteU64(data + static_cast<uintptr_t>(n - 1) * sizeof(uintptr_t), 0);
        WriteInt32(pp + kProgressUnlockedSkillItems + 8, n - 1);
        Log("SKILL: removed id=%d from UnlockedSkillItems num=%d->%d", id, n, n - 1);
        return true;
    }
    return false;
}

bool UnlockSkillById(int id) {
    const int before = ReadSkillRankById(id);
    if (IsSkillUnlockedById(id)) return true;
    std::vector<SkillAssetOption> missing;
    {
        std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
        for (const SkillAssetOption& option : g_skillCatalog) {
            if (option.id == id) { missing.push_back(option); break; }
        }
    }
    if (missing.empty()) return false;
    const bool ok = AppendUnlockedSkillItems(missing);
    if (ok) SetSkillRankById(id, 0); // raw rank 0 is displayed as Lv.1 (just unlocked)
    Log("SKILL: unlock id=%d beforeRank=%d nowUnlocked=%d ok=%d",
        id, before, IsSkillUnlockedById(id) ? 1 : 0, ok ? 1 : 0);
    return ok;
}

void UnlockAllSkills() {
    std::vector<SkillAssetOption> catalog;
    {
        std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
        catalog = g_skillCatalog;
    }
    std::vector<SkillAssetOption> missing;
    for (const SkillAssetOption& option : catalog) {
        if (!IsSkillUnlockedById(option.id)) missing.push_back(option);
    }
    const bool ok = AppendUnlockedSkillItems(missing);
    if (ok) {
        for (const SkillAssetOption& option : missing) {
            SetSkillRankById(option.id, 0); // Lv.1 = just unlocked
        }
    }
    Log("SKILL: unlock all -> missing=%zu ok=%d", missing.size(), ok ? 1 : 0);
}

void SetAllSkillsMax() {
    UnlockAllSkills();
    std::vector<SkillAssetOption> catalog;
    {
        std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
        catalog = g_skillCatalog;
    }
    for (const SkillAssetOption& option : catalog) {
        SetSkillRankById(option.id, 3);
    }
    Log("SKILL: set all catalog entries to raw rank 3 (Lv.MAX) requested");
}

// state: 0 = locked, 1 = Lv.1 (just unlocked), 2 = Lv.2, 3 = Lv.3, 4 = Lv.MAX
bool SetSkillStateById(int id, int state) {
    if (state <= 0) {
        const int before = ReadSkillRankById(id);
        const bool removed = RemoveSkillFromUnlockedList(id);
        SetSkillRankById(id, 0);
        // The "未解锁" side must also push an update to the game's card UI; otherwise
        // a card removed from UnlockedSkillItems can remain face-up until reopening.
        RefreshHandUI();
        const bool nowUnlocked = IsSkillUnlockedById(id);
        const int nowRank = ReadSkillRankById(id);
        Log("SKILL: state id=%d -> UNLOCKED removed=%d rank=%d->%d unlocked=%d",
            id, removed ? 1 : 0, before, nowRank, nowUnlocked ? 1 : 0);
        return !nowUnlocked;
    }
    if (state > 4) state = 4;
    if (!IsSkillUnlockedById(id)) {
        if (!UnlockSkillById(id)) {
            Log("SKILL: state id=%d -> %d failed, unlock step failed", id, state);
            return false;
        }
    }
    const int rawRank = state - 1; // raw 0/1/2/3 -> display Lv.1/Lv.2/Lv.3/Lv.MAX
    const bool setOk = SetSkillRankById(id, rawRank);
    const bool finalState = setOk && IsSkillUnlockedById(id) && ReadSkillRankById(id) == rawRank;
    Log("SKILL: state id=%d -> %d final=%d", id, state, finalState ? 1 : 0);
    return finalState;
}

void DrawHandControls() {
    const ImVec4 green(0.30f, 1.00f, 0.55f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, green);
    ImGui::TextUnformatted("当前手牌");
    ImGui::PopStyleColor();

    std::vector<uintptr_t> items;
    int num = 0;
    int maxCapacity = 0;
    if (!ReadCurrentHand(items, num, maxCapacity)) {
        ImGui::TextDisabled("当前手牌：—（尚未进入对局或正切换阶段）");
        return;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("（%d 张 / 容量 %d）", num, maxCapacity);
    if (num == 0) {
        ImGui::TextDisabled("当前没有手牌，可在下方添加");
    }

    std::vector<SkillAssetOption> catalog;
    {
        std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
        catalog = g_skillCatalog;
    }
    if (catalog.empty()) {
        ImGui::TextDisabled("可选卡牌目录尚未扫描到；当前手牌只读：");
    }
    bool changed = false;
    for (int i = 0; i < num; ++i) {
        const uintptr_t currentAsset = items[i];
        const int currentId = ReadSkillId(currentAsset);
        char preview[128];
        if (currentId > 0) {
            const std::string currentName = GetSkillDisplayNameZh(currentId, currentAsset);
            _snprintf_s(preview, sizeof(preview), _TRUNCATE, "#%02d  %s  (ID %d)",
                        i, currentName.c_str(), currentId);
        } else {
            _snprintf_s(preview, sizeof(preview), _TRUNCATE, "#%02d  ?  (%llX)", i,
                        (unsigned long long)currentAsset);
        }
        ImGui::PushID(0x1000 + i);
        ImGui::SetNextItemWidth(320.0f);
        if (catalog.empty()) {
            ImGui::TextUnformatted(preview);
        } else if (ImGui::BeginCombo("##handReplace", preview)) {
            for (const SkillAssetOption& option : catalog) {
                char choice[128];
                const std::string optionName = GetSkillDisplayNameZh(option.id, option.asset);
                _snprintf_s(choice, sizeof(choice), _TRUNCATE, "ID %d  %s", option.id,
                            optionName.c_str());
                const bool selected = (option.id == currentId);
                if (ImGui::Selectable(choice, selected)) {
                    ReplaceCurrentHandSlot(i, option);
                }
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("点开选择要把这个手牌槽位替换成的酒诡牌\n选择后立即写入玩家进度的 CurrentSkillItems");
        }
        if (!catalog.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("删##handDelete")) {
                RemoveCurrentHandSlot(i);
                changed = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("从当前手牌移除这一张");
            }
        }
        ImGui::PopID();
        if (changed) break;
    }
    if (changed) return;

    if (!catalog.empty()) {
        ImGui::SetNextItemWidth(320.0f);
        if (ImGui::BeginCombo("##handAdd", "＋ 添加一张手牌…")) {
            for (const SkillAssetOption& option : catalog) {
                char choice[128];
                const std::string optionName = GetSkillDisplayNameZh(option.id, option.asset);
                _snprintf_s(choice, sizeof(choice), _TRUNCATE, "ID %d  %s", option.id,
                            optionName.c_str());
                if (ImGui::Selectable(choice, false)) {
                    AddCurrentHandCard(option);
                    changed = true;
                    break;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("选择一张酒诡加入当前手牌\n使用 AddCurrentSkillItemAllowOverLimit，可超过手牌上限");
        }
    }
}

void DrawSkillBookControls() {
    if (!ImGui::CollapsingHeader("酒诡解锁 / 卡等级##SkillBook")) return;
    std::vector<SkillAssetOption> catalog;
    {
        std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
        catalog = g_skillCatalog;
    }
    if (catalog.empty()) {
        ImGui::TextDisabled("尚未扫描到酒诡目录…");
        return;
    }
    if (ImGui::SmallButton("全部 Lv.MAX")) {
        SetAllSkillsMax();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("解锁所有酒诡并把全部等级设为 Lv.MAX");
    }

    static const char* stateNames[5] = {"未解锁", "Lv.1", "Lv.2", "Lv.3", "Lv.MAX"};
    for (const SkillAssetOption& option : catalog) {
        const bool unlocked = IsSkillUnlockedById(option.id);
        const int rank = ReadSkillRankById(option.id);
        // Underlying GetSkillRank is 0-based: raw 0/1/2/3 = Lv.1/Lv.2/Lv.3/Lv.MAX.
        int state = unlocked ? (rank + 1) : 0;
        if (state > 4) state = 4;
        const std::string name = GetSkillDisplayNameZh(option.id, option.asset);
        char line[160];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "ID %d  %s", option.id, name.c_str());
        ImGui::PushID(0x3000 + option.id);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(line);
        ImGui::SameLine(250.0f);
        ImGui::SetNextItemWidth(150.0f);
        if (ImGui::BeginCombo("##skillState", stateNames[state])) {
            for (int s = 0; s <= 4; ++s) {
                const bool selected = (s == state);
                if (ImGui::Selectable(stateNames[s], selected)) {
                    SetSkillStateById(option.id, s);
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("未解锁：移出 UnlockedSkillItems 并把 rank 设为 0\nLv.1：刚解锁\nLv.2 / Lv.3 / Lv.MAX：解锁并设为该等级");
        }
        ImGui::PopID();
    }
}

// ---------- trainer config file (C:\Users\Public\PGSTMod\config.ini by default; path is editable) ----------
// Defined in the Lua section below. SaveTrainerConfig calls this so the [scripts]
// section (auto-run flag per script) is always part of the same ini file.
void AppendScriptConfigSection(std::string& text);
void LuaApplyAutoRunFlagsFromConfigText(const std::string& text);
std::string TrimConfigText(const std::string& text) {
    size_t a = 0;
    while (a < text.size() && (text[a] == ' ' || text[a] == '\t' || text[a] == '\r' || text[a] == '\n')) ++a;
    size_t b = text.size();
    while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\r' || text[b - 1] == '\n')) --b;
    return text.substr(a, b - a);
}

std::string NormalizeConfigPath(const std::string& input) {
    std::string s = TrimConfigText(input);
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s = TrimConfigText(s.substr(1, s.size() - 2));
    }
    return s;
}

std::wstring ConfigPathUtf8ToWide(const std::string& path) {
    if (path.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), static_cast<int>(path.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring wide(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), static_cast<int>(path.size()), &wide[0], n);
    return wide;
}

bool ReadConfigFile(const std::string& path, std::string& out, DWORD& error) {
    out.clear();
    error = 0;
    const std::wstring wide = ConfigPathUtf8ToWide(path);
    HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { error = GetLastError(); return false; }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > 1024 * 1024) {
        error = GetLastError(); if (error == 0) error = ERROR_FILE_TOO_LARGE; CloseHandle(h); return false;
    }
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    const BOOL ok = out.empty() ? TRUE : ReadFile(h, &out[0], static_cast<DWORD>(out.size()), &got, nullptr);
    if (!ok) error = GetLastError();
    CloseHandle(h);
    if (!ok || got != out.size()) { if (error == 0) error = ERROR_READ_FAULT; out.clear(); return false; }
    return true;
}

void EnsureConfigDirectory(const std::wstring& filePath) {
    const size_t slash = filePath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return;
    const std::wstring dir = filePath.substr(0, slash);
    for (size_t i = 0; i < dir.size(); ++i) {
        if (dir[i] != L'\\' && dir[i] != L'/') continue;
        if (i == 0 || (i == 2 && dir.size() > 1 && dir[1] == L':')) continue;
        CreateDirectoryW(dir.substr(0, i).c_str(), nullptr);
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

bool WriteConfigFile(const std::string& path, const std::string& text, DWORD& error) {
    error = 0;
    const std::wstring wide = ConfigPathUtf8ToWide(path);
    if (wide.empty()) { error = ERROR_INVALID_PARAMETER; return false; }
    EnsureConfigDirectory(wide);
    HANDLE h = CreateFileW(wide.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { error = GetLastError(); return false; }
    DWORD wrote = 0;
    const BOOL ok = text.empty() ? TRUE : WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr);
    if (!ok) error = GetLastError();
    CloseHandle(h);
    if (!ok || wrote != text.size()) { if (error == 0) error = ERROR_WRITE_FAULT; return false; }
    return true;
}

void SaveTrainerConfig(std::string path) {
    path = NormalizeConfigPath(path);
    if (path.empty()) { g_configStatus = "保存失败：路径为空"; return; }
    // If the user opened 杂项 directly before the 酒量 tab was ever drawn, the side
    // edit boxes have not been seeded yet. Seed them from the live status here so
    // the saved config does not contain meaningless zeros.
    for (int side = 0; side < 2; ++side) {
        if (g_ui[side].fieldsInit) continue;
        const uintptr_t addr = ActiveAddrForSide(side);
        StatusView live;
        if (addr != 0 && LoadStatus(addr, live)) {
            g_ui[side].curField = ClampTypedInt(live.current, 0, kMaxFieldLimit);
            g_ui[side].maxField = ClampTypedInt(live.max, 1, kMaxFieldLimit);
            g_ui[side].fieldsFor = addr;
            g_ui[side].fieldsInit = true;
        }
    }
    // Seed cup/progress inputs from live game values if those tabs were never opened.
    // Checked holds keep their target value; only unlocked/unedited boxes are mirrored.
    {
        const std::vector<GlassInfo> liveCups = SnapshotGlasses();
        const int available = std::min<int>(3, static_cast<int>(liveCups.size()));
        for (int i = 0; i < available; ++i) {
            if (!g_cupUi.hold[i] && !g_cupUi.editing[i]) {
                g_cupUi.field[i] = ClampTypedInt(liveCups[i].alcohol, 0, kCupFieldLimit);
            }
        }
        for (int i = 0; i < kProgressFieldCount; ++i) {
            if (g_progressUi[i].hold || g_progressUi[i].editing) continue;
            int actual = 0;
            if (ReadProgressField(i, actual)) {
                g_progressUi[i].value = ClampTypedInt(actual, kProgressFieldDefs[i].minValue, kProgressFieldDefs[i].maxValue);
            }
        }
    }
    std::string text;
    text += "# PGST Mod trainer configuration (UI state only, not game saves)\r\n";
    text += "version=1\r\n";
    auto add = [&](const char* key, int value) {
        char line[128];
        _snprintf_s(line, sizeof(line), _TRUNCATE, "%s=%d\r\n", key, value);
        text += line;
    };
    add("show_indicator", g_showIndicator ? 1 : 0);
    add("show_esp", g_showEspBoxes ? 1 : 0);
    add("force_inspect", g_forceInspect ? 1 : 0);
    static const char* sideNames[2] = {"you", "femme"};
    for (int side = 0; side < 2; ++side) {
        char key[64];
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_cur", sideNames[side]); add(key, g_ui[side].curField);
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_max", sideNames[side]); add(key, g_ui[side].maxField);
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_lock_cur", sideNames[side]); add(key, g_ui[side].lockCurrent ? 1 : 0);
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_lock_max", sideNames[side]); add(key, g_ui[side].forceMax ? 1 : 0);
    }
    for (int i = 0; i < 3; ++i) {
        char key[64];
        _snprintf_s(key, sizeof(key), _TRUNCATE, "cup%d", i); add(key, g_cupUi.field[i]);
        _snprintf_s(key, sizeof(key), _TRUNCATE, "cup%d_hold", i); add(key, g_cupUi.hold[i] ? 1 : 0);
    }
    static const char* progressNames[kProgressFieldCount] = {
        "level", "xp", "alcohol_max", "initial_hand", "hand_limit", "lp", "coins"
    };
    for (int i = 0; i < kProgressFieldCount; ++i) {
        add(progressNames[i], g_progressUi[i].value);
        char key[64];
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_hold", progressNames[i]);
        add(key, g_progressUi[i].hold ? 1 : 0);
    }
    // Full mod snapshot: all 18 酒诡 states (unlocked + rank) and the current hand.
    static const int kSkillStateIds[] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
        101, 102, 103, 104, 201, 202, 203, 204
    };
    if (g_progressAddr.load() != 0) {
        for (int id : kSkillStateIds) {
            const bool unlocked = IsSkillUnlockedById(id);
            const int rank = ReadSkillRankById(id);
            int state = unlocked ? rank + 1 : 0;
            if (state < 1) state = 1;
            if (state > 4) state = 4;
            char key[32];
            _snprintf_s(key, sizeof(key), _TRUNCATE, "skill_%d", id);
            add(key, state);
        }
        std::vector<uintptr_t> handItems;
        int handNum = 0, handCapacity = 0;
        if (ReadCurrentHand(handItems, handNum, handCapacity)) {
            add("hand_num", handNum);
            for (int i = 0; i < handNum; ++i) {
                char key[32];
                _snprintf_s(key, sizeof(key), _TRUNCATE, "hand_%d", i);
                add(key, ReadSkillId(handItems[i]));
            }
        }
    }
    AppendScriptConfigSection(text);
    DWORD error = 0;
    const bool ok = WriteConfigFile(path, text, error);
    if (ok) {
        _snprintf_s(g_configPath, sizeof(g_configPath), _TRUNCATE, "%s", path.c_str());
        g_configStatus = "已保存：" + path;
        Log("CONFIG: save ok path=%s bytes=%zu", path.c_str(), text.size());
    } else {
        char msg[160];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "保存失败：%s (err=%lu)", path.c_str(), (unsigned long)error);
        g_configStatus = msg;
        Log("CONFIG: save failed path=%s err=%lu", path.c_str(), (unsigned long)error);
    }
}

void LoadTrainerConfig(std::string path) {
    path = NormalizeConfigPath(path);
    if (path.empty()) { g_configStatus = "读取失败：路径为空"; return; }
    std::string text;
    DWORD error = 0;
    if (!ReadConfigFile(path, text, error)) {
        char msg[160];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "读取失败：%s (err=%lu)", path.c_str(), (unsigned long)error);
        g_configStatus = msg;
        Log("CONFIG: load failed path=%s err=%lu", path.c_str(), (unsigned long)error);
        return;
    }
    std::unordered_map<std::string, std::string> kv;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = TrimConfigText(text.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[TrimConfigText(line.substr(0, eq))] = TrimConfigText(line.substr(eq + 1));
    }
    auto getInt = [&](const char* key, int fallback) -> int {
        auto it = kv.find(key);
        if (it == kv.end()) return fallback;
        char* end = nullptr;
        const long value = std::strtol(it->second.c_str(), &end, 10);
        if (end == it->second.c_str()) return fallback;
        return static_cast<int>(value);
    };
    g_showIndicator = getInt("show_indicator", g_showIndicator ? 1 : 0) != 0;
    g_showEspBoxes = getInt("show_esp", g_showEspBoxes ? 1 : 0) != 0;
    g_forceInspect = getInt("force_inspect", g_forceInspect ? 1 : 0) != 0;
    static const char* sideNames[2] = {"you", "femme"};
    for (int side = 0; side < 2; ++side) {
        char key[64];
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_cur", sideNames[side]);
        g_ui[side].curField = ClampTypedInt(getInt(key, g_ui[side].curField), 0, kMaxFieldLimit);
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_max", sideNames[side]);
        g_ui[side].maxField = ClampTypedInt(getInt(key, g_ui[side].maxField), 1, kMaxFieldLimit);
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_lock_cur", sideNames[side]);
        g_ui[side].lockCurrent = getInt(key, g_ui[side].lockCurrent ? 1 : 0) != 0;
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_lock_max", sideNames[side]);
        g_ui[side].forceMax = getInt(key, g_ui[side].forceMax ? 1 : 0) != 0;
        g_ui[side].curEditing = false;
        g_ui[side].maxEditing = false;
        // If status is already known, make these loaded locks survive DrawSide's
        // first-init path instead of being reset to the live value.
        const uintptr_t addr = ActiveAddrForSide(side);
        if (!g_ui[side].fieldsInit && addr != 0) {
            StatusView live;
            if (LoadStatus(addr, live)) {
                g_ui[side].fieldsFor = addr;
                g_ui[side].fieldsInit = true;
            }
        }
    }
    for (int i = 0; i < 3; ++i) {
        char key[64];
        _snprintf_s(key, sizeof(key), _TRUNCATE, "cup%d", i);
        g_cupUi.field[i] = ClampTypedInt(getInt(key, g_cupUi.field[i]), 0, kCupFieldLimit);
        _snprintf_s(key, sizeof(key), _TRUNCATE, "cup%d_hold", i);
        g_cupUi.hold[i] = getInt(key, g_cupUi.hold[i] ? 1 : 0) != 0;
        g_cupUi.editing[i] = false;
    }
    static const char* progressNames[kProgressFieldCount] = {
        "level", "xp", "alcohol_max", "initial_hand", "hand_limit", "lp", "coins"
    };
    for (int i = 0; i < kProgressFieldCount; ++i) {
        g_progressUi[i].value = ClampTypedInt(getInt(progressNames[i], g_progressUi[i].value),
                                              kProgressFieldDefs[i].minValue, kProgressFieldDefs[i].maxValue);
        char key[64];
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_hold", progressNames[i]);
    g_progressUi[i].hold = getInt(key, g_progressUi[i].hold ? 1 : 0) != 0;
        g_progressUi[i].editing = false;
    }
    LuaApplyAutoRunFlagsFromConfigText(text);
    // Restore the 18 酒诡 states and the current hand from the same snapshot.
    // Older config files without skill_*/hand_num keys simply skip these steps.
    int skillsSeen = 0, skillsChanged = 0, skillsFailed = 0;
    int wantedHand = -1, restoredHand = 0;
    bool handSnapshotPresent = kv.find("hand_num") != kv.end();
    if (g_progressAddr.load() != 0) {
        static const int kSkillStateIds[] = {
            1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
            101, 102, 103, 104, 201, 202, 203, 204
        };
        for (int id : kSkillStateIds) {
            char key[32];
            _snprintf_s(key, sizeof(key), _TRUNCATE, "skill_%d", id);
            auto it = kv.find(key);
            if (it == kv.end()) continue;
            ++skillsSeen;
            const int desired = ClampTypedInt(getInt(key, 0), 0, 4);
            const bool unlockedNow = IsSkillUnlockedById(id);
            int current = unlockedNow ? ReadSkillRankById(id) + 1 : 0;
            if (current < 1) current = 1;
            if (current > 4) current = 4;
            if (current == desired) continue;
            if (SetSkillStateById(id, desired)) ++skillsChanged;
            else ++skillsFailed;
        }
        if (handSnapshotPresent) {
            wantedHand = ClampTypedInt(getInt("hand_num", -1), 0, 64);
            // Remove all current hand slots first, then re-add in the saved order.
            for (int guard = 0; guard < 64; ++guard) {
                int currentNum = 0;
                if (!ReadValue(g_progressAddr.load() + kProgressCurrentSkillItems + 8, currentNum) || currentNum <= 0) break;
                if (!RemoveCurrentHandSlot(0)) break;
            }
            for (int i = 0; i < wantedHand; ++i) {
                char key[32];
                _snprintf_s(key, sizeof(key), _TRUNCATE, "hand_%d", i);
                const int id = getInt(key, -1);
                if (id <= 0) continue;
                SkillAssetOption option;
                bool found = false;
                {
                    std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
                    for (const SkillAssetOption& candidate : g_skillCatalog) {
                        if (candidate.id == id) { option = candidate; found = true; break; }
                    }
                }
                if (found && AddCurrentHandCard(option)) ++restoredHand;
            }
            Log("CONFIG: hand restore wanted=%d restored=%d", wantedHand, restoredHand);
        }
    }
    _snprintf_s(g_configPath, sizeof(g_configPath), _TRUNCATE, "%s", path.c_str());
    char msg[320];
    _snprintf_s(msg, sizeof(msg), _TRUNCATE,
        "已读取：%s（%zu 项；酒诡键%d项/改动%d失败%d；手牌恢复%d/%d；勾选锁定下一帧生效）",
        path.c_str(), kv.size(), skillsSeen, skillsChanged, skillsFailed, restoredHand, wantedHand < 0 ? 0 : wantedHand);
    g_configStatus = msg;
    Log("CONFIG: load ok path=%s keys=%zu skillsSeen=%d skillsChanged=%d skillsFailed=%d hand=%d/%d",
        path.c_str(), kv.size(), skillsSeen, skillsChanged, skillsFailed, restoredHand, wantedHand);
}

void ResetTrainerUiDefaults() {
    g_showIndicator = true;
    g_showEspBoxes = true;
    g_forceInspect = false;
    for (int side = 0; side < 2; ++side) {
        g_ui[side].lockCurrent = false;
        g_ui[side].forceMax = false;
        g_ui[side].curEditing = false;
        g_ui[side].maxEditing = false;
    }
    for (int i = 0; i < 3; ++i) {
        g_cupUi.hold[i] = false;
        g_cupUi.editing[i] = false;
    }
    for (int i = 0; i < kProgressFieldCount; ++i) {
        g_progressUi[i].hold = false;
        g_progressUi[i].editing = false;
    }
    g_configStatus = "已恢复界面默认（只清除锁定/开关；已写入游戏的数值不变）";
}

// Wrapped main-panel text uses a fixed maximum line width instead of wrapping to the
// current window width. That lets ImGui's AlwaysAutoResize compute a natural width
// from the content (and shrink again when switching to a narrower tab).
void MainTextWrapped(const char* fmt, ...) {
    char buf[4096];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    const float limit = std::clamp(ImGui::GetIO().DisplaySize.x - 100.0f, 280.0f, 620.0f);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + limit);
    ImGui::TextUnformatted(buf);
    ImGui::PopTextWrapPos();
}

void DrawMiscControls() {
    const ImVec4 green(0.30f, 1.00f, 0.55f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, green);
    ImGui::TextUnformatted("配置文件");
    ImGui::PopStyleColor();
    MainTextWrapped("保存全部参数：显示/输入/锁定 + 18张酒诡的解锁与等级 + 当前手牌（含顺序）。读取会应用并改写这些游戏状态。");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputText("##configPath", g_configPath, sizeof(g_configPath));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("可改成任意可写路径，例如 D:\\PGSTMod\\my.ini");
    if (ImGui::SmallButton("保存配置")) SaveTrainerConfig(g_configPath);
    ImGui::SameLine();
    if (ImGui::SmallButton("读取配置")) LoadTrainerConfig(g_configPath);
    ImGui::SameLine();
    if (ImGui::SmallButton("默认路径")) {
        _snprintf_s(g_configPath, sizeof(g_configPath), _TRUNCATE, "%s", "C:\\Users\\Public\\PGSTMod\\config.ini");
        g_configStatus = "路径已恢复为 C:\\Users\\Public\\PGSTMod\\config.ini";
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("恢复默认")) ResetTrainerUiDefaults();
    if (!g_configStatus.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.78f, 0.94f, 0.86f, 1.0f));
    MainTextWrapped("%s", g_configStatus.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("读取配置时若酒量方尚未 Hook 就绪，侧边锁定可能会被下一次初始化重置；请等 Hook 就绪后再读取。");
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextDisabled("Insert 隐藏/显示 · 配置为手动保存/读取");
    ImGui::Spacing();

    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.16f, 0.24f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.22f, 0.34f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.95f, 0.30f, 0.42f, 1.0f));
    if (ImGui::Button("卸载 PGST Mod", ImVec2(-1.0f, 0.0f))) {
        Log("UNLOAD requested by UI button");
        g_unloadRequested.store(true);
    }
    ImGui::PopStyleColor(3);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("恢复 Present / 酒杯 / WndProc 的 Hook，销毁覆盖层并释放本 DLL。\n已经写入的酒量、玩家成长、卡牌等级/解锁或已查验状态不会自动还原。");
    }
}

void DrawSide(int side) {
    const bool player = (side == 0);
    const uintptr_t addr = ActiveAddrForSide(side);
    const bool byHook = player ? (*g_hookPlayerSlot != 0) : (*g_hookOtherSlot != 0);
    const ImVec4 accent = player ? ImVec4(0.42f, 0.90f, 0.79f, 1.0f) : ImVec4(1.00f, 0.44f, 0.62f, 1.0f);
    StatusView s;
    if (!LoadStatus(addr, s)) {
        ImGui::PushStyleColor(ImGuiCol_Text, accent);
        ImGui::TextUnformatted(player ? "我方 YOU" : "对方 FEMME");
        ImGui::PopStyleColor();
        ImGui::TextDisabled("未捕获 · 自动扫描中（喝一杯触发 Hook）");
        return;
    }

    // Once we first see a valid status for this side, seed the edit boxes from real values.
    if (!g_ui[side].fieldsInit || g_ui[side].fieldsFor != addr) {
        g_ui[side].curField = ClampTypedInt(s.current, 0, kMaxFieldLimit);
        g_ui[side].maxField = ClampTypedInt(s.max, 1, kMaxFieldLimit);
        g_ui[side].fieldsInit = true;
        g_ui[side].fieldsFor = addr;
        g_ui[side].curEditing = false;
        g_ui[side].maxEditing = false;
        // A freshly-initialized side always starts unlocked, even if a previous
        // actor/state somehow left a toggle set.
        g_ui[side].lockCurrent = false;
        g_ui[side].forceMax = false;
    }
    // Idle inputs mirror the live values. Do not overwrite a box while its InputInt is
    // active (typing) or while it is a checked lock/forced target.
    if (!g_ui[side].lockCurrent && !g_ui[side].curEditing) {
        g_ui[side].curField = ClampTypedInt(s.current, 0, kMaxFieldLimit);
    }
    if (!g_ui[side].forceMax && !g_ui[side].maxEditing) {
        g_ui[side].maxField = ClampTypedInt(s.max, 1, kMaxFieldLimit);
    }

    ImGui::PushID(side);
    ImGui::PushStyleColor(ImGuiCol_Text, accent);
    ImGui::TextUnformatted(player ? "我方 YOU" : "对方 FEMME");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (byHook) ImGui::TextColored(ImVec4(0.42f, 0.92f, 0.78f, 1.0f), "● Hook");
    else ImGui::TextDisabled("○ scan");

    const float frac = ClampPct(s.current, s.max);
    char actual[96];
    _snprintf_s(actual, sizeof(actual), _TRUNCATE, "实际 %d / %d · %.1f%%%s", s.current, s.max,
                frac * 100.0f, s.busted ? " · busted" : "");
    const float tw = ImGui::CalcTextSize(actual).x;
    const float rightEdge = ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
    const float targetX = rightEdge - tw;
    if (targetX > ImGui::GetCursorPosX() + 10.0f) ImGui::SameLine(targetX);
    else ImGui::SameLine();
    ImGui::TextColored(accent, "%s", actual);

    // ---------- current alcohol: [input] [checkbox] ----------
    // checked == keep forcing; uncheck == stop forcing but the already-written value stays
    // (check then uncheck is the one-shot "apply" gesture).
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("当前");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(112.0f);
    if (ImGui::InputInt("##curTarget", &g_ui[side].curField, 0, 0)) {
        g_ui[side].curField = ClampTypedInt(g_ui[side].curField, 0, kMaxFieldLimit);
    }
    g_ui[side].curEditing = ImGui::IsItemActive();
    ImGui::SameLine();
    if (ImGui::Checkbox("##holdCurrent", &g_ui[side].lockCurrent)) {
        if (g_ui[side].lockCurrent) {
            g_ui[side].curField = ClampTypedInt(g_ui[side].curField, 0, kMaxFieldLimit);
            SetCurrent(addr, g_ui[side].curField);
            Log("UI current HOLD ON %s target=%d", player ? "YOU" : "FEMME", g_ui[side].curField);
        } else {
            Log("UI current RELEASE=APPLY %s value=%d", player ? "YOU" : "FEMME", g_ui[side].curField);
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("勾选：立刻写入并持续锁定当前酒精\n取消：停止锁定（已写入的值保留）");
    }

    // ---------- max alcohol: [input] [checkbox] ----------
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("上限");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(112.0f);
    if (ImGui::InputInt("##maxTarget", &g_ui[side].maxField, 0, 0)) {
        g_ui[side].maxField = ClampTypedInt(g_ui[side].maxField, 1, kMaxFieldLimit);
    }
    g_ui[side].maxEditing = ImGui::IsItemActive();
    ImGui::SameLine();
    if (ImGui::Checkbox("##holdMax", &g_ui[side].forceMax)) {
        if (g_ui[side].forceMax) {
            g_ui[side].maxField = ClampTypedInt(g_ui[side].maxField, 1, kMaxFieldLimit);
            SetMax(addr, g_ui[side].maxField);
            Log("UI max HOLD ON %s target=%d", player ? "YOU" : "FEMME", g_ui[side].maxField);
        } else {
            Log("UI max RELEASE=APPLY %s value=%d", player ? "YOU" : "FEMME", g_ui[side].maxField);
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("勾选：立刻写入并持续强制此上限\n取消：停止强制（已写入的值保留）");
    }
    ImGui::PopID();
}

// ============================================================================
// Lua 5.5.1 scripting runtime (v0.28.0: before_drink/drink_before runs in the hook cave before the write)
// ============================================================================
lua_State* g_lua = nullptr;          // dedicated persistent console state
bool g_luaInitTried = false;
bool g_luaReady = false;             // script manager initialized (does not mean any script runs)
// v0.28.0: the write-before hook runs Lua callbacks on the game thread while all
// other Lua entry points run on the render (Present) thread. Every entry point that
// touches a lua_State / Lua-owned table takes this recursive mutex. The hook uses
// try_lock_for() so a busy render thread can never deadlock the game thread.
std::recursive_timed_mutex g_luaApiMutex;
// True only while a before_drink/drink_before callback is executing on the game
// thread: such a callback has no ImGui frame, so ui.* is rejected there.
thread_local bool t_luaBeforeDrinkCallback = false;
struct LuaScriptInfo {
    std::string name;
    std::string path;
    bool autoRun = false;            // persisted in [scripts] of config.ini; default false
    lua_State* state = nullptr;      // non-null only while this script is running
    bool running = false;
    bool ok = false;                 // last execution succeeded
    std::string error;
};
std::vector<LuaScriptInfo> g_luaScripts;
struct LuaDrawCallback {
    lua_State* state = nullptr;
    int ref = 0;
};
std::vector<LuaDrawCallback> g_luaDrawCallbacks;
struct LuaTimer {
    uint64_t id = 0;
    lua_State* state = nullptr;
    int ref = 0;
    uint64_t nextMs = 0;
    uint32_t intervalMs = 0;
    bool repeat = false;
};
std::vector<LuaTimer> g_luaTimers;
uint64_t g_luaNextTimerId = 1;
struct LuaEventCallback {
    lua_State* state = nullptr;
    int ref = 0;
    std::string event;
};
struct LuaKeyBinding {
    lua_State* state = nullptr;
    int ref = 0;
    int vk = 0;
    bool wasDown = false;
};
std::vector<LuaEventCallback> g_luaEventCallbacks;
std::vector<LuaKeyBinding> g_luaKeyBindings;
bool g_luaPrevCupsReady = false;
bool g_luaHandSigValid = false;
uint64_t g_luaHandSig = 0;
bool g_luaProgressSigValid = false;
uint64_t g_luaProgressSig = 0;
RoundStateView g_luaRoundPrev;
bool g_luaRoundPrevValid = false;
bool g_luaPrevMousePosValid = false;
int g_luaPrevMouseX = 0;
int g_luaPrevMouseY = 0;
std::atomic<int> g_luaPendingWheelDelta{0};
struct LuaPendingKeyUp { uint64_t dueMs = 0; int vk = 0; };
struct LuaPendingMouseUp { uint64_t dueMs = 0; int button = 0; };
std::vector<LuaPendingKeyUp> g_luaPendingKeyUps;
std::vector<LuaPendingMouseUp> g_luaPendingMouseUps;
std::string g_luaConsoleOutput;
char g_luaConsoleInput[2048]{};
std::string g_luaScriptDirUtf8;
std::string g_luaStatusText = "Lua 未初始化";
int g_luaNextWidgetId = 1;

std::string LuaWideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring LuaGetScriptDirWide() {
    // Scripts live beside the parameter file: one shared folder, e.g.
    // C:\Users\Public\PGSTMod\config.ini + C:\Users\Public\PGSTMod\*.lua
    const std::wstring cfg = ConfigPathUtf8ToWide(g_configPath);
    if (!cfg.empty()) {
        const size_t slash = cfg.find_last_of(L"\\/");
        if (slash != std::wstring::npos) return cfg.substr(0, slash);
    }
    return L"C:\\Users\\Public\\PGSTMod";
}

void LuaAppendOutput(const std::string& text) {
    g_luaConsoleOutput += text;
    if (g_luaConsoleOutput.size() > 20000) {
        g_luaConsoleOutput.erase(0, g_luaConsoleOutput.size() - 16000);
    }
}

void LuaLogError(const std::string& text) {
    LuaAppendOutput("[Lua error] " + text + "\n");
    Log("LUA: error: %s", text.c_str());
}

int Lua_print(lua_State* L) {
    const int n = lua_gettop(L);
    std::string line;
    for (int i = 1; i <= n; ++i) {
        size_t len = 0;
        const char* s = luaL_tolstring(L, i, &len);
        if (i > 1) line.push_back('\t');
        if (s) line.append(s, len);
        lua_pop(L, 1);
    }
    LuaAppendOutput(line + "\n");
    Log("LUA: %s", line.c_str());
    return 0;
}

// Execute a Lua chunk in protected mode. Results are appended to the script console.
bool LuaRunChunk(lua_State* L, const std::string& source, const std::string& chunkName, std::string& error, bool captureResults) {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (!L) { error = "Lua state is not initialized"; return false; }
    const int base = lua_gettop(L);
    std::string chunk = (!chunkName.empty() && (chunkName[0] == '@' || chunkName[0] == '='))
        ? chunkName : ("@" + chunkName);
    int status = luaL_loadbufferx(L, source.data(), source.size(), chunk.c_str(), "t");
    if (status == LUA_OK) status = lua_pcall(L, 0, LUA_MULTRET, 0);
    if (status != LUA_OK) {
        size_t len = 0;
        const char* msg = lua_tolstring(L, -1, &len);
        error.assign(msg ? msg : "(unknown Lua error)", len);
        lua_settop(L, base);
        return false;
    }
    const int results = lua_gettop(L) - base;
    if (captureResults && results > 0) {
        for (int i = 1; i <= results; ++i) {
            size_t len = 0;
            const char* s = luaL_tolstring(L, base + i, &len);
            if (s) LuaAppendOutput(std::string(s, len));
            if (i < results) LuaAppendOutput("\t");
            lua_pop(L, 1);
        }
        LuaAppendOutput("\n");
    }
    lua_settop(L, base);
    return true;
}

void LuaExecuteConsole() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    std::string src = TrimConfigText(g_luaConsoleInput);
    if (src.empty()) return;
    g_luaConsoleInput[0] = '\0';
    if (!g_luaReady || !g_lua) { LuaAppendOutput("[Lua] runtime not ready\n"); return; }
    LuaAppendOutput("> " + src + "\n");
    std::string error;
    if (!LuaRunChunk(g_lua, src, "=console", error, true)) LuaLogError(error);
}

// ---------- mem.* ----------
bool LuaRawWrite(uintptr_t addr, const void* data, size_t size) {
    if (addr == 0 || size == 0 || size > 32u * 1024u * 1024u) return false;
    DWORD oldProtect = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), size, PAGE_READWRITE, &oldProtect)) return false;
    memcpy(reinterpret_cast<void*>(addr), data, size);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), size);
    bool match = true;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(addr);
    const uint8_t* q = reinterpret_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) { if (p[i] != q[i]) { match = false; break; } }
    VirtualProtect(reinterpret_cast<void*>(addr), size, oldProtect, &oldProtect);
    return match;
}

int LuaMemRead(lua_State* L) {
    const uintptr_t addr = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const char* type = luaL_optstring(L, 2, "u32");
    auto pushUnsigned = [&](uint64_t v, bool ok) { if (!ok) lua_pushnil(L); else lua_pushinteger(L, static_cast<lua_Integer>(v)); return 1; };
    auto pushSigned = [&](int64_t v, bool ok) { if (!ok) lua_pushnil(L); else lua_pushinteger(L, static_cast<lua_Integer>(v)); return 1; };
    if (!strcmp(type, "u8") || !strcmp(type, "bool")) { uint8_t v = 0; const bool ok = ReadValue(addr, v); if (!strcmp(type, "bool")) { if (!ok) lua_pushnil(L); else lua_pushboolean(L, v != 0); return 1; } return pushUnsigned(v, ok); }
    if (!strcmp(type, "i8")) { int8_t v = 0; return pushSigned(v, ReadValue(addr, v)); }
    if (!strcmp(type, "u16")) { uint16_t v = 0; return pushUnsigned(v, ReadValue(addr, v)); }
    if (!strcmp(type, "i16")) { int16_t v = 0; return pushSigned(v, ReadValue(addr, v)); }
    if (!strcmp(type, "u32")) { uint32_t v = 0; return pushUnsigned(v, ReadValue(addr, v)); }
    if (!strcmp(type, "i32")) { int32_t v = 0; return pushSigned(v, ReadValue(addr, v)); }
    if (!strcmp(type, "u64") || !strcmp(type, "ptr")) { uint64_t v = 0; return pushUnsigned(v, ReadValue(addr, v)); }
    if (!strcmp(type, "i64")) { int64_t v = 0; return pushSigned(v, ReadValue(addr, v)); }
    if (!strcmp(type, "f32")) { float v = 0; const bool ok = ReadValue(addr, v); if (!ok) lua_pushnil(L); else lua_pushnumber(L, v); return 1; }
    if (!strcmp(type, "f64")) { double v = 0; const bool ok = ReadValue(addr, v); if (!ok) lua_pushnil(L); else lua_pushnumber(L, v); return 1; }
    return luaL_error(L, "mem.read: unknown type '%s'", type);
}

int LuaMemWrite(lua_State* L) {
    const uintptr_t addr = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const char* type = luaL_optstring(L, 2, "u32");
    bool ok = false;
    if (!strcmp(type, "u8") || !strcmp(type, "bool")) { const uint8_t v = static_cast<uint8_t>(!strcmp(type, "bool") ? lua_toboolean(L, 3) : luaL_checkinteger(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "i8")) { const int8_t v = static_cast<int8_t>(luaL_checkinteger(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "u16")) { const uint16_t v = static_cast<uint16_t>(luaL_checkinteger(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "i16")) { const int16_t v = static_cast<int16_t>(luaL_checkinteger(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "u32")) { const uint32_t v = static_cast<uint32_t>(luaL_checkinteger(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "i32")) { const int32_t v = static_cast<int32_t>(luaL_checkinteger(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "u64") || !strcmp(type, "ptr")) { const uint64_t v = static_cast<uint64_t>(luaL_checkinteger(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "i64")) { const int64_t v = static_cast<int64_t>(luaL_checkinteger(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "f32")) { const float v = static_cast<float>(luaL_checknumber(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else if (!strcmp(type, "f64")) { const double v = static_cast<double>(luaL_checknumber(L, 3)); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    else return luaL_error(L, "mem.write: unknown type '%s'", type);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaMemReadBytes(lua_State* L) {
    const uintptr_t addr = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    lua_Integer len = luaL_checkinteger(L, 2);
    if (len < 0 || len > 1024 * 1024) return luaL_error(L, "mem.read_bytes: len out of range");
    std::string out(static_cast<size_t>(len), '\0');
    if (len > 0 && !SafeRead(addr, &out[0], static_cast<size_t>(len))) lua_pushnil(L);
    else lua_pushlstring(L, out.data(), out.size());
    return 1;
}

int LuaMemWriteBytes(lua_State* L) {
    const uintptr_t addr = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    size_t len = 0;
    const char* data = luaL_checklstring(L, 2, &len);
    lua_pushboolean(L, LuaRawWrite(addr, data, len) ? 1 : 0);
    return 1;
}

int LuaMemReadCStr(lua_State* L) {
    const uintptr_t addr = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const int maxLen = static_cast<int>(std::min<lua_Integer>(luaL_optinteger(L, 2, 256), 4096));
    std::string out;
    for (int i = 0; i < maxLen; ++i) {
        char c = 0;
        if (!ReadValue(addr + static_cast<uintptr_t>(i), c)) { if (i == 0) { lua_pushnil(L); return 1; } break; }
        if (c == '\0') break;
        out.push_back(c);
    }
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

int LuaMemReadWStr(lua_State* L) {
    const uintptr_t addr = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const int maxChars = static_cast<int>(std::min<lua_Integer>(luaL_optinteger(L, 2, 256), 4096));
    std::wstring out;
    for (int i = 0; i < maxChars; ++i) {
        wchar_t c = 0;
        if (!ReadValue(addr + static_cast<uintptr_t>(i) * sizeof(wchar_t), c)) { if (i == 0) { lua_pushnil(L); return 1; } break; }
        if (c == L'\0') break;
        out.push_back(c);
    }
    const std::string utf8 = LuaWideToUtf8(out);
    lua_pushlstring(L, utf8.data(), utf8.size());
    return 1;
}

int LuaMemChain(lua_State* L) {
    const int n = lua_gettop(L);
    if (n < 2) return luaL_error(L, "mem.chain(address, offset...) needs at least one offset");
    uintptr_t p = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    for (int i = 2; i <= n; ++i) {
        uintptr_t ptr = 0;
        if (!ReadValue(p, ptr)) { lua_pushnil(L); return 1; }
        p = static_cast<uintptr_t>(static_cast<intptr_t>(ptr) + static_cast<intptr_t>(luaL_checkinteger(L, i)));
    }
    lua_pushinteger(L, static_cast<lua_Integer>(p));
    return 1;
}

int LuaMemAlloc(lua_State* L) {
    const lua_Integer size = luaL_checkinteger(L, 1);
    if (size <= 0 || size > 64 * 1024 * 1024) return luaL_error(L, "mem.alloc: bad size");
    void* p = VirtualAlloc(nullptr, static_cast<SIZE_T>(size), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) lua_pushnil(L); else lua_pushinteger(L, static_cast<lua_Integer>(reinterpret_cast<uintptr_t>(p)));
    return 1;
}

int LuaMemFree(lua_State* L) {
    const uintptr_t p = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    lua_pushboolean(L, p != 0 && VirtualFree(reinterpret_cast<void*>(p), 0, MEM_RELEASE) ? 1 : 0);
    return 1;
}

int LuaMemModuleBase(lua_State* L) { lua_pushinteger(L, static_cast<lua_Integer>(g_moduleBase)); return 1; }
int LuaMemSelfBase(lua_State* L) { lua_pushinteger(L, static_cast<lua_Integer>(reinterpret_cast<uintptr_t>(g_self))); return 1; }
int LuaMemPid(lua_State* L) { lua_pushinteger(L, static_cast<lua_Integer>(GetCurrentProcessId())); return 1; }

bool LuaParsePattern(const char* pattern, std::vector<int>& out) {
    out.clear();
    std::string s(pattern ? pattern : "");
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t') ++j;
        const std::string token = s.substr(i, j - i);
        i = j;
        if (token == "?" || token == "??" || token == "**" || token == "*") { out.push_back(-1); continue; }
        if (token.size() != 2) return false;
        int v = 0;
        for (char c : token) {
            v <<= 4;
            if (c >= '0' && c <= '9') v += c - '0';
            else if (c >= 'a' && c <= 'f') v += c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v += c - 'A' + 10;
            else return false;
        }
        out.push_back(v);
    }
    return !out.empty();
}

int LuaMemScan(lua_State* L) {
    const char* pattern = luaL_checkstring(L, 1);
    const int limit = static_cast<int>(std::min<lua_Integer>(luaL_optinteger(L, 2, 16), 256));
    std::vector<int> pat;
    if (!LuaParsePattern(pattern, pat)) return luaL_error(L, "mem.scan: bad pattern (use '48 89 5C 24 ??')");
    lua_newtable(L);
    if (g_moduleBase == 0 || limit <= 0) return 1;
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_moduleBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 1;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(g_moduleBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 1;
    const uintptr_t end = g_moduleBase + nt->OptionalHeader.SizeOfImage;
    uintptr_t addr = g_moduleBase;
    int count = 0;
    while (addr < end && count < limit) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
        const uintptr_t rb = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const size_t rs = mbi.RegionSize;
        const uintptr_t next = rb + rs;
        if (next <= addr) break;
        if (mbi.State == MEM_COMMIT && IsReadableProtection(mbi.Protect) && rs >= pat.size()) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(rb);
            for (size_t off = 0; off + pat.size() <= rs && count < limit; ++off) {
                bool match = true;
                for (size_t k = 0; k < pat.size(); ++k) {
                    if (pat[k] >= 0 && p[off + k] != static_cast<uint8_t>(pat[k])) { match = false; break; }
                }
                if (match) { lua_pushinteger(L, static_cast<lua_Integer>(rb + off)); lua_rawseti(L, -2, ++count); }
            }
        }
        addr = next;
    }
    return 1;
}

// ---------- v0.31.0: CE-style value scanning (first scan / repeated next scan) ----------
enum LuaMemScanKind { LMS_I8 = 0, LMS_U8, LMS_I16, LMS_U16, LMS_I32, LMS_U32, LMS_I64, LMS_U64, LMS_F32, LMS_F64 };
struct LuaMemScanSpec { int kind = LMS_I32; int size = 4; };
struct LuaMemScanEntry { uintptr_t addr = 0; int64_t i = 0; double d = 0.0; };
LuaMemScanSpec g_luaMemScanSpec;
std::vector<LuaMemScanEntry> g_luaMemScanEntries;
bool g_luaMemScanTruncated = false;

bool LuaMemScanParseType(const char* type, LuaMemScanSpec& out) {
    struct Entry { const char* name; int kind; int size; };
    static const Entry table[] = {
        {"i8", LMS_I8, 1}, {"u8", LMS_U8, 1}, {"byte", LMS_U8, 1},
        {"i16", LMS_I16, 2}, {"u16", LMS_U16, 2}, {"short", LMS_I16, 2},
        {"i32", LMS_I32, 4}, {"u32", LMS_U32, 4}, {"int", LMS_I32, 4}, {"dword", LMS_U32, 4},
        {"i64", LMS_I64, 8}, {"u64", LMS_U64, 8}, {"qword", LMS_U64, 8}, {"ptr", LMS_U64, 8},
        {"f32", LMS_F32, 4}, {"float", LMS_F32, 4}, {"f64", LMS_F64, 8}, {"double", LMS_F64, 8},
        {nullptr, 0, 0}
    };
    for (const Entry* e = table; e->name; ++e) {
        if (_stricmp(type, e->name) == 0) { out.kind = e->kind; out.size = e->size; return true; }
    }
    return false;
}

bool LuaMemScanIsFloat(const LuaMemScanSpec& s) { return s.kind == LMS_F32 || s.kind == LMS_F64; }

bool LuaMemScanDecode(const uint8_t* p, const LuaMemScanSpec& s, LuaMemScanEntry& out) {
    if (!p) return false;
    switch (s.kind) {
        case LMS_I8: { int8_t v; memcpy(&v, p, 1); out.i = v; break; }
        case LMS_U8: { uint8_t v; memcpy(&v, p, 1); out.i = v; break; }
        case LMS_I16: { int16_t v; memcpy(&v, p, 2); out.i = v; break; }
        case LMS_U16: { uint16_t v; memcpy(&v, p, 2); out.i = v; break; }
        case LMS_I32: { int32_t v; memcpy(&v, p, 4); out.i = v; break; }
        case LMS_U32: { uint32_t v; memcpy(&v, p, 4); out.i = static_cast<int64_t>(v); break; }
        case LMS_I64: { int64_t v; memcpy(&v, p, 8); out.i = v; break; }
        case LMS_U64: { uint64_t v; memcpy(&v, p, 8); out.i = static_cast<int64_t>(v); break; }
        case LMS_F32: { float v; memcpy(&v, p, 4); out.d = v; break; }
        case LMS_F64: { double v; memcpy(&v, p, 8); out.d = v; break; }
        default: return false;
    }
    return true;
}

bool LuaMemScanReadAt(uintptr_t addr, const LuaMemScanSpec& s, LuaMemScanEntry& out) {
    uint8_t buf[8]{};
    if (!SafeRead(addr, buf, static_cast<size_t>(s.size))) return false;
    out.addr = addr;
    return LuaMemScanDecode(buf, s, out);
}

bool LuaMemScanWanted(lua_State* L, int index, const LuaMemScanSpec& s, LuaMemScanEntry& out) {
    out = LuaMemScanEntry{};
    if (LuaMemScanIsFloat(s)) out.d = luaL_checknumber(L, index);
    else out.i = static_cast<int64_t>(luaL_checkinteger(L, index));
    return true;
}

bool LuaMemScanEqual(const LuaMemScanEntry& a, const LuaMemScanEntry& b, const LuaMemScanSpec& s) {
    return LuaMemScanIsFloat(s) ? a.d == b.d : a.i == b.i;
}

int LuaMemFirstScan(lua_State* L) {
    const char* type = luaL_checkstring(L, 1);
    LuaMemScanSpec spec;
    if (!LuaMemScanParseType(type, spec)) return luaL_argerror(L, 1, "unknown scan type (i8/i16/i32/i64/u8/u16/u32/u64/f32/f64)");
    LuaMemScanEntry wanted;
    LuaMemScanWanted(L, 2, spec, wanted);
    uintptr_t minAddr = 0, maxAddr = 0;
    int align = spec.size;
    size_t limit = 500000;
    bool writableOnly = true;  // CE-like default: game values live in writable pages; much faster and fewer junk hits
    if (lua_istable(L, 3)) {
        auto num = [&](const char* key, double& out) {
            lua_getfield(L, 3, key);
            if (lua_isnumber(L, -1)) out = lua_tonumber(L, -1);
            lua_pop(L, 1);
        };
        double v = 0;
        num("min", v); if (v > 0) minAddr = static_cast<uintptr_t>(static_cast<unsigned long long>(v));
        v = 0; num("max", v); if (v > 0) maxAddr = static_cast<uintptr_t>(static_cast<unsigned long long>(v));
        v = 0; num("align", v); if (v > 0) align = static_cast<int>(v);
        v = 0; num("limit", v); if (v > 0) limit = static_cast<size_t>(v);
        lua_getfield(L, 3, "writable_only");
        if (!lua_isnil(L, -1)) writableOnly = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 3, "all");
        if (lua_toboolean(L, -1)) writableOnly = false;
        lua_pop(L, 1);
    }
    if (align < 1 || align > 8) return luaL_argerror(L, 3, "align must be 1..8");
    if (limit < 1) limit = 1;
    if (limit > 2000000) limit = 2000000;
    g_luaMemScanEntries.clear();
    g_luaMemScanSpec = spec;
    g_luaMemScanTruncated = false;
    g_luaMemScanEntries.reserve(std::min<size_t>(limit, 200000));
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    uintptr_t lo = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    uintptr_t hi = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
    if (minAddr != 0 && minAddr > lo) lo = minAddr;
    if (maxAddr != 0 && maxAddr < hi) hi = maxAddr;
    const ULONGLONG started = GetTickCount64();
    uintptr_t addr = lo;
    static constexpr size_t kChunk = 1u << 22;  // 4MB
    int scannedRegions = 0;
    while (addr < hi && g_luaMemScanEntries.size() < limit) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) break;
        const uintptr_t rb = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const size_t rs = mbi.RegionSize;
        const uintptr_t next = rb + rs;
        if (next <= addr) break;
        const DWORD writableMask = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (mbi.State == MEM_COMMIT && IsReadableProtection(mbi.Protect) && (mbi.Protect & PAGE_GUARD) == 0 &&
            (!writableOnly || (mbi.Protect & writableMask) != 0)) {
            uintptr_t a = std::max(rb, lo);
            const uintptr_t end = std::min(next, hi);
            if (end > a && end - a >= static_cast<uintptr_t>(spec.size)) {
                a = (a + align - 1) & ~static_cast<uintptr_t>(align - 1);
                ++scannedRegions;
                for (uintptr_t cur = a; cur + spec.size <= end && g_luaMemScanEntries.size() < limit; cur += kChunk) {
                    const size_t avail = static_cast<size_t>(end - cur);
                    const size_t take = std::min<size_t>(kChunk + spec.size - 1, avail);
                    std::vector<uint8_t> buf(take);
                    SIZE_T got = 0;
                    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(cur), buf.data(), take, &got) ||
                        got < spec.size) {
                        break;
                    }
                    const size_t usable = got;
                    const size_t lastOff = (usable >= static_cast<size_t>(spec.size))
                        ? usable - static_cast<size_t>(spec.size) : 0;
                    for (size_t off = 0; off <= lastOff && off < kChunk && g_luaMemScanEntries.size() < limit; off += static_cast<size_t>(align)) {
                        LuaMemScanEntry e;
                        if (!LuaMemScanDecode(buf.data() + off, spec, e)) continue;
                        if (LuaMemScanEqual(e, wanted, spec)) {
                            e.addr = cur + off;
                            g_luaMemScanEntries.push_back(e);
                        }
                    }
                }
            }
        }
        addr = next;
    }
    if (g_luaMemScanEntries.size() >= limit) g_luaMemScanTruncated = true;
    const ULONGLONG elapsed = GetTickCount64() - started;
    Log("MEMSCAN first type=%s align=%d found=%zu limit=%zu truncated=%d regions=%d time_ms=%llu writable_only=%d",
        type, align, g_luaMemScanEntries.size(), limit, g_luaMemScanTruncated ? 1 : 0,
        scannedRegions, static_cast<unsigned long long>(elapsed), writableOnly ? 1 : 0);
    lua_pushinteger(L, static_cast<lua_Integer>(g_luaMemScanEntries.size()));
    return 1;
}

int LuaMemNextScan(lua_State* L) {
    const char* op = luaL_checkstring(L, 1);
    if (g_luaMemScanEntries.empty()) { lua_pushinteger(L, 0); return 1; }
    const LuaMemScanSpec spec = g_luaMemScanSpec;
    LuaMemScanEntry wanted;
    const bool noValueOp = _stricmp(op, "changed") == 0 || _stricmp(op, "unchanged") == 0 ||
                           _stricmp(op, "increased") == 0 || _stricmp(op, "decreased") == 0;
    const bool needsValue = !noValueOp;
    if (needsValue) LuaMemScanWanted(L, 2, spec, wanted);
    LuaMemScanEntry wanted2{};
    const bool isRange = _stricmp(op, "range") == 0;
    if (isRange) LuaMemScanWanted(L, 3, spec, wanted2);
    size_t w = 0;
    for (size_t i = 0; i < g_luaMemScanEntries.size(); ++i) {
        LuaMemScanEntry cur;
        if (!LuaMemScanReadAt(g_luaMemScanEntries[i].addr, spec, cur)) continue;
        const LuaMemScanEntry& old = g_luaMemScanEntries[i];
        bool keep = false;
        const int cmp = LuaMemScanIsFloat(spec)
            ? (cur.d < old.d ? -1 : (cur.d > old.d ? 1 : 0))
            : (cur.i < old.i ? -1 : (cur.i > old.i ? 1 : 0));
        if (_stricmp(op, "exact") == 0) keep = LuaMemScanEqual(cur, wanted, spec);
        else if (_stricmp(op, "changed") == 0) keep = !LuaMemScanEqual(cur, old, spec);
        else if (_stricmp(op, "unchanged") == 0) keep = LuaMemScanEqual(cur, old, spec);
        else if (_stricmp(op, "increased") == 0) keep = cmp > 0;
        else if (_stricmp(op, "decreased") == 0) keep = cmp < 0;
        else if (_stricmp(op, "bigger") == 0 || _stricmp(op, "greater") == 0) {
            keep = LuaMemScanIsFloat(spec) ? cur.d > wanted.d : cur.i > wanted.i;
        } else if (_stricmp(op, "smaller") == 0 || _stricmp(op, "less") == 0) {
            keep = LuaMemScanIsFloat(spec) ? cur.d < wanted.d : cur.i < wanted.i;
        } else if (isRange) {
            keep = LuaMemScanIsFloat(spec) ? (cur.d >= wanted.d && cur.d <= wanted2.d)
                                            : (cur.i >= wanted.i && cur.i <= wanted2.i);
        } else {
            return luaL_error(L, "mem.next_scan: unknown op '%s'", op);
        }
        if (keep) { g_luaMemScanEntries[w] = cur; ++w; }
    }
    g_luaMemScanEntries.resize(w);
    Log("MEMSCAN next op=%s value=%lld found=%zu", op, needsValue ? static_cast<long long>(wanted.i) : 0LL, w);
    lua_pushinteger(L, static_cast<lua_Integer>(w));
    return 1;
}

int LuaMemScanCount(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(g_luaMemScanEntries.size()));
    return 1;
}

int LuaMemScanReset(lua_State* L) {
    (void)L;
    g_luaMemScanEntries.clear();
    g_luaMemScanTruncated = false;
    return 0;
}

int LuaMemScanResults(lua_State* L) {
    const size_t offset = static_cast<size_t>(std::max<lua_Integer>(0, luaL_optinteger(L, 1, 0)));
    const size_t limit = static_cast<size_t>(std::clamp<lua_Integer>(luaL_optinteger(L, 2, 100), 1, 10000));
    const bool isFloat = LuaMemScanIsFloat(g_luaMemScanSpec);
    lua_createtable(L, 0, static_cast<int>(std::min(limit, g_luaMemScanEntries.size() - std::min(offset, g_luaMemScanEntries.size()))));
    int count = 0;
    for (size_t i = offset; i < g_luaMemScanEntries.size() && count < static_cast<int>(limit); ++i) {
        const LuaMemScanEntry& e = g_luaMemScanEntries[i];
        lua_createtable(L, 0, 2);
        lua_pushinteger(L, static_cast<lua_Integer>(e.addr)); lua_setfield(L, -2, "address");
        if (isFloat) lua_pushnumber(L, e.d); else lua_pushinteger(L, static_cast<lua_Integer>(e.i));
        lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, ++count);
    }
    return 1;
}

int LuaMemScanTruncated(lua_State* L) {
    lua_pushboolean(L, g_luaMemScanTruncated ? 1 : 0);
    return 1;
}

// ---------- game.* high-level API ----------
int LuaSideFromArg(lua_State* L, int index) {
    if (lua_isinteger(L, index)) {
        const lua_Integer v = lua_tointeger(L, index);
        if (v == 0 || v == 1) return static_cast<int>(v);
    } else if (lua_isstring(L, index)) {
        const char* s = lua_tostring(L, index);
        if (!_stricmp(s, "you") || !_stricmp(s, "player") || !_stricmp(s, "self") || !_stricmp(s, "我方")) return 0;
        if (!_stricmp(s, "femme") || !_stricmp(s, "enemy") || !_stricmp(s, "other") || !_stricmp(s, "对方")) return 1;
    }
    return luaL_argerror(L, index, "side must be 'you'/'femme' (or 0/1)");
}

void LuaPushSideStatus(lua_State* L, int side) {
    const uintptr_t addr = ActiveAddrForSide(side);
    StatusView s;
    if (addr == 0 || !LoadStatus(addr, s)) { lua_pushnil(L); return; }
    lua_createtable(L, 0, 8);
    lua_pushinteger(L, s.current); lua_setfield(L, -2, "current");
    lua_pushinteger(L, s.previous); lua_setfield(L, -2, "previous");
    lua_pushinteger(L, s.max); lua_setfield(L, -2, "max");
    lua_pushinteger(L, s.busted); lua_setfield(L, -2, "busted");
    lua_pushnumber(L, s.pct); lua_setfield(L, -2, "pct");
    lua_pushinteger(L, static_cast<lua_Integer>(addr)); lua_setfield(L, -2, "address");
    lua_pushboolean(L, s.busted != 0); lua_setfield(L, -2, "is_busted");
}

int LuaGameSide(lua_State* L) { const int side = LuaSideFromArg(L, 1); LuaPushSideStatus(L, side); return 1; }
int LuaGameYou(lua_State* L) { LuaPushSideStatus(L, 0); return 1; }
int LuaGameFemme(lua_State* L) { LuaPushSideStatus(L, 1); return 1; }

int LuaGameSetCurrent(lua_State* L) {
    const int side = LuaSideFromArg(L, 1);
    const int value = static_cast<int>(luaL_checkinteger(L, 2));
    const uintptr_t addr = ActiveAddrForSide(side);
    const bool ok = SetCurrent(addr, ClampTypedInt(value, 0, kMaxFieldLimit));
    if (ok) { g_ui[side].curField = ClampTypedInt(value, 0, kMaxFieldLimit); g_ui[side].fieldsFor = addr; g_ui[side].fieldsInit = true; }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaGameSetMax(lua_State* L) {
    const int side = LuaSideFromArg(L, 1);
    const int value = static_cast<int>(luaL_checkinteger(L, 2));
    const uintptr_t addr = ActiveAddrForSide(side);
    const bool ok = SetMax(addr, ClampTypedInt(value, 1, kMaxFieldLimit));
    if (ok) { g_ui[side].maxField = ClampTypedInt(value, 1, kMaxFieldLimit); g_ui[side].fieldsFor = addr; g_ui[side].fieldsInit = true; }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaGameLockCurrent(lua_State* L) {
    const int side = LuaSideFromArg(L, 1);
    if (lua_isnoneornil(L, 2)) { g_ui[side].lockCurrent = false; lua_pushboolean(L, 1); return 1; }
    const int value = static_cast<int>(luaL_checkinteger(L, 2));
    const uintptr_t addr = ActiveAddrForSide(side);
    const bool ok = SetCurrent(addr, value);
    if (ok) {
        g_ui[side].curField = ClampTypedInt(value, 0, kMaxFieldLimit);
        g_ui[side].fieldsFor = addr; g_ui[side].fieldsInit = true; g_ui[side].lockCurrent = true;
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaGameLockMax(lua_State* L) {
    const int side = LuaSideFromArg(L, 1);
    if (lua_isnoneornil(L, 2)) { g_ui[side].forceMax = false; lua_pushboolean(L, 1); return 1; }
    const int value = static_cast<int>(luaL_checkinteger(L, 2));
    const uintptr_t addr = ActiveAddrForSide(side);
    const bool ok = SetMax(addr, value);
    if (ok) {
        g_ui[side].maxField = ClampTypedInt(value, 1, kMaxFieldLimit);
        g_ui[side].fieldsFor = addr; g_ui[side].fieldsInit = true; g_ui[side].forceMax = true;
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

const char* const kLuaProgressKeys[kProgressFieldCount] = {
    "level", "xp", "alcohol_max", "initial_hand", "hand_limit", "lp", "coins"
};

int LuaFindProgressIndex(const char* key) {
    if (!key) return -1;
    for (int i = 0; i < kProgressFieldCount; ++i) if (!strcmp(key, kLuaProgressKeys[i])) return i;
    return -1;
}

int LuaGameProgress(lua_State* L) {
    if (g_progressAddr.load() == 0) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, kProgressFieldCount);
    for (int i = 0; i < kProgressFieldCount; ++i) {
        int value = 0;
        if (ReadProgressField(i, value)) {
            lua_pushinteger(L, value);
            lua_setfield(L, -2, kLuaProgressKeys[i]);
        }
    }
    return 1;
}

int LuaGameState(lua_State* L) {
    RoundStateView s;
    if (!ReadRoundState(s)) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 9);
    lua_pushinteger(L, s.phase); lua_setfield(L, -2, "phase");
    lua_pushinteger(L, s.turn); lua_setfield(L, -2, "turn");
    lua_pushboolean(L, s.inGame ? 1 : 0); lua_setfield(L, -2, "in_game");
    lua_pushboolean(L, s.firstCheerDone ? 1 : 0); lua_setfield(L, -2, "first_cheer_done");
    lua_pushboolean(L, s.eventScene ? 1 : 0); lua_setfield(L, -2, "event_scene");
    lua_pushinteger(L, s.famRuleGauge); lua_setfield(L, -2, "fam_rule_gauge");
    lua_pushinteger(L, static_cast<lua_Integer>(g_mainGameAddr.load())); lua_setfield(L, -2, "subsystem");
    return 1;
}

int LuaGameSetProgress(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    const int idx = LuaFindProgressIndex(key);
    if (idx < 0) return luaL_error(L, "game.set_progress: unknown key '%s'", key);
    const int value = static_cast<int>(luaL_checkinteger(L, 2));
    const bool ok = WriteProgressField(idx, value);
    if (ok) g_progressUi[idx].value = ClampTypedInt(value, kProgressFieldDefs[idx].minValue, kProgressFieldDefs[idx].maxValue);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaGameGlasses(lua_State* L) {
    const std::vector<GlassInfo> cups = SnapshotGlasses();
    lua_createtable(L, static_cast<int>(cups.size()), 0);
    for (size_t i = 0; i < cups.size(); ++i) {
        const GlassInfo& g = cups[i];
        lua_createtable(L, 0, 12);
        lua_pushinteger(L, static_cast<lua_Integer>(i + 1)); lua_setfield(L, -2, "slot");
        lua_pushinteger(L, g.alcohol); lua_setfield(L, -2, "alcohol");
        lua_pushinteger(L, g.finalAlcohol); lua_setfield(L, -2, "final_alcohol");
        lua_pushinteger(L, g.resultAlcohol); lua_setfield(L, -2, "result_alcohol");
        lua_pushinteger(L, static_cast<lua_Integer>(g.glass)); lua_setfield(L, -2, "glass");
        lua_pushinteger(L, static_cast<lua_Integer>(g.drinkData)); lua_setfield(L, -2, "drink_data");
        lua_pushboolean(L, g.isOpenedToPlayer); lua_setfield(L, -2, "opened");
        lua_pushboolean(L, g.isKnownToPlayer); lua_setfield(L, -2, "known");
        lua_pushboolean(L, g.isFocused); lua_setfield(L, -2, "focused");
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int LuaGameSetCup(lua_State* L) {
    const int slot = static_cast<int>(luaL_checkinteger(L, 1));
    const int value = static_cast<int>(luaL_checkinteger(L, 2));
    if (slot < 1 || slot > 3) return luaL_argerror(L, 1, "slot must be 1..3");
    const bool ok = WriteCupAlcohol(slot - 1, value);
    if (ok) g_cupUi.field[slot - 1] = ClampTypedInt(value, 0, kCupFieldLimit);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaGameReveal(lua_State* L) {
    g_forceInspect = lua_toboolean(L, 1) != 0;
    lua_pushboolean(L, g_forceInspect ? 1 : 0);
    return 1;
}

bool LuaFindSkillOption(int id, SkillAssetOption& out) {
    std::lock_guard<std::mutex> lock(g_skillCatalogMutex);
    for (const SkillAssetOption& option : g_skillCatalog) if (option.id == id) { out = option; return true; }
    return false;
}

int LuaCountCurrentHand() {
    const uintptr_t pp = g_progressAddr.load();
    if (pp == 0) return 0;
    int n = 0;
    return ReadValue(pp + kProgressCurrentSkillItems + 8, n) ? n : 0;
}

int LuaClearHand() {
    int removed = 0;
    for (int guard = 0; guard < 64; ++guard) {
        const int n = LuaCountCurrentHand();
        if (n <= 0) break;
        if (!RemoveCurrentHandSlot(0)) break;
        ++removed;
    }
    return removed;
}

int LuaGameHand(lua_State* L) {
    std::vector<uintptr_t> items;
    int n = 0, cap = 0;
    if (!ReadCurrentHand(items, n, cap)) { lua_pushnil(L); return 1; }
    lua_createtable(L, n, 0);
    for (int i = 0; i < n; ++i) {
        const int id = ReadSkillId(items[i]);
        lua_createtable(L, 0, 4);
        lua_pushinteger(L, i + 1); lua_setfield(L, -2, "slot");
        lua_pushinteger(L, id); lua_setfield(L, -2, "id");
        lua_pushinteger(L, static_cast<lua_Integer>(items[i])); lua_setfield(L, -2, "asset");
        if (id > 0) {
            const std::string name = GetSkillDisplayNameZh(id, items[i]);
            lua_pushlstring(L, name.data(), name.size()); lua_setfield(L, -2, "name");
        }
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int LuaGameHandAdd(lua_State* L) {
    const int id = static_cast<int>(luaL_checkinteger(L, 1));
    SkillAssetOption option;
    if (!LuaFindSkillOption(id, option)) return luaL_error(L, "game.hand_add: unknown skill id %d", id);
    lua_pushboolean(L, AddCurrentHandCard(option) ? 1 : 0);
    return 1;
}

int LuaGameHandRemove(lua_State* L) {
    const int slot1 = static_cast<int>(luaL_checkinteger(L, 1));
    if (slot1 < 1) return luaL_argerror(L, 1, "slot must be 1-based");
    lua_pushboolean(L, RemoveCurrentHandSlot(slot1 - 1) ? 1 : 0);
    return 1;
}

int LuaGameHandReplace(lua_State* L) {
    const int slot1 = static_cast<int>(luaL_checkinteger(L, 1));
    const int id = static_cast<int>(luaL_checkinteger(L, 2));
    if (slot1 < 1) return luaL_argerror(L, 1, "slot must be 1-based");
    SkillAssetOption option;
    if (!LuaFindSkillOption(id, option)) return luaL_error(L, "game.hand_replace: unknown skill id %d", id);
    lua_pushboolean(L, ReplaceCurrentHandSlot(slot1 - 1, option) ? 1 : 0);
    return 1;
}

int LuaGameHandClear(lua_State* L) { lua_pushinteger(L, LuaClearHand()); return 1; }

int LuaGameHandSet(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, 1));
    if (n < 0 || n > 64) return luaL_error(L, "game.hand_set: table too large");
    std::vector<SkillAssetOption> options;
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        const int id = static_cast<int>(luaL_checkinteger(L, -1));
        lua_pop(L, 1);
        SkillAssetOption option;
        if (!LuaFindSkillOption(id, option)) return luaL_error(L, "game.hand_set: unknown skill id %d", id);
        options.push_back(option);
    }
    LuaClearHand();
    int added = 0;
    for (const SkillAssetOption& option : options) if (AddCurrentHandCard(option)) ++added;
    lua_pushinteger(L, added);
    return 1;
}

int LuaGameSkills(lua_State* L) {
    std::vector<SkillAssetOption> catalog;
    { std::lock_guard<std::mutex> lock(g_skillCatalogMutex); catalog = g_skillCatalog; }
    lua_createtable(L, static_cast<int>(catalog.size()), 0);
    int index = 0;
    for (const SkillAssetOption& option : catalog) {
        const bool unlocked = IsSkillUnlockedById(option.id);
        const int rawRank = ReadSkillRankById(option.id);
        int state = unlocked ? rawRank + 1 : 0;
        if (state < 1) state = 1;
        if (state > 4) state = 4;
        lua_createtable(L, 0, 7);
        lua_pushinteger(L, option.id); lua_setfield(L, -2, "id");
        const std::string name = GetSkillDisplayNameZh(option.id, option.asset);
        lua_pushlstring(L, name.data(), name.size()); lua_setfield(L, -2, "name");
        lua_pushboolean(L, unlocked ? 1 : 0); lua_setfield(L, -2, "unlocked");
        lua_pushinteger(L, rawRank); lua_setfield(L, -2, "rank");
        lua_pushinteger(L, state); lua_setfield(L, -2, "state");
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

int LuaGameSetSkillState(lua_State* L) {
    const int id = static_cast<int>(luaL_checkinteger(L, 1));
    const int state = ClampTypedInt(static_cast<int>(luaL_checkinteger(L, 2)), 0, 4);
    lua_pushboolean(L, SetSkillStateById(id, state) ? 1 : 0);
    return 1;
}

int LuaGameSetAllMax(lua_State* L) { (void)L; SetAllSkillsMax(); lua_pushboolean(L, 1); return 1; }

int LuaGameRefresh(lua_State* L) { (void)L; RefreshHandUI(); return 0; }

// ---------- ui.* (real ImGui widgets, drawn in the same context as PGST Mod) ----------
int LuaUINextId() { return g_luaNextWidgetId++; }

int LuaUIWindow(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    const char* title = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    const bool hasOpts = lua_istable(L, 4) != 0;
    float x = 520.0f, y = 120.0f, w = 340.0f, h = 0.0f;
    bool hasX = false, hasY = false;
    bool lockPosition = false;
    ImGuiWindowFlags flags = ImGuiWindowFlags_None;
    if (hasOpts) {
        auto numField = [&](const char* key, float& out, bool& has) {
            lua_getfield(L, 4, key);
            if (lua_isnumber(L, -1)) { out = static_cast<float>(lua_tonumber(L, -1)); has = true; }
            lua_pop(L, 1);
        };
        bool dummy = false;
        numField("x", x, hasX); numField("y", y, hasY);
        numField("w", w, dummy); numField("h", h, dummy);
        auto flagField = [&](const char* key, ImGuiWindowFlags f) {
            lua_getfield(L, 4, key);
            const bool on = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (on) flags |= f;
        };
        flagField("no_titlebar", ImGuiWindowFlags_NoTitleBar);
        flagField("no_resize", ImGuiWindowFlags_NoResize);
        flagField("no_move", ImGuiWindowFlags_NoMove);
        flagField("no_collapse", ImGuiWindowFlags_NoCollapse);
        flagField("auto_resize", ImGuiWindowFlags_AlwaysAutoResize);
        flagField("no_background", ImGuiWindowFlags_NoBackground);
        flagField("no_inputs", ImGuiWindowFlags_NoInputs);
        flagField("menu_bar", ImGuiWindowFlags_MenuBar);
        lua_getfield(L, 4, "lock_pos");
        if (!lua_isnil(L, -1)) lockPosition = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    }
    if (hasX && hasY) ImGui::SetNextWindowPos(ImVec2(x, y), lockPosition ? ImGuiCond_Always : ImGuiCond_FirstUseEver);
    if (!(flags & ImGuiWindowFlags_AlwaysAutoResize) && w > 0.0f && h > 0.0f) {
        ImGui::SetNextWindowSize(ImVec2(w, h), lockPosition ? ImGuiCond_Always : ImGuiCond_FirstUseEver);
    }
    // ImGui treats text before the first "###" as the visible title and the rest as a
    // stable ID. The old ordering accidentally displayed only "PGSTLua".
    const std::string fullTitle = std::string(title) + "###pgst_lua_" + id;
    const int prevId = g_luaNextWidgetId;
    g_luaNextWidgetId = 1;
    const bool visible = ImGui::Begin(fullTitle.c_str(), nullptr, flags);
    if (visible) {
        lua_pushvalue(L, 3);
        const int rc = lua_pcall(L, 0, 0, 0);
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError(std::string("ui.window(") + id + "): " + std::string(msg ? msg : "?", len));
        }
    }
    ImGui::End();
    g_luaNextWidgetId = prevId;
    lua_settop(L, 0);
    return 0;
}

int LuaUIText(lua_State* L) {
    const char* s = luaL_checkstring(L, 1);
    ImGui::PushID(LuaUINextId());
    ImGui::TextUnformatted(s);
    ImGui::PopID();
    return 0;
}

int LuaUIColorText(lua_State* L) {
    const float r = static_cast<float>(luaL_checknumber(L, 1));
    const float g = static_cast<float>(luaL_checknumber(L, 2));
    const float b = static_cast<float>(luaL_checknumber(L, 3));
    const float a = static_cast<float>(luaL_optnumber(L, 4, 1.0));
    const char* s = luaL_checkstring(L, 5);
    ImGui::PushID(LuaUINextId());
    ImGui::TextColored(ImVec4(r, g, b, a), "%s", s);
    ImGui::PopID();
    return 0;
}

int LuaUIButton(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    const float width = static_cast<float>(luaL_optnumber(L, 2, 0.0));
    ImGui::PushID(LuaUINextId());
    const bool clicked = ImGui::Button(label, width > 0.0f ? ImVec2(width, 0.0f) : ImVec2(0.0f, 0.0f));
    ImGui::PopID();
    lua_pushboolean(L, clicked ? 1 : 0);
    return 1;
}

int LuaUICheckbox(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    bool value = lua_toboolean(L, 2) != 0;
    ImGui::PushID(LuaUINextId());
    ImGui::Checkbox(label, &value);
    ImGui::PopID();
    lua_pushboolean(L, value ? 1 : 0);
    return 1;
}

int LuaUIInputInt(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    int value = static_cast<int>(luaL_checkinteger(L, 2));
    const int step = static_cast<int>(luaL_optinteger(L, 3, 1));
    ImGui::PushID(LuaUINextId());
    ImGui::InputInt(label, &value, step, step * 10);
    ImGui::PopID();
    lua_pushinteger(L, value);
    return 1;
}

int LuaUIInputFloat(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    float value = static_cast<float>(luaL_checknumber(L, 2));
    ImGui::PushID(LuaUINextId());
    ImGui::InputFloat(label, &value);
    ImGui::PopID();
    lua_pushnumber(L, value);
    return 1;
}

int LuaUISliderInt(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    int value = static_cast<int>(luaL_checkinteger(L, 2));
    const int lo = static_cast<int>(luaL_checkinteger(L, 3));
    const int hi = static_cast<int>(luaL_checkinteger(L, 4));
    ImGui::PushID(LuaUINextId());
    ImGui::SliderInt(label, &value, lo, hi);
    ImGui::PopID();
    lua_pushinteger(L, value);
    return 1;
}

int LuaUISliderFloat(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    float value = static_cast<float>(luaL_checknumber(L, 2));
    const float lo = static_cast<float>(luaL_checknumber(L, 3));
    const float hi = static_cast<float>(luaL_checknumber(L, 4));
    ImGui::PushID(LuaUINextId());
    ImGui::SliderFloat(label, &value, lo, hi);
    ImGui::PopID();
    lua_pushnumber(L, value);
    return 1;
}

int LuaUIInputText(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    const char* initial = luaL_optstring(L, 2, "");
    char buffer[1024];
    _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%s", initial);
    ImGui::PushID(LuaUINextId());
    ImGui::InputText(label, buffer, sizeof(buffer));
    ImGui::PopID();
    lua_pushlstring(L, buffer, strlen(buffer));
    return 1;
}

int LuaUICombo(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    int current = static_cast<int>(luaL_checkinteger(L, 2));
    luaL_checktype(L, 3, LUA_TTABLE);
    const int n = static_cast<int>(lua_rawlen(L, 3));
    std::vector<std::string> items;
    items.reserve(n);
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, 3, i);
        const char* s = lua_tostring(L, -1);
        items.emplace_back(s ? s : "");
        lua_pop(L, 1);
    }
    if (current < 0 || current >= n) current = n > 0 ? 0 : -1;
    ImGui::PushID(LuaUINextId());
    const char* preview = current >= 0 ? items[current].c_str() : "(empty)";
    if (ImGui::BeginCombo(label, preview)) {
        for (int i = 0; i < n; ++i) {
            if (ImGui::Selectable(items[i].c_str(), i == current)) current = i;
        }
        ImGui::EndCombo();
    }
    ImGui::PopID();
    lua_pushinteger(L, current);
    return 1;
}

int LuaUIProgress(lua_State* L) {
    const float frac = static_cast<float>(luaL_checknumber(L, 1));
    const char* overlay = luaL_optstring(L, 2, nullptr);
    ImGui::PushID(LuaUINextId());
    ImGui::ProgressBar(frac, ImVec2(-1.0f, 0.0f), overlay);
    ImGui::PopID();
    return 0;
}

int LuaUISeparator(lua_State* L) { (void)L; ImGui::Separator(); return 0; }
int LuaUISpacing(lua_State* L) { (void)L; ImGui::Spacing(); return 0; }
int LuaUINewLine(lua_State* L) { (void)L; ImGui::NewLine(); return 0; }
int LuaUISameLine(lua_State* L) {
    if (lua_isnoneornil(L, 1)) ImGui::SameLine();
    else if (lua_isnoneornil(L, 2)) ImGui::SameLine(static_cast<float>(luaL_checknumber(L, 1)));
    else ImGui::SameLine(static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2)));
    return 0;
}

int LuaUITooltip(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", text);
    return 0;
}

// ---------- v0.20.0: common custom-panel widgets ----------
int LuaUISelectable(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    const bool selected = lua_toboolean(L, 2) != 0;
    ImGui::PushID(LuaUINextId());
    const bool clicked = ImGui::Selectable(label, selected);
    ImGui::PopID();
    lua_pushboolean(L, clicked ? 1 : 0);
    return 1;
}

int LuaUIRadioButton(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    const bool active = lua_toboolean(L, 2) != 0;
    ImGui::PushID(LuaUINextId());
    const bool clicked = ImGui::RadioButton(label, active);
    ImGui::PopID();
    lua_pushboolean(L, clicked ? 1 : 0);
    return 1;
}

int LuaUITree(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const bool defaultOpen = lua_toboolean(L, 3) != 0;
    ImGui::PushID(LuaUINextId());
    const bool open = ImGui::TreeNodeEx(label, defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
    if (open) {
        lua_pushvalue(L, 2);
        const int rc = lua_pcall(L, 0, 0, 0);
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError("ui.tree(" + std::string(label) + "): " + std::string(msg ? msg : "?", len));
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
    lua_settop(L, 0);
    return 0;
}

int LuaUICollapsingHeader(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const bool defaultOpen = lua_toboolean(L, 3) != 0;
    ImGui::PushID(LuaUINextId());
    const bool open = ImGui::CollapsingHeader(label, defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
    if (open) {
        lua_pushvalue(L, 2);
        const int rc = lua_pcall(L, 0, 0, 0);
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError("ui.collapsing_header(" + std::string(label) + "): " + std::string(msg ? msg : "?", len));
        }
    }
    ImGui::PopID();
    lua_settop(L, 0);
    return 0;
}

int LuaUIChild(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    const float w = static_cast<float>(luaL_checknumber(L, 2));
    const float h = static_cast<float>(luaL_checknumber(L, 3));
    luaL_checktype(L, 4, LUA_TFUNCTION);
    const bool border = lua_toboolean(L, 5) != 0;
    ImGui::PushID(LuaUINextId());
    const bool visible = ImGui::BeginChild(id, ImVec2(w, h), border ? ImGuiChildFlags_Borders : ImGuiChildFlags_None, ImGuiWindowFlags_None);
    if (visible) {
        lua_pushvalue(L, 4);
        const int rc = lua_pcall(L, 0, 0, 0);
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError("ui.child(" + std::string(id) + "): " + std::string(msg ? msg : "?", len));
        }
    }
    ImGui::EndChild();
    ImGui::PopID();
    lua_settop(L, 0);
    return 0;
}

int LuaUIPushId(lua_State* L) {
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const bool isNumber = lua_isnumber(L, 1);
    if (isNumber) ImGui::PushID(static_cast<int>(lua_tointeger(L, 1)));
    else ImGui::PushID(luaL_checkstring(L, 1));
    lua_pushvalue(L, 2);
    const int rc = lua_pcall(L, 0, 0, 0);
    if (rc != LUA_OK) {
        size_t len = 0;
        const char* msg = lua_tolstring(L, -1, &len);
        LuaLogError("ui.push_id: " + std::string(msg ? msg : "?", len));
    }
    ImGui::PopID();
    lua_settop(L, 0);
    return 0;
}

int LuaUIWithDisabled(lua_State* L) {
    const bool disabled = lua_toboolean(L, 1) != 0;
    luaL_checktype(L, 2, LUA_TFUNCTION);
    ImGui::BeginDisabled(disabled);
    lua_pushvalue(L, 2);
    const int rc = lua_pcall(L, 0, 0, 0);
    ImGui::EndDisabled();
    if (rc != LUA_OK) {
        size_t len = 0;
        const char* msg = lua_tolstring(L, -1, &len);
        LuaLogError("ui.disabled: " + std::string(msg ? msg : "?", len));
    }
    lua_settop(L, 0);
    return 0;
}

int LuaUIDragInt(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    int value = static_cast<int>(luaL_checkinteger(L, 2));
    const int speed = static_cast<int>(luaL_optinteger(L, 3, 1));
    ImGui::PushID(LuaUINextId());
    if (!lua_isnoneornil(L, 4) && !lua_isnoneornil(L, 5)) {
        const int lo = static_cast<int>(luaL_checkinteger(L, 4));
        const int hi = static_cast<int>(luaL_checkinteger(L, 5));
        ImGui::DragInt(label, &value, static_cast<float>(speed), lo, hi);
    } else {
        ImGui::DragInt(label, &value, static_cast<float>(speed));
    }
    ImGui::PopID();
    lua_pushinteger(L, value);
    return 1;
}

int LuaUIDragFloat(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    float value = static_cast<float>(luaL_checknumber(L, 2));
    const float speed = static_cast<float>(luaL_optnumber(L, 3, 1.0));
    ImGui::PushID(LuaUINextId());
    if (!lua_isnoneornil(L, 4) && !lua_isnoneornil(L, 5)) {
        const float lo = static_cast<float>(luaL_checknumber(L, 4));
        const float hi = static_cast<float>(luaL_checknumber(L, 5));
        ImGui::DragFloat(label, &value, speed, lo, hi);
    } else {
        ImGui::DragFloat(label, &value, speed);
    }
    ImGui::PopID();
    lua_pushnumber(L, value);
    return 1;
}

int LuaUIColorEdit(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    float rgba[4] = {
        static_cast<float>(luaL_checknumber(L, 2)), static_cast<float>(luaL_checknumber(L, 3)),
        static_cast<float>(luaL_checknumber(L, 4)), static_cast<float>(luaL_optnumber(L, 5, 1.0))
    };
    ImGui::PushID(LuaUINextId());
    const bool changed = ImGui::ColorEdit4(label, rgba, ImGuiColorEditFlags_AlphaBar);
    ImGui::PopID();
    lua_pushnumber(L, rgba[0]); lua_pushnumber(L, rgba[1]); lua_pushnumber(L, rgba[2]); lua_pushnumber(L, rgba[3]);
    lua_pushboolean(L, changed ? 1 : 0);
    return 5;
}

int LuaUIIsItemHovered(lua_State* L) { (void)L; lua_pushboolean(L, ImGui::IsItemHovered() ? 1 : 0); return 1; }
int LuaUIIsItemActive(lua_State* L) { (void)L; lua_pushboolean(L, ImGui::IsItemActive() ? 1 : 0); return 1; }
int LuaUIIsItemClicked(lua_State* L) {
    const int button = static_cast<int>(luaL_optinteger(L, 1, 0));
    lua_pushboolean(L, ImGui::IsItemClicked(button) ? 1 : 0);
    return 1;
}

ImU32 LuaCheckColor(lua_State* L, int first) {
    const float r = static_cast<float>(luaL_checknumber(L, first));
    const float g = static_cast<float>(luaL_checknumber(L, first + 1));
    const float b = static_cast<float>(luaL_checknumber(L, first + 2));
    const float a = static_cast<float>(luaL_optnumber(L, first + 3, 1.0));
    return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a));
}

int LuaUIDrawLine(lua_State* L) {
    const float x1 = static_cast<float>(luaL_checknumber(L, 1));
    const float y1 = static_cast<float>(luaL_checknumber(L, 2));
    const float x2 = static_cast<float>(luaL_checknumber(L, 3));
    const float y2 = static_cast<float>(luaL_checknumber(L, 4));
    const ImU32 col = LuaCheckColor(L, 5);
    const float thick = static_cast<float>(luaL_optnumber(L, 9, 1.0));
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x1, y1), ImVec2(x2, y2), col, thick);
    return 0;
}

int LuaUIDrawRect(lua_State* L) {
    const float x1 = static_cast<float>(luaL_checknumber(L, 1));
    const float y1 = static_cast<float>(luaL_checknumber(L, 2));
    const float x2 = static_cast<float>(luaL_checknumber(L, 3));
    const float y2 = static_cast<float>(luaL_checknumber(L, 4));
    const ImU32 col = LuaCheckColor(L, 5);
    const float thick = static_cast<float>(luaL_optnumber(L, 9, 1.0));
    const float rounding = static_cast<float>(luaL_optnumber(L, 10, 0.0));
    ImGui::GetWindowDrawList()->AddRect(ImVec2(x1, y1), ImVec2(x2, y2), col, rounding, 0, thick);
    return 0;
}

int LuaUIDrawRectFilled(lua_State* L) {
    const float x1 = static_cast<float>(luaL_checknumber(L, 1));
    const float y1 = static_cast<float>(luaL_checknumber(L, 2));
    const float x2 = static_cast<float>(luaL_checknumber(L, 3));
    const float y2 = static_cast<float>(luaL_checknumber(L, 4));
    const ImU32 col = LuaCheckColor(L, 5);
    const float rounding = static_cast<float>(luaL_optnumber(L, 9, 0.0));
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x1, y1), ImVec2(x2, y2), col, rounding);
    return 0;
}

int LuaUIDrawRectGradient(lua_State* L) {
    const float x1 = static_cast<float>(luaL_checknumber(L, 1));
    const float y1 = static_cast<float>(luaL_checknumber(L, 2));
    const float x2 = static_cast<float>(luaL_checknumber(L, 3));
    const float y2 = static_cast<float>(luaL_checknumber(L, 4));
    const ImU32 colTop = LuaCheckColor(L, 5);
    const ImU32 colBottom = LuaCheckColor(L, 9);
    ImGui::GetWindowDrawList()->AddRectFilledMultiColor(ImVec2(x1, y1), ImVec2(x2, y2), colTop, colTop, colBottom, colBottom);
    return 0;
}

int LuaUIDrawCircle(lua_State* L) {
    const float cx = static_cast<float>(luaL_checknumber(L, 1));
    const float cy = static_cast<float>(luaL_checknumber(L, 2));
    const float radius = static_cast<float>(luaL_checknumber(L, 3));
    const ImU32 col = LuaCheckColor(L, 4);
    const float thick = static_cast<float>(luaL_optnumber(L, 8, 1.0));
    const int segments = static_cast<int>(luaL_optinteger(L, 9, 0));
    ImGui::GetWindowDrawList()->AddCircle(ImVec2(cx, cy), radius, col, segments, thick);
    return 0;
}

int LuaUIDrawCircleFilled(lua_State* L) {
    const float cx = static_cast<float>(luaL_checknumber(L, 1));
    const float cy = static_cast<float>(luaL_checknumber(L, 2));
    const float radius = static_cast<float>(luaL_checknumber(L, 3));
    const ImU32 col = LuaCheckColor(L, 4);
    const int segments = static_cast<int>(luaL_optinteger(L, 8, 0));
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(cx, cy), radius, col, segments);
    return 0;
}

int LuaUIDrawTriangleFilled(lua_State* L) {
    const ImVec2 a(static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2)));
    const ImVec2 b(static_cast<float>(luaL_checknumber(L, 3)), static_cast<float>(luaL_checknumber(L, 4)));
    const ImVec2 c(static_cast<float>(luaL_checknumber(L, 5)), static_cast<float>(luaL_checknumber(L, 6)));
    const ImU32 col = LuaCheckColor(L, 7);
    ImGui::GetWindowDrawList()->AddTriangleFilled(a, b, c, col);
    return 0;
}

int LuaUIDrawTriangle(lua_State* L) {
    const ImVec2 a(static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2)));
    const ImVec2 b(static_cast<float>(luaL_checknumber(L, 3)), static_cast<float>(luaL_checknumber(L, 4)));
    const ImVec2 c(static_cast<float>(luaL_checknumber(L, 5)), static_cast<float>(luaL_checknumber(L, 6)));
    const ImU32 col = LuaCheckColor(L, 7);
    const float thickness = static_cast<float>(luaL_optnumber(L, 11, 1.0));
    ImGui::GetWindowDrawList()->AddTriangle(a, b, c, col, thickness);
    return 0;
}

int LuaUIDrawPolyline(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    const int n = static_cast<int>(lua_rawlen(L, 1));
    std::vector<ImVec2> pts;
    pts.reserve(static_cast<size_t>(std::max(0, n)));
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        if (!lua_istable(L, -1)) { lua_pop(L, 1); return luaL_error(L, "ui.draw_polyline: point %d must be {x,y}", i); }
        lua_rawgeti(L, -1, 1); const float x = static_cast<float>(luaL_checknumber(L, -1)); lua_pop(L, 1);
        lua_rawgeti(L, -1, 2); const float y = static_cast<float>(luaL_checknumber(L, -1)); lua_pop(L, 1);
        lua_pop(L, 1);
        pts.emplace_back(x, y);
    }
    if (pts.size() < 2) return 0;
    const ImU32 col = LuaCheckColor(L, 2);
    const float thickness = static_cast<float>(luaL_optnumber(L, 6, 1.0));
    const bool closed = lua_toboolean(L, 7) != 0;
    ImGui::GetWindowDrawList()->AddPolyline(pts.data(), static_cast<int>(pts.size()), col, closed ? ImDrawFlags_Closed : ImDrawFlags_None, thickness);
    return 0;
}

int LuaUIWithClipRect(lua_State* L) {
    const float x1 = static_cast<float>(luaL_checknumber(L, 1));
    const float y1 = static_cast<float>(luaL_checknumber(L, 2));
    const float x2 = static_cast<float>(luaL_checknumber(L, 3));
    const float y2 = static_cast<float>(luaL_checknumber(L, 4));
    luaL_checktype(L, 5, LUA_TFUNCTION);
    const bool intersect = lua_isnoneornil(L, 6) ? true : (lua_toboolean(L, 6) != 0);
    ImGui::GetWindowDrawList()->PushClipRect(ImVec2(x1, y1), ImVec2(x2, y2), intersect);
    lua_pushvalue(L, 5);
    const int rc = lua_pcall(L, 0, 0, 0);
    ImGui::GetWindowDrawList()->PopClipRect();
    if (rc != LUA_OK) {
        size_t len = 0;
        const char* msg = lua_tolstring(L, -1, &len);
        LuaLogError("ui.with_clip_rect: " + std::string(msg ? msg : "?", len));
    }
    lua_settop(L, 0);
    return 0;
}

int LuaUIDrawText(lua_State* L) {
    const float x = static_cast<float>(luaL_checknumber(L, 1));
    const float y = static_cast<float>(luaL_checknumber(L, 2));
    const ImU32 col = LuaCheckColor(L, 3);
    const char* text = luaL_checkstring(L, 7);
    const float size = static_cast<float>(luaL_optnumber(L, 8, 0.0));
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), size > 0.0f ? size : ImGui::GetFontSize(),
                                        ImVec2(x, y), col, text);
    return 0;
}

int LuaUITextSize(lua_State* L) {
    const char* text = luaL_checkstring(L, 1);
    const float size = static_cast<float>(luaL_optnumber(L, 2, 0.0));
    const ImVec2 dim = ImGui::GetFont()->CalcTextSizeA(size > 0.0f ? size : ImGui::GetFontSize(), 100000.0f, 0.0f, text);
    lua_pushnumber(L, dim.x);
    lua_pushnumber(L, dim.y);
    return 2;
}

int LuaUIWindowRect(lua_State* L) {
    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    lua_pushnumber(L, pos.x); lua_pushnumber(L, pos.y);
    lua_pushnumber(L, size.x); lua_pushnumber(L, size.y);
    return 4;
}

int LuaUICursorScreenPos(lua_State* L) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    lua_pushnumber(L, p.x);
    lua_pushnumber(L, p.y);
    return 2;
}

int LuaUISetCursorScreenPos(lua_State* L) {
    ImGui::SetCursorScreenPos(ImVec2(static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2))));
    return 0;
}

int LuaUIClientToScreen(lua_State* L) {
    // ui.cursor_screen_pos()/drawlist coords are relative to the game CLIENT area;
    // input.mouse_pos()/mouse_move() use system screen coords. Convert with ClientToScreen.
    POINT p{};
    p.x = static_cast<LONG>(std::lround(luaL_checknumber(L, 1)));
    p.y = static_cast<LONG>(std::lround(luaL_checknumber(L, 2)));
    if (!g_gameHwnd || !ClientToScreen(g_gameHwnd, &p)) { lua_pushnil(L); return 1; }
    lua_pushnumber(L, p.x);
    lua_pushnumber(L, p.y);
    return 2;
}

int LuaUIDummy(lua_State* L) {
    ImGui::Dummy(ImVec2(static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_optnumber(L, 2, 0.0))));
    return 0;
}

int LuaUIAvailable(lua_State* L) {
    const ImVec2 a = ImGui::GetContentRegionAvail();
    lua_pushnumber(L, a.x);
    lua_pushnumber(L, a.y);
    return 2;
}

// ---------- v0.30.0: UI control pack (tabs / tables / menus / popups / plots / listbox / multiline) ----------
static void LuaUiInvoke0(lua_State* L, int fnIndex, const std::string& where) {
    lua_pushvalue(L, fnIndex);
    const int rc = lua_pcall(L, 0, 0, 0);
    if (rc != LUA_OK) {
        size_t len = 0;
        const char* msg = lua_tolstring(L, -1, &len);
        LuaLogError(where + ": " + std::string(msg ? msg : "?", len));
        lua_pop(L, 1);
    }
}

int LuaUIInputTextMultiline(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    const char* initial = luaL_optstring(L, 2, "");
    const float w = static_cast<float>(luaL_optnumber(L, 3, -1.0));
    const float h = static_cast<float>(luaL_optnumber(L, 4, 80.0));
    char buffer[8192];
    _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%s", initial);
    ImGui::PushID(LuaUINextId());
    ImGui::InputTextMultiline(label, buffer, sizeof(buffer), ImVec2(w, h));
    ImGui::PopID();
    lua_pushlstring(L, buffer, strlen(buffer));
    return 1;
}

int LuaUITabBar(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const std::string label(id);
    // NOTE: no auto PushID here. Tab IDs must stay stable even when the selected
    // tab's callback consumes a different number of auto widget IDs. Use the
    // user-supplied id/label as the stable ImGui ID (same rule as ImGui itself).
    if (ImGui::BeginTabBar(id)) {
        LuaUiInvoke0(L, 2, "ui.tab_bar(" + label + ")");
        ImGui::EndTabBar();
    }
    lua_settop(L, 0);
    return 0;
}

int LuaUITabItem(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const std::string labelCopy(label);
    // Do NOT push an auto-increment id around BeginTabItem: the selected tab's
    // callback consumes a variable number of IDs, which used to shift the IDs of
    // later tabs and made clicking a tab impossible. Label is the stable ID.
    if (ImGui::BeginTabItem(label)) {
        LuaUiInvoke0(L, 2, "ui.tab_item(" + labelCopy + ")");
        ImGui::EndTabItem();
    }
    lua_settop(L, 0);
    return 0;
}

std::vector<int> g_luaTableColumnStack;

int LuaUITable(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    int columns = 0;
    bool autoColumns = false;
    if (lua_istable(L, 2)) {
        columns = static_cast<int>(lua_rawlen(L, 2));
        autoColumns = true;
    } else {
        columns = static_cast<int>(luaL_checkinteger(L, 2));
    }
    if (columns < 1 || columns > 64) return luaL_argerror(L, 2, "columns must be 1..64");
    luaL_checktype(L, 3, LUA_TFUNCTION);
    ImGuiTableFlags flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders;
    if (lua_istable(L, 4)) {
        auto boolField = [&](const char* key, bool def) -> bool {
            lua_getfield(L, 4, key);
            const bool v = lua_isnil(L, -1) ? def : (lua_toboolean(L, -1) != 0);
            lua_pop(L, 1);
            return v;
        };
        if (!boolField("borders", true)) flags &= ~ImGuiTableFlags_Borders;
        if (!boolField("resizable", true)) flags &= ~ImGuiTableFlags_Resizable;
        if (!boolField("row_bg", true)) flags &= ~ImGuiTableFlags_RowBg;
        if (boolField("scroll_x", false)) flags |= ImGuiTableFlags_ScrollX;
        if (boolField("scroll_y", false)) flags |= ImGuiTableFlags_ScrollY;
        if (boolField("hideable", false)) flags |= ImGuiTableFlags_Hideable;
        if (boolField("sortable", false)) flags |= ImGuiTableFlags_Sortable;
        if (boolField("sizing_fixed_fit", false)) flags |= ImGuiTableFlags_SizingFixedFit;
        if (boolField("sizing_stretch", false)) flags |= ImGuiTableFlags_SizingStretchProp;
        lua_getfield(L, 4, "flags");
        if (lua_isinteger(L, -1)) flags |= static_cast<ImGuiTableFlags>(lua_tointeger(L, -1));
        lua_pop(L, 1);
    }
    ImGui::PushID(LuaUINextId());
    if (ImGui::BeginTable(id, columns, flags)) {
        g_luaTableColumnStack.push_back(columns);
        if (autoColumns) {
            for (int i = 1; i <= columns; ++i) {
                lua_rawgeti(L, 2, i);
                const char* col = lua_tostring(L, -1);
                ImGui::TableSetupColumn(col ? col : "");
                lua_pop(L, 1);
            }
        }
        LuaUiInvoke0(L, 3, std::string("ui.table(") + id + ")");
        g_luaTableColumnStack.pop_back();
        ImGui::EndTable();
    }
    ImGui::PopID();
    lua_settop(L, 0);
    return 0;
}

int LuaUITableSetupColumn(lua_State* L) {
    if (g_luaTableColumnStack.empty()) return luaL_error(L, "ui.table_setup_column: not inside a ui.table callback");
    const char* label = lua_isnoneornil(L, 1) ? "" : luaL_checkstring(L, 1);
    const float width = static_cast<float>(luaL_optnumber(L, 2, 0.0));
    ImGuiTableColumnFlags flags = ImGuiTableColumnFlags_None;
    float weight = width;
    if (width > 0.0f) flags |= ImGuiTableColumnFlags_WidthFixed;
    else if (width < 0.0f) { flags |= ImGuiTableColumnFlags_WidthStretch; weight = -width; }
    ImGui::TableSetupColumn(label, flags, weight);
    return 0;
}

int LuaUITableHeadersRow(lua_State* L) {
    if (g_luaTableColumnStack.empty()) return luaL_error(L, "ui.table_headers_row: not inside a ui.table callback");
    ImGui::TableHeadersRow();
    return 0;
}

int LuaUITableNextRow(lua_State* L) {
    if (g_luaTableColumnStack.empty()) return luaL_error(L, "ui.table_next_row: not inside a ui.table callback");
    ImGui::TableNextRow();
    return 0;
}

int LuaUITableNextColumn(lua_State* L) {
    if (g_luaTableColumnStack.empty()) return luaL_error(L, "ui.table_next_column: not inside a ui.table callback");
    lua_pushboolean(L, ImGui::TableNextColumn() ? 1 : 0);
    return 1;
}

int LuaUITableSetColumn(lua_State* L) {
    if (g_luaTableColumnStack.empty()) return luaL_error(L, "ui.table_set_column: not inside a ui.table callback");
    const int idx = static_cast<int>(luaL_checkinteger(L, 1));
    if (idx < 0 || idx >= g_luaTableColumnStack.back()) return luaL_argerror(L, 1, "column index out of range");
    lua_pushboolean(L, ImGui::TableSetColumnIndex(idx) ? 1 : 0);
    return 1;
}

int LuaUITableGetColumnCount(lua_State* L) {
    if (g_luaTableColumnStack.empty()) return luaL_error(L, "ui.table_column_count: not inside a ui.table callback");
    lua_pushinteger(L, g_luaTableColumnStack.back());
    return 1;
}

int LuaUIMenuBar(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    if (ImGui::BeginMenuBar()) {
        LuaUiInvoke0(L, 1, "ui.menu_bar");
        ImGui::EndMenuBar();
    }
    lua_settop(L, 0);
    return 0;
}

int LuaUIMainMenuBar(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    if (ImGui::BeginMainMenuBar()) {
        LuaUiInvoke0(L, 1, "ui.main_menu_bar");
        ImGui::EndMainMenuBar();
    }
    lua_settop(L, 0);
    return 0;
}

int LuaUIMenu(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const bool enabled = lua_isnoneornil(L, 3) ? true : (lua_toboolean(L, 3) != 0);
    const std::string labelCopy(label);
    if (ImGui::BeginMenu(label, enabled)) {
        LuaUiInvoke0(L, 2, "ui.menu(" + labelCopy + ")");
        ImGui::EndMenu();
    }
    lua_settop(L, 0);
    return 0;
}

int LuaUIMenuItem(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    const bool selected = lua_toboolean(L, 2) != 0;
    const bool enabled = lua_isnoneornil(L, 3) ? true : (lua_toboolean(L, 3) != 0);
    ImGui::PushID(LuaUINextId());
    const bool clicked = ImGui::MenuItem(label, nullptr, selected, enabled);
    ImGui::PopID();
    lua_pushboolean(L, clicked ? 1 : 0);
    return 1;
}

int LuaUIOpenPopup(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    const int flags = static_cast<int>(luaL_optinteger(L, 2, 0));
    ImGui::OpenPopup(id, flags);
    return 0;
}

int LuaUIIsPopupOpen(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    const int flags = static_cast<int>(luaL_optinteger(L, 2, 0));
    lua_pushboolean(L, ImGui::IsPopupOpen(id, flags) ? 1 : 0);
    return 1;
}

int LuaUIPopup(lua_State* L) {
    const char* id = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const int flags = static_cast<int>(luaL_optinteger(L, 3, 0));
    const std::string labelCopy(id);
    bool open = false;
    if (ImGui::BeginPopup(id, flags)) {
        open = true;
        LuaUiInvoke0(L, 2, "ui.popup(" + labelCopy + ")");
        ImGui::EndPopup();
    }
    lua_pushboolean(L, open ? 1 : 0);
    return 1;
}

int LuaUICloseCurrentPopup(lua_State* L) {
    (void)L;
    ImGui::CloseCurrentPopup();
    return 0;
}

std::unordered_map<std::string, bool> g_luaModalOpen;
std::string g_luaCurrentModal;
int g_luaModalDepth = 0;

int LuaUIOpenModal(lua_State* L) {
    const char* title = luaL_checkstring(L, 1);
    g_luaModalOpen[std::string(title)] = true;
    ImGui::OpenPopup(title);
    return 0;
}

int LuaUIModal(lua_State* L) {
    const char* title = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    auto it = g_luaModalOpen.find(title);
    if (it == g_luaModalOpen.end() || !it->second) {
        lua_pushboolean(L, 0);
        return 1;
    }
    const std::string titleCopy(title);
    bool opened = false;
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        opened = true;
        const std::string prev = g_luaCurrentModal;
        g_luaCurrentModal = titleCopy;
        ++g_luaModalDepth;
        LuaUiInvoke0(L, 2, "ui.modal(" + titleCopy + ")");
        --g_luaModalDepth;
        g_luaCurrentModal = prev;
        ImGui::EndPopup();
    }
    lua_pushboolean(L, opened ? 1 : 0);
    return 1;
}

int LuaUICloseModal(lua_State* L) {
    const char* title = luaL_checkstring(L, 1);
    g_luaModalOpen[std::string(title)] = false;
    if (g_luaModalDepth > 0 && g_luaCurrentModal == title) ImGui::CloseCurrentPopup();
    return 0;
}

int LuaUIListBox(lua_State* L) {
    const char* label = luaL_checkstring(L, 1);
    int current = static_cast<int>(luaL_checkinteger(L, 2));
    luaL_checktype(L, 3, LUA_TTABLE);
    const int height = static_cast<int>(luaL_optinteger(L, 4, -1));
    const int n = static_cast<int>(lua_rawlen(L, 3));
    std::vector<std::string> items;
    items.reserve(static_cast<size_t>(n));
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, 3, i);
        const char* s = lua_tostring(L, -1);
        items.emplace_back(s ? s : "");
        lua_pop(L, 1);
    }
    if (n <= 0) { lua_pushinteger(L, -1); return 1; }
    if (current < 0 || current >= n) current = 0;
    std::vector<const char*> ptrs;
    ptrs.reserve(items.size());
    for (const std::string& item : items) ptrs.push_back(item.c_str());
    ImGui::PushID(LuaUINextId());
    ImGui::ListBox(label, &current, ptrs.data(), n, height);
    ImGui::PopID();
    lua_pushinteger(L, current);
    return 1;
}

int LuaUIPlotImpl(lua_State* L, bool histogram) {
    const char* label = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    const int n = static_cast<int>(lua_rawlen(L, 2));
    if (n <= 0) return luaL_argerror(L, 2, "values must be a non-empty array");
    std::vector<float> values;
    values.reserve(static_cast<size_t>(n));
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, 2, i);
        values.push_back(static_cast<float>(lua_tonumber(L, -1)));
        lua_pop(L, 1);
    }
    float w = 0.0f, h = 80.0f, scaleMin = FLT_MAX, scaleMax = FLT_MAX;
    std::string overlay;
    bool hasOverlay = false;
    bool hasColor = false;
    ImVec4 color;
    if (lua_istable(L, 3)) {
        auto numField = [&](const char* key, float& out) {
            lua_getfield(L, 3, key);
            if (lua_isnumber(L, -1)) out = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        };
        numField("w", w); numField("h", h);
        numField("scale_min", scaleMin); numField("scale_max", scaleMax);
        lua_getfield(L, 3, "overlay");
        if (lua_isstring(L, -1)) { overlay = lua_tostring(L, -1); hasOverlay = true; }
        lua_pop(L, 1);
        lua_getfield(L, 3, "color");
        if (lua_istable(L, -1)) {
            auto colorElem = [&](int i, float def) -> float {
                lua_rawgeti(L, -1, i);
                const float v = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : def;
                lua_pop(L, 1);
                return v;
            };
            color.x = colorElem(1, 1.0f); color.y = colorElem(2, 1.0f);
            color.z = colorElem(3, 1.0f); color.w = colorElem(4, 1.0f);
            hasColor = true;
        }
        lua_pop(L, 1);
    }
    ImGui::PushID(LuaUINextId());
    if (hasColor) ImGui::PushStyleColor(histogram ? ImGuiCol_PlotHistogram : ImGuiCol_PlotLines, color);
    if (histogram) {
        ImGui::PlotHistogram(label, values.data(), n, 0, hasOverlay ? overlay.c_str() : nullptr,
                             scaleMin, scaleMax, ImVec2(w, h));
    } else {
        ImGui::PlotLines(label, values.data(), n, 0, hasOverlay ? overlay.c_str() : nullptr,
                         scaleMin, scaleMax, ImVec2(w, h));
    }
    if (hasColor) ImGui::PopStyleColor();
    ImGui::PopID();
    return 0;
}

int LuaUIPlotLines(lua_State* L) { return LuaUIPlotImpl(L, false); }
int LuaUIPlotHistogram(lua_State* L) { return LuaUIPlotImpl(L, true); }

struct LuaLoadedFont {
    std::string key;
    ImFont* font = nullptr;
};
std::vector<LuaLoadedFont> g_luaLoadedFonts;
std::vector<std::unique_ptr<ImVector<ImWchar>>> g_luaLoadedFontRanges;

int LuaUILoadFont(lua_State* L) {
    const char* utf8Path = luaL_checkstring(L, 1);
    const float size = static_cast<float>(luaL_optnumber(L, 2, 18.0));
    const bool cjk = lua_isnoneornil(L, 3) ? true : (lua_toboolean(L, 3) != 0);
    std::string extraChars;
    if (!lua_isnoneornil(L, 4)) extraChars = luaL_checkstring(L, 4);
    if (size <= 0.0f || size > 200.0f) return luaL_argerror(L, 2, "font size must be 1..200");
    const std::wstring wide = ConfigPathUtf8ToWide(utf8Path);
    if (wide.empty() || GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES) {
        lua_pushnil(L);
        return 1;
    }
    const int ansiLen = WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string ansi;
    if (ansiLen > 0) {
        ansi.resize(static_cast<size_t>(ansiLen));
        WideCharToMultiByte(CP_ACP, 0, wide.data(), static_cast<int>(wide.size()), &ansi[0], ansiLen, nullptr, nullptr);
    }
    const std::string& path = ansi.empty() ? std::string(utf8Path) : ansi;
    const std::string key = path + "#" + std::to_string(static_cast<int>(size)) + (cjk ? "#cjk" : "#latin") +
                            "#" + extraChars;
    for (const LuaLoadedFont& loaded : g_luaLoadedFonts) {
        if (loaded.key == key) { lua_pushlightuserdata(L, loaded.font); return 1; }
    }
    ImGuiIO& io = ImGui::GetIO();
    ImFont* font = nullptr;
    if (extraChars.empty()) {
        font = io.Fonts->AddFontFromFileTTF(path.c_str(), size, nullptr, cjk ? io.Fonts->GetGlyphRangesChineseFull() : nullptr);
    } else {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(cjk ? io.Fonts->GetGlyphRangesChineseFull() : io.Fonts->GetGlyphRangesDefault());
        builder.AddText(extraChars.c_str());
        auto ranges = std::make_unique<ImVector<ImWchar>>();
        builder.BuildRanges(ranges.get());
        font = io.Fonts->AddFontFromFileTTF(path.c_str(), size, nullptr, ranges->Data);
        if (font) g_luaLoadedFontRanges.push_back(std::move(ranges));
    }
    if (!font) { lua_pushnil(L); return 1; }
    g_luaLoadedFonts.push_back(LuaLoadedFont{key, font});
    Log("LUA: loaded font path=%s size=%.1f cjk=%d extra=%zu font=%p", path.c_str(), size, cjk ? 1 : 0, extraChars.size(), font);
    lua_pushlightuserdata(L, font);
    return 1;
}

int LuaUIWithFont(lua_State* L) {
    ImFont* font = static_cast<ImFont*>(lua_touserdata(L, 1));
    if (!font) return luaL_argerror(L, 1, "font handle required (from ui.load_font)");
    const float size = static_cast<float>(luaL_optnumber(L, 2, 0.0));
    luaL_checktype(L, 3, LUA_TFUNCTION);
    if (size < 0.0f) return luaL_argerror(L, 2, "font size must be >= 0 (0 = keep current size)");
    ImGui::PushFont(font, size);
    lua_pushvalue(L, 3);
    const int rc = lua_pcall(L, 0, 0, 0);
    if (rc != LUA_OK) {
        size_t len = 0;
        const char* msg = lua_tolstring(L, -1, &len);
        ImGui::PopFont();
        LuaLogError("ui.with_font: " + std::string(msg ? msg : "?", len));
        lua_settop(L, 0);
        return 0;
    }
    ImGui::PopFont();
    lua_settop(L, 0);
    return 0;
}

int LuaUICurrentFont(lua_State* L) {
    lua_pushlightuserdata(L, ImGui::GetFont());
    return 1;
}

int LuaUISetDefaultFont(lua_State* L) {
    if (lua_isnoneornil(L, 1)) ImGui::GetIO().FontDefault = nullptr;
    else {
        ImFont* font = static_cast<ImFont*>(lua_touserdata(L, 1));
        if (!font) return luaL_argerror(L, 1, "font handle required");
        ImGui::GetIO().FontDefault = font;
    }
    return 0;
}

struct LuaGifFrame {
    ID3D11ShaderResourceView* srv = nullptr;
    int delayMs = 80;
};
struct LuaTexture {
    std::string key;
    ID3D11ShaderResourceView* srv = nullptr;
    int width = 0;
    int height = 0;
    std::vector<LuaGifFrame> frames;  // non-empty => animated GIF (srv is nullptr)
    uint64_t startMs = 0;
};
std::vector<std::unique_ptr<LuaTexture>> g_luaTextures;

ID3D11ShaderResourceView* LuaTextureCurrentSrv(LuaTexture* tex) {
    if (!tex) return nullptr;
    if (tex->frames.empty()) return tex->srv;
    uint64_t total = 0;
    for (const LuaGifFrame& f : tex->frames) total += static_cast<uint64_t>(std::max(1, f.delayMs));
    if (total == 0) return tex->frames[0].srv;
    uint64_t t = (GetTickCount64() >= tex->startMs ? GetTickCount64() - tex->startMs : 0) % total;
    for (const LuaGifFrame& f : tex->frames) {
        const uint64_t d = static_cast<uint64_t>(std::max(1, f.delayMs));
        if (t < d) return f.srv;
        t -= d;
    }
    return tex->frames.front().srv;
}

void LuaReleaseTextures() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    for (auto& tex : g_luaTextures) {
        if (!tex) continue;
        for (LuaGifFrame& f : tex->frames) {
            if (f.srv) { f.srv->Release(); f.srv = nullptr; }
        }
        tex->frames.clear();
        if (tex->srv) { tex->srv->Release(); tex->srv = nullptr; }
    }
    g_luaTextures.clear();
}

bool LuaCreateSRVFromRGBA(const unsigned char* pixels, int width, int height,
                          ID3D11ShaderResourceView** outSrv, std::string& error) {
    using Microsoft::WRL::ComPtr;
    if (!g_d3dDevice) { error = "d3d device not ready"; return false; }
    if (!pixels || width <= 0 || height <= 0 || width > 8192 || height > 8192 ||
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > 16ull * 1024 * 1024) {
        error = "invalid texture data or dimensions";
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = pixels;
    initData.SysMemPitch = static_cast<UINT>(width) * 4;
    ComPtr<ID3D11Texture2D> texture;
    HRESULT hr = g_d3dDevice->CreateTexture2D(&desc, &initData, texture.GetAddressOf());
    if (FAILED(hr)) { error = "CreateTexture2D failed"; return false; }
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;
    ComPtr<ID3D11ShaderResourceView> srv;
    hr = g_d3dDevice->CreateShaderResourceView(texture.Get(), &srvDesc, srv.GetAddressOf());
    if (FAILED(hr)) { error = "CreateShaderResourceView failed"; return false; }
    *outSrv = srv.Detach();
    return true;
}

ULONG_PTR g_gdiplusToken = 0;

bool LuaEnsureGdiplus() {
    if (g_gdiplusToken != 0) return true;
    Gdiplus::GdiplusStartupInput input;
    return Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr) == Gdiplus::Ok;
}

bool LuaDecodeGifFramesGdiplus(const std::wstring& path, std::vector<std::vector<unsigned char>>& frames,
                               std::vector<int>& delaysMs, int& width, int& height, std::string& error) {
    using namespace Gdiplus;
    if (!LuaEnsureGdiplus()) { error = "GdiplusStartup failed"; return false; }
    Bitmap bmp(path.c_str());
    if (bmp.GetLastStatus() != Ok) { error = "GDI+ cannot open file"; return false; }
    const UINT w = bmp.GetWidth(), h = bmp.GetHeight();
    if (w == 0 || h == 0 || w > 4096 || h > 4096 || static_cast<uint64_t>(w) * h > 16ull * 1024 * 1024) {
        error = "unsupported GIF dimensions";
        return false;
    }
    UINT count = bmp.GetFrameCount(&FrameDimensionTime);
    if (count == 0) count = 1;
    frames.resize(count);
    delaysMs.resize(count, 80);
    Gdiplus::Rect rc(0, 0, static_cast<INT>(w), static_cast<INT>(h));
    for (UINT i = 0; i < count; ++i) {
        if (count > 1) bmp.SelectActiveFrame(&FrameDimensionTime, i);
        Gdiplus::BitmapData bd{};
        if (bmp.LockBits(&rc, ImageLockModeRead, PixelFormat32bppARGB, &bd) != Ok) {
            error = "GIF LockBits failed";
            return false;
        }
        std::vector<unsigned char>& out = frames[i];
        out.resize(static_cast<size_t>(w) * h * 4);
        for (UINT y = 0; y < h; ++y) {
            const unsigned char* src = reinterpret_cast<const unsigned char*>(bd.Scan0) + static_cast<ptrdiff_t>(y) * bd.Stride;
            unsigned char* dst = out.data() + static_cast<size_t>(y) * w * 4;
            for (UINT x = 0; x < w; ++x) {
                dst[x * 4 + 0] = src[x * 4 + 2];
                dst[x * 4 + 1] = src[x * 4 + 1];
                dst[x * 4 + 2] = src[x * 4 + 0];
                dst[x * 4 + 3] = src[x * 4 + 3];
            }
        }
        bmp.UnlockBits(&bd);
        UINT delayMs = 80;
        const UINT propSize = bmp.GetPropertyItemSize(PropertyTagFrameDelay);
        if (propSize > 0) {
            std::vector<BYTE> propBuf(propSize);
            PropertyItem* item = reinterpret_cast<PropertyItem*>(propBuf.data());
            if (bmp.GetPropertyItem(PropertyTagFrameDelay, propSize, item) == Ok &&
                item->length >= sizeof(ULONG) && item->value != nullptr) {
                const ULONG* ds = reinterpret_cast<const ULONG*>(item->value);
                const UINT di = std::min<UINT>(i, static_cast<UINT>(item->length / sizeof(ULONG)) - 1);
                if (ds[di] > 0) delayMs = ds[di] * 10u;
            }
        }
        delaysMs[i] = static_cast<int>(std::clamp<UINT>(delayMs, 10u, 60000u));
    }
    width = static_cast<int>(w);
    height = static_cast<int>(h);
    return true;
}

bool LuaDecodeImageWIC(const std::wstring& path, std::vector<unsigned char>& pixels, int& width, int& height, std::string& error) {
    using Microsoft::WRL::ComPtr;
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool coInitialized = SUCCEEDED(coHr);
    auto finish = [&](bool ok) -> bool {
        if (coInitialized) CoUninitialize();
        return ok;
    };
    auto hrError = [&](HRESULT hr, const char* what) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s hr=0x%08lX", what, static_cast<unsigned long>(hr));
        error = buf;
    };
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf()));
    if (FAILED(hr)) { hrError(hr, "CoCreateInstance WIC"); return finish(false); }
    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf());
    if (FAILED(hr)) { hrError(hr, "CreateDecoderFromFilename"); return finish(false); }
    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.GetAddressOf());
    if (FAILED(hr)) { hrError(hr, "GetFrame"); return finish(false); }
    UINT w = 0, h = 0;
    hr = frame->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0 || w > 8192 || h > 8192 || static_cast<uint64_t>(w) * h > 16ull * 1024 * 1024) {
        error = "unsupported image dimensions";
        return finish(false);
    }
    ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(converter.GetAddressOf());
    if (FAILED(hr)) { hrError(hr, "CreateFormatConverter"); return finish(false); }
    hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) { hrError(hr, "Initialize RGBA converter"); return finish(false); }
    const UINT stride = w * 4;
    pixels.resize(static_cast<size_t>(w) * h * 4);
    hr = converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data());
    if (FAILED(hr)) { hrError(hr, "CopyPixels"); return finish(false); }
    width = static_cast<int>(w);
    height = static_cast<int>(h);
    return finish(true);
}

int LuaUILoadImage(lua_State* L) {
    const char* utf8Path = luaL_checkstring(L, 1);
    if (!g_d3dDevice) { lua_pushnil(L); return 1; }
    std::wstring wide = ConfigPathUtf8ToWide(utf8Path);
    if (wide.empty() || GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("LUA: load_image failed path=%s (file not found)", utf8Path);
        lua_pushnil(L);
        return 1;
    }
    const std::string key(utf8Path);
    for (size_t i = 0; i < g_luaTextures.size(); ++i) {
        if (g_luaTextures[i]->key == key) { lua_pushinteger(L, static_cast<lua_Integer>(i + 1)); return 1; }
    }
    std::vector<unsigned char> pixels;
    int width = 0, height = 0;
    std::string error;
    if (!LuaDecodeImageWIC(wide, pixels, width, height, error)) {
        Log("LUA: load_image failed path=%s: %s", utf8Path, error.c_str());
        lua_pushnil(L);
        return 1;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = pixels.data();
    initData.SysMemPitch = static_cast<UINT>(width) * 4;
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Texture2D> texture;
    HRESULT hr = g_d3dDevice->CreateTexture2D(&desc, &initData, texture.GetAddressOf());
    if (FAILED(hr)) {
        Log("LUA: load_image CreateTexture2D failed path=%s hr=0x%08lX", utf8Path, static_cast<unsigned long>(hr));
        lua_pushnil(L);
        return 1;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;
    ComPtr<ID3D11ShaderResourceView> srv;
    hr = g_d3dDevice->CreateShaderResourceView(texture.Get(), &srvDesc, srv.GetAddressOf());
    if (FAILED(hr)) {
        Log("LUA: load_image CreateShaderResourceView failed path=%s hr=0x%08lX", utf8Path, static_cast<unsigned long>(hr));
        lua_pushnil(L);
        return 1;
    }
    auto loaded = std::make_unique<LuaTexture>();
    loaded->key = key;
    loaded->srv = srv.Detach();
    loaded->width = width;
    loaded->height = height;
    g_luaTextures.push_back(std::move(loaded));
    const size_t id = g_luaTextures.size();
    Log("LUA: loaded image path=%s %dx%d id=%zu", utf8Path, width, height, id);
    lua_pushinteger(L, static_cast<lua_Integer>(id));
    return 1;
}

int LuaUILoadGif(lua_State* L) {
    const char* utf8Path = luaL_checkstring(L, 1);
    if (!g_d3dDevice) { lua_pushnil(L); return 1; }
    const std::wstring wide = ConfigPathUtf8ToWide(utf8Path);
    if (wide.empty() || GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("LUA: load_gif failed path=%s (file not found)", utf8Path);
        lua_pushnil(L);
        return 1;
    }
    const std::string key = std::string("gif:") + utf8Path;
    for (size_t i = 0; i < g_luaTextures.size(); ++i) {
        if (g_luaTextures[i]->key == key) { lua_pushinteger(L, static_cast<lua_Integer>(i + 1)); return 1; }
    }
    std::vector<std::vector<unsigned char>> frames;
    std::vector<int> delaysMs;
    int width = 0, height = 0;
    std::string error;
    if (!LuaDecodeGifFramesGdiplus(wide, frames, delaysMs, width, height, error)) {
        Log("LUA: load_gif failed path=%s: %s", utf8Path, error.c_str());
        lua_pushnil(L);
        return 1;
    }
    auto loaded = std::make_unique<LuaTexture>();
    loaded->key = key;
    loaded->width = width;
    loaded->height = height;
    loaded->startMs = GetTickCount64();
    for (size_t i = 0; i < frames.size(); ++i) {
        ID3D11ShaderResourceView* srv = nullptr;
        if (!LuaCreateSRVFromRGBA(frames[i].data(), width, height, &srv, error)) {
            for (LuaGifFrame& f : loaded->frames) if (f.srv) f.srv->Release();
            Log("LUA: load_gif texture failed path=%s frame=%zu: %s", utf8Path, i, error.c_str());
            lua_pushnil(L);
            return 1;
        }
        loaded->frames.push_back(LuaGifFrame{srv, delaysMs[i]});
    }
    const size_t id = g_luaTextures.size() + 1;
    g_luaTextures.push_back(std::move(loaded));
    Log("LUA: loaded gif path=%s %dx%d frames=%zu id=%zu", utf8Path, width, height, frames.size(), id);
    lua_pushinteger(L, static_cast<lua_Integer>(id));
    return 1;
}

int LuaUICreateTexture(lua_State* L) {
    const int width = static_cast<int>(luaL_checkinteger(L, 1));
    const int height = static_cast<int>(luaL_checkinteger(L, 2));
    size_t len = 0;
    const char* data = luaL_checklstring(L, 3, &len);
    if (width <= 0 || height <= 0 || width > 8192 || height > 8192 ||
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > 16ull * 1024 * 1024) {
        return luaL_argerror(L, 1, "invalid texture width/height");
    }
    if (len != static_cast<size_t>(width) * static_cast<size_t>(height) * 4) {
        return luaL_argerror(L, 3, "rgba data length must be width*height*4");
    }
    ID3D11ShaderResourceView* srv = nullptr;
    std::string error;
    if (!LuaCreateSRVFromRGBA(reinterpret_cast<const unsigned char*>(data), width, height, &srv, error)) {
        Log("LUA: create_texture failed %dx%d: %s", width, height, error.c_str());
        lua_pushnil(L);
        return 1;
    }
    auto loaded = std::make_unique<LuaTexture>();
    loaded->key = "mem:" + std::to_string(width) + "x" + std::to_string(height) + ":" + std::to_string(g_luaTextures.size() + 1);
    loaded->srv = srv;
    loaded->width = width;
    loaded->height = height;
    const size_t id = g_luaTextures.size() + 1;
    g_luaTextures.push_back(std::move(loaded));
    Log("LUA: create_texture %dx%d id=%zu", width, height, id);
    lua_pushinteger(L, static_cast<lua_Integer>(id));
    return 1;
}

LuaTexture* LuaGetTexture(lua_State* L, int index) {
    if (!lua_isinteger(L, index)) return nullptr;
    const lua_Integer id = lua_tointeger(L, index);
    if (id < 1 || static_cast<size_t>(id) > g_luaTextures.size()) return nullptr;
    return g_luaTextures[static_cast<size_t>(id) - 1].get();
}

int LuaUIImage(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.image: invalid image id");
    float w = static_cast<float>(tex->width);
    float h = static_cast<float>(tex->height);
    if (!lua_isnoneornil(L, 2)) w = static_cast<float>(luaL_checknumber(L, 2));
    if (!lua_isnoneornil(L, 3)) h = static_cast<float>(luaL_checknumber(L, 3));
    else if (!lua_isnoneornil(L, 2)) h = w * static_cast<float>(tex->height) / static_cast<float>(std::max(1, tex->width));
    ImGui::Image(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(LuaTextureCurrentSrv(tex)))), ImVec2(w, h));
    return 0;
}

int LuaUIImageSize(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.image_size: invalid image id");
    lua_pushinteger(L, tex->width);
    lua_pushinteger(L, tex->height);
    return 2;
}

int LuaUIImageButton(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.image_button: invalid image id");
    const float w = static_cast<float>(luaL_checknumber(L, 2));
    const float h = static_cast<float>(luaL_checknumber(L, 3));
    // ImageButton needs a STABLE id across frames. A per-call incrementing id made
    // press/release land on different IDs, so it could never register a click.
    // Default: derive an id from the Lua call site (source + line). Two buttons on
    // the same line can pass an explicit id as the optional 4th argument.
    std::string label;
    if (!lua_isnoneornil(L, 4)) {
        label = luaL_checkstring(L, 4);
    } else {
        lua_Debug ar{};
        if (lua_getstack(L, 1, &ar) && lua_getinfo(L, "Sl", &ar) && ar.short_src && ar.currentline > 0) {
            label = std::string("##pgst_imgbtn_") + ar.short_src + ":" + std::to_string(ar.currentline);
        } else {
            label = "##pgst_imgbtn_default";
        }
    }
    const bool clicked = ImGui::ImageButton(label.c_str(), ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(LuaTextureCurrentSrv(tex)))), ImVec2(w, h));
    lua_pushboolean(L, clicked ? 1 : 0);
    return 1;
}

int LuaUIDrawImage(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.draw_image: invalid image id");
    const float x = static_cast<float>(luaL_checknumber(L, 2));
    const float y = static_cast<float>(luaL_checknumber(L, 3));
    const float w = static_cast<float>(luaL_checknumber(L, 4));
    const float h = static_cast<float>(luaL_checknumber(L, 5));
    const float r = static_cast<float>(luaL_optnumber(L, 6, 1.0));
    const float g = static_cast<float>(luaL_optnumber(L, 7, 1.0));
    const float b = static_cast<float>(luaL_optnumber(L, 8, 1.0));
    const float a = static_cast<float>(luaL_optnumber(L, 9, 1.0));
    const float rounding = static_cast<float>(luaL_optnumber(L, 10, 0.0));
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(x, y), p2(x + w, y + h);
    const ImTextureRef texRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(LuaTextureCurrentSrv(tex))));
    if (rounding > 0.0f) dl->AddImageRounded(texRef, p1, p2, ImVec2(0, 0), ImVec2(1, 1), col, rounding);
    else dl->AddImage(texRef, p1, p2, ImVec2(0, 0), ImVec2(1, 1), col);
    return 0;
}

int LuaUIDrawImageUV(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.draw_image_uv: invalid image id");
    const float x = static_cast<float>(luaL_checknumber(L, 2));
    const float y = static_cast<float>(luaL_checknumber(L, 3));
    const float w = static_cast<float>(luaL_checknumber(L, 4));
    const float h = static_cast<float>(luaL_checknumber(L, 5));
    const float u0 = static_cast<float>(luaL_checknumber(L, 6));
    const float v0 = static_cast<float>(luaL_checknumber(L, 7));
    const float u1 = static_cast<float>(luaL_checknumber(L, 8));
    const float v1 = static_cast<float>(luaL_checknumber(L, 9));
    const float r = static_cast<float>(luaL_optnumber(L, 10, 1.0));
    const float g = static_cast<float>(luaL_optnumber(L, 11, 1.0));
    const float b = static_cast<float>(luaL_optnumber(L, 12, 1.0));
    const float a = static_cast<float>(luaL_optnumber(L, 13, 1.0));
    const float rounding = static_cast<float>(luaL_optnumber(L, 14, 0.0));
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(x, y), p2(x + w, y + h);
    const ImTextureRef texRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(LuaTextureCurrentSrv(tex))));
    if (rounding > 0.0f) dl->AddImageRounded(texRef, p1, p2, ImVec2(u0, v0), ImVec2(u1, v1), col, rounding);
    else dl->AddImage(texRef, p1, p2, ImVec2(u0, v0), ImVec2(u1, v1), col);
    return 0;
}

// v0.31.2: perspective-correct image quad. A square->quad homography maps a
// subdivided UV grid to screen; each tiny cell is an AddImageQuad (two triangles).
// Subdivision fixes ImDrawList's affine-only interpolation of a four-vertex quad.
struct LuaQuadHomography {
    double a = 0, b = 0, c = 0, d = 0, e = 0, f = 0, g = 0, h = 0;
    bool valid = false;
};

LuaQuadHomography LuaMakeQuadHomography(const ImVec2 p[4]) {
    LuaQuadHomography H;
    const double x0 = p[0].x, y0 = p[0].y, x1 = p[1].x, y1 = p[1].y;
    const double x2 = p[2].x, y2 = p[2].y, x3 = p[3].x, y3 = p[3].y;
    const double dx1 = x1 - x2, dx2 = x3 - x2, dx3 = x0 - x1 + x2 - x3;
    const double dy1 = y1 - y2, dy2 = y3 - y2, dy3 = y0 - y1 + y2 - y3;
    const double den = dx1 * dy2 - dx2 * dy1;
    if (std::fabs(den) < 1e-12) return H;
    H.g = (dx3 * dy2 - dx2 * dy3) / den;
    H.h = (dx1 * dy3 - dx3 * dy1) / den;
    H.a = x1 - x0 + H.g * x1;
    H.b = x3 - x0 + H.h * x3;
    H.c = x0;
    H.d = y1 - y0 + H.g * y1;
    H.e = y3 - y0 + H.h * y3;
    H.f = y0;
    H.valid = true;
    return H;
}

ImVec2 LuaQuadMap(const LuaQuadHomography& H, float u, float v) {
    const double den = H.g * u + H.h * v + 1.0;
    return ImVec2(static_cast<float>((H.a * u + H.b * v + H.c) / den),
                  static_cast<float>((H.d * u + H.e * v + H.f) / den));
}

void LuaDrawImageQuadSubdiv(ImDrawList* dl, ImTextureRef tex, const ImVec2 p[4],
                            float u0, float v0, float u1, float v1, ImU32 col, int subdiv) {
    const LuaQuadHomography H = LuaMakeQuadHomography(p);
    if (!H.valid || subdiv <= 1) {
        dl->AddImageQuad(tex, p[0], p[1], p[2], p[3],
                         ImVec2(u0, v0), ImVec2(u1, v0), ImVec2(u1, v1), ImVec2(u0, v1), col);
        return;
    }
    subdiv = std::clamp(subdiv, 1, 32);
    for (int j = 0; j < subdiv; ++j) {
        for (int i = 0; i < subdiv; ++i) {
            const float ua = static_cast<float>(i) / subdiv, ub = static_cast<float>(i + 1) / subdiv;
            const float va = static_cast<float>(j) / subdiv, vb = static_cast<float>(j + 1) / subdiv;
            const ImVec2 pa = LuaQuadMap(H, ua, va), pb = LuaQuadMap(H, ub, va);
            const ImVec2 pc = LuaQuadMap(H, ub, vb), pd = LuaQuadMap(H, ua, vb);
            auto U = [&](float t) { return u0 + (u1 - u0) * t; };
            auto V = [&](float t) { return v0 + (v1 - v0) * t; };
            dl->AddImageQuad(tex, pa, pb, pc, pd,
                             ImVec2(U(ua), V(va)), ImVec2(U(ub), V(va)),
                             ImVec2(U(ub), V(vb)), ImVec2(U(ua), V(vb)), col);
        }
    }
}

int LuaUIDrawImageQuad(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.draw_image_quad: invalid image id");
    ImVec2 p[4];
    for (int i = 0; i < 4; ++i) {
        p[i].x = static_cast<float>(luaL_checknumber(L, 2 + i * 2));
        p[i].y = static_cast<float>(luaL_checknumber(L, 3 + i * 2));
    }
    const float r = static_cast<float>(luaL_optnumber(L, 10, 1.0));
    const float g = static_cast<float>(luaL_optnumber(L, 11, 1.0));
    const float b = static_cast<float>(luaL_optnumber(L, 12, 1.0));
    const float a = static_cast<float>(luaL_optnumber(L, 13, 1.0));
    const float u0 = static_cast<float>(luaL_optnumber(L, 14, 0.0));
    const float v0 = static_cast<float>(luaL_optnumber(L, 15, 0.0));
    const float u1 = static_cast<float>(luaL_optnumber(L, 16, 1.0));
    const float v1 = static_cast<float>(luaL_optnumber(L, 17, 1.0));
    const int subdiv = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 18, 8), 1, 32));
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a));
    const ImTextureRef texRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(LuaTextureCurrentSrv(tex))));
    LuaDrawImageQuadSubdiv(ImGui::GetWindowDrawList(), texRef, p, u0, v0, u1, v1, col, subdiv);
    return 0;
}

int LuaUIProjectWorld(lua_State* L) {
    const double x = luaL_checknumber(L, 1);
    const double y = luaL_checknumber(L, 2);
    const double z = luaL_checknumber(L, 3);
    uintptr_t pc = FindEspPlayerController();
    uintptr_t fn = pc ? FindGlassFunction(pc, "ProjectWorldLocationToScreen") : 0;
    float sx = 0, sy = 0;
    if (fn && EspProjectWorld(pc, fn, x, y, z, sx, sy)) {
        lua_pushnumber(L, sx); lua_pushnumber(L, sy); lua_pushboolean(L, 1);
        return 3;
    }
    lua_pushnil(L);
    return 1;
}

int LuaUIDrawImage3D(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.draw_image_3d: invalid image id");
    const double cx = luaL_checknumber(L, 2), cy = luaL_checknumber(L, 3), cz = luaL_checknumber(L, 4);
    const double w = luaL_checknumber(L, 5), h = luaL_checknumber(L, 6);
    const double yaw = luaL_optnumber(L, 7, 0.0) * (3.14159265358979323846 / 180.0);
    const double pitch = luaL_optnumber(L, 8, 0.0) * (3.14159265358979323846 / 180.0);
    const double roll = luaL_optnumber(L, 9, 0.0) * (3.14159265358979323846 / 180.0);
    const float r = static_cast<float>(luaL_optnumber(L, 10, 1.0));
    const float g = static_cast<float>(luaL_optnumber(L, 11, 1.0));
    const float b = static_cast<float>(luaL_optnumber(L, 12, 1.0));
    const float a = static_cast<float>(luaL_optnumber(L, 13, 1.0));
    const float u0 = static_cast<float>(luaL_optnumber(L, 14, 0.0));
    const float v0 = static_cast<float>(luaL_optnumber(L, 15, 0.0));
    const float u1 = static_cast<float>(luaL_optnumber(L, 16, 1.0));
    const float v1 = static_cast<float>(luaL_optnumber(L, 17, 1.0));
    const int subdiv = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 18, 8), 1, 32));
    uintptr_t pc = FindEspPlayerController();
    uintptr_t fn = pc ? FindGlassFunction(pc, "ProjectWorldLocationToScreen") : 0;
    if (!fn) { lua_pushboolean(L, 0); return 1; }
    const double cyaw = std::cos(yaw), syaw = std::sin(yaw);
    const double cpitch = std::cos(pitch), spitch = std::sin(pitch);
    const double croll = std::cos(roll), sroll = std::sin(roll);
    ImVec2 p[4];
    const double uv[4][2] = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
    for (int i = 0; i < 4; ++i) {
        double lx = (uv[i][0] - 0.5) * w;   // local +X: image right
        double lz = (0.5 - uv[i][1]) * h;   // local +Z: image up
        // Roll around local X (image plane), pitch around Y, yaw around Z.
        double ry = -lz * sroll, rz = lz * croll;
        double px = lx * cpitch + rz * spitch, pz = -lx * spitch + rz * cpitch;
        double qx = px * cyaw - ry * syaw, qy = px * syaw + ry * cyaw;
        float sx = 0, sy = 0;
        if (!EspProjectWorld(pc, fn, cx + qx, cy + qy, cz + pz, sx, sy)) {
            lua_pushboolean(L, 0); return 1;
        }
        p[i] = ImVec2(sx, sy);
    }
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a));
    const ImTextureRef texRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(LuaTextureCurrentSrv(tex))));
    LuaDrawImageQuadSubdiv(ImGui::GetWindowDrawList(), texRef, p, u0, v0, u1, v1, col, subdiv);
    lua_pushboolean(L, 1);
    return 1;
}

int LuaUIDrawImageSliced(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.draw_image_sliced: invalid image id");
    const float x = static_cast<float>(luaL_checknumber(L, 2));
    const float y = static_cast<float>(luaL_checknumber(L, 3));
    const float w = static_cast<float>(luaL_checknumber(L, 4));
    const float h = static_cast<float>(luaL_checknumber(L, 5));
    if (w <= 0.0f || h <= 0.0f) return 0;
    const float W = static_cast<float>(std::max(1, tex->width));
    const float H = static_cast<float>(std::max(1, tex->height));
    const float bl = std::clamp(static_cast<float>(luaL_optnumber(L, 6, 0.0)), 0.0f, W);
    const float br = std::clamp(static_cast<float>(luaL_optnumber(L, 7, 0.0)), 0.0f, W - bl);
    const float bt = std::clamp(static_cast<float>(luaL_optnumber(L, 8, 0.0)), 0.0f, H);
    const float bb = std::clamp(static_cast<float>(luaL_optnumber(L, 9, 0.0)), 0.0f, H - bt);
    const float r = static_cast<float>(luaL_optnumber(L, 10, 1.0));
    const float g = static_cast<float>(luaL_optnumber(L, 11, 1.0));
    const float b = static_cast<float>(luaL_optnumber(L, 12, 1.0));
    const float a = static_cast<float>(luaL_optnumber(L, 13, 1.0));
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a));
    const float dlft = std::min(bl, w);
    const float drgt = std::min(br, w - dlft);
    const float dtop = std::min(bt, h);
    const float dbot = std::min(bb, h - dtop);
    const float sx[4] = {0.0f, bl, W - br, W};
    const float sy[4] = {0.0f, bt, H - bb, H};
    const float dx[4] = {x, x + dlft, x + w - drgt, x + w};
    const float dy[4] = {y, y + dtop, y + h - dbot, y + h};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImTextureRef texRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(LuaTextureCurrentSrv(tex))));
    for (int row = 0; row < 3; ++row) {
        for (int cidx = 0; cidx < 3; ++cidx) {
            if (dx[cidx + 1] <= dx[cidx] || dy[row + 1] <= dy[row]) continue;
            if (sx[cidx + 1] <= sx[cidx] || sy[row + 1] <= sy[row]) continue;
            dl->AddImage(texRef, ImVec2(dx[cidx], dy[row]), ImVec2(dx[cidx + 1], dy[row + 1]),
                         ImVec2(sx[cidx] / W, sy[row] / H), ImVec2(sx[cidx + 1] / W, sy[row + 1] / H), col);
        }
    }
    return 0;
}

int LuaUIGifFrameCount(lua_State* L) {
    LuaTexture* tex = LuaGetTexture(L, 1);
    if (!tex) return luaL_error(L, "ui.gif_frame_count: invalid image id");
    lua_pushinteger(L, static_cast<lua_Integer>(tex->frames.size()));
    return 1;
}

int LuaUIStyleColorIndex(const char* name) {
    if (!name) return -1;
    struct Entry { const char* name; ImGuiCol value; };
    static const Entry entries[] = {
        {"Text", ImGuiCol_Text}, {"TextDisabled", ImGuiCol_TextDisabled},
        {"WindowBg", ImGuiCol_WindowBg}, {"ChildBg", ImGuiCol_ChildBg}, {"PopupBg", ImGuiCol_PopupBg},
        {"Border", ImGuiCol_Border}, {"FrameBg", ImGuiCol_FrameBg}, {"FrameBgHovered", ImGuiCol_FrameBgHovered},
        {"FrameBgActive", ImGuiCol_FrameBgActive}, {"TitleBg", ImGuiCol_TitleBg},
        {"TitleBgActive", ImGuiCol_TitleBgActive}, {"TitleBgCollapsed", ImGuiCol_TitleBgCollapsed},
        {"MenuBarBg", ImGuiCol_MenuBarBg}, {"ScrollbarBg", ImGuiCol_ScrollbarBg},
        {"ScrollbarGrab", ImGuiCol_ScrollbarGrab}, {"ScrollbarGrabHovered", ImGuiCol_ScrollbarGrabHovered},
        {"ScrollbarGrabActive", ImGuiCol_ScrollbarGrabActive}, {"CheckMark", ImGuiCol_CheckMark},
        {"SliderGrab", ImGuiCol_SliderGrab}, {"SliderGrabActive", ImGuiCol_SliderGrabActive},
        {"Button", ImGuiCol_Button}, {"ButtonHovered", ImGuiCol_ButtonHovered}, {"ButtonActive", ImGuiCol_ButtonActive},
        {"Header", ImGuiCol_Header}, {"HeaderHovered", ImGuiCol_HeaderHovered}, {"HeaderActive", ImGuiCol_HeaderActive},
        {"Separator", ImGuiCol_Separator}, {"SeparatorHovered", ImGuiCol_SeparatorHovered}, {"SeparatorActive", ImGuiCol_SeparatorActive},
        {"ResizeGrip", ImGuiCol_ResizeGrip}, {"Tab", ImGuiCol_Tab}, {"TabHovered", ImGuiCol_TabHovered},
        {"TabSelected", ImGuiCol_TabSelected}, {"TabDimmed", ImGuiCol_TabDimmed}, {"TabDimmedSelected", ImGuiCol_TabDimmedSelected},
        {"TableHeaderBg", ImGuiCol_TableHeaderBg}, {"TableBorderStrong", ImGuiCol_TableBorderStrong},
        {"TableBorderLight", ImGuiCol_TableBorderLight}, {"TableRowBg", ImGuiCol_TableRowBg}, {"TableRowBgAlt", ImGuiCol_TableRowBgAlt},
        {"TextSelectedBg", ImGuiCol_TextSelectedBg}, {"PlotLines", ImGuiCol_PlotLines}, {"PlotHistogram", ImGuiCol_PlotHistogram},
        {"ModalWindowDimBg", ImGuiCol_ModalWindowDimBg}, {"NavCursor", ImGuiCol_NavCursor},
        {nullptr, 0}
    };
    for (const Entry* e = entries; e->name; ++e) if (_stricmp(name, e->name) == 0) return static_cast<int>(e->value);
    return -1;
}

int LuaUIStyleColor(lua_State* L) {
    int index = -1;
    if (lua_isinteger(L, 1)) index = static_cast<int>(lua_tointeger(L, 1));
    else {
        const char* name = luaL_checkstring(L, 1);
        index = LuaUIStyleColorIndex(name);
        if (index < 0) return luaL_error(L, "ui.style_color: unknown color '%s'", name);
    }
    if (index < 0 || index >= ImGuiCol_COUNT) return luaL_error(L, "ui.style_color: index out of range");
    const ImVec4 col(static_cast<float>(luaL_checknumber(L, 2)), static_cast<float>(luaL_checknumber(L, 3)),
                     static_cast<float>(luaL_checknumber(L, 4)), static_cast<float>(luaL_optnumber(L, 5, 1.0)));
    ImGui::GetStyle().Colors[index] = col;
    return 0;
}

int LuaUIStyleVar(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    ImGuiStyle& s = ImGui::GetStyle();
    struct VecEntry { const char* name; ImVec2 ImGuiStyle::* field; };
    static const VecEntry vecs[] = {
        {"WindowPadding", &ImGuiStyle::WindowPadding},
        {"WindowMinSize", &ImGuiStyle::WindowMinSize},
        {"WindowTitleAlign", &ImGuiStyle::WindowTitleAlign},
        {"FramePadding", &ImGuiStyle::FramePadding},
        {"ItemSpacing", &ImGuiStyle::ItemSpacing},
        {"ItemInnerSpacing", &ImGuiStyle::ItemInnerSpacing},
        {"CellPadding", &ImGuiStyle::CellPadding},
        {"TouchExtraPadding", &ImGuiStyle::TouchExtraPadding},
        {"TableAngledHeadersTextAlign", &ImGuiStyle::TableAngledHeadersTextAlign},
        {"ButtonTextAlign", &ImGuiStyle::ButtonTextAlign},
        {"SelectableTextAlign", &ImGuiStyle::SelectableTextAlign},
        {"SeparatorTextAlign", &ImGuiStyle::SeparatorTextAlign},
        {"SeparatorTextPadding", &ImGuiStyle::SeparatorTextPadding},
        {"DisplayWindowPadding", &ImGuiStyle::DisplayWindowPadding},
        {"DisplaySafeAreaPadding", &ImGuiStyle::DisplaySafeAreaPadding},
        {"SymbolArrowSizeFactor", &ImGuiStyle::SymbolArrowSizeFactor},
        {nullptr, nullptr}
    };
    for (const VecEntry* e = vecs; e->name; ++e) {
        if (strcmp(name, e->name) != 0) continue;
        float x = 0.0f, y = 0.0f;
        if (lua_istable(L, 2)) {
            lua_rawgeti(L, 2, 1);
            if (lua_isnumber(L, -1)) x = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            lua_rawgeti(L, 2, 2);
            if (lua_isnumber(L, -1)) y = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            lua_getfield(L, 2, "x");
            if (lua_isnumber(L, -1)) x = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
            lua_getfield(L, 2, "y");
            if (lua_isnumber(L, -1)) y = static_cast<float>(lua_tonumber(L, -1));
            lua_pop(L, 1);
        } else {
            x = static_cast<float>(luaL_checknumber(L, 2));
            y = static_cast<float>(luaL_optnumber(L, 3, x));
        }
        s.*(e->field) = ImVec2(x, y);
        return 0;
    }
    const float v = static_cast<float>(luaL_checknumber(L, 2));
    struct ScalarEntry { const char* name; float ImGuiStyle::* field; };
    static const ScalarEntry scalars[] = {
        {"Alpha", &ImGuiStyle::Alpha}, {"DisabledAlpha", &ImGuiStyle::DisabledAlpha},
        {"WindowRounding", &ImGuiStyle::WindowRounding}, {"WindowBorderSize", &ImGuiStyle::WindowBorderSize},
        {"WindowBorderHoverPadding", &ImGuiStyle::WindowBorderHoverPadding},
        {"ChildRounding", &ImGuiStyle::ChildRounding}, {"ChildBorderSize", &ImGuiStyle::ChildBorderSize},
        {"PopupRounding", &ImGuiStyle::PopupRounding}, {"PopupBorderSize", &ImGuiStyle::PopupBorderSize},
        {"FrameRounding", &ImGuiStyle::FrameRounding}, {"FrameBorderSize", &ImGuiStyle::FrameBorderSize},
        {"IndentSpacing", &ImGuiStyle::IndentSpacing}, {"ColumnsMinSpacing", &ImGuiStyle::ColumnsMinSpacing},
        {"ScrollbarSize", &ImGuiStyle::ScrollbarSize}, {"ScrollbarRounding", &ImGuiStyle::ScrollbarRounding},
        {"ScrollbarPadding", &ImGuiStyle::ScrollbarPadding}, {"GrabMinSize", &ImGuiStyle::GrabMinSize},
        {"GrabRounding", &ImGuiStyle::GrabRounding}, {"LogSliderDeadzone", &ImGuiStyle::LogSliderDeadzone},
        {"ImageRounding", &ImGuiStyle::ImageRounding}, {"ImageBorderSize", &ImGuiStyle::ImageBorderSize},
        {"TabRounding", &ImGuiStyle::TabRounding}, {"TabBorderSize", &ImGuiStyle::TabBorderSize},
        {"TabMinWidthBase", &ImGuiStyle::TabMinWidthBase}, {"TabMinWidthShrink", &ImGuiStyle::TabMinWidthShrink},
        {"TabCloseButtonMinWidthSelected", &ImGuiStyle::TabCloseButtonMinWidthSelected},
        {"TabCloseButtonMinWidthUnselected", &ImGuiStyle::TabCloseButtonMinWidthUnselected},
        {"TabBarBorderSize", &ImGuiStyle::TabBarBorderSize}, {"TabBarOverlineSize", &ImGuiStyle::TabBarOverlineSize},
        {"TableAngledHeadersAngle", &ImGuiStyle::TableAngledHeadersAngle},
        {"TreeLinesSize", &ImGuiStyle::TreeLinesSize}, {"TreeLinesRounding", &ImGuiStyle::TreeLinesRounding},
        {"MenuItemRounding", &ImGuiStyle::MenuItemRounding}, {"SelectableRounding", &ImGuiStyle::SelectableRounding},
        {"DragDropTargetRounding", &ImGuiStyle::DragDropTargetRounding},
        {"DragDropTargetBorderSize", &ImGuiStyle::DragDropTargetBorderSize},
        {"DragDropTargetPadding", &ImGuiStyle::DragDropTargetPadding},
        {"ColorMarkerSize", &ImGuiStyle::ColorMarkerSize},
        {"InputTextCursorSize", &ImGuiStyle::InputTextCursorSize},
        {"SeparatorSize", &ImGuiStyle::SeparatorSize},
        {"SeparatorTextBorderSize", &ImGuiStyle::SeparatorTextBorderSize},
        {"MouseCursorScale", &ImGuiStyle::MouseCursorScale},
        {"SymbolArrowThicknessFactor", &ImGuiStyle::SymbolArrowThicknessFactor},
        {"CurveTessellationMaxError", &ImGuiStyle::CurveTessellationMaxError},
        {"CircleTessellationMaxError", &ImGuiStyle::CircleTessellationMaxError},
        {nullptr, nullptr}
    };
    for (const ScalarEntry* e = scalars; e->name; ++e) {
        if (strcmp(name, e->name) == 0) { s.*(e->field) = v; return 0; }
    }
    return luaL_error(L, "ui.style_var: unknown style var '%s'", name);
}

// ---------- v0.30.0: Media Foundation video + waveOut audio (ui.load_video / ui.video*) ----------
struct LuaVideo {
    std::string key;
    std::wstring path;
    Microsoft::WRL::ComPtr<IMFSourceReader> videoReader;
    Microsoft::WRL::ComPtr<IMFSourceReader> audioReader;
    int width = 0;
    int height = 0;
    int stride = 0;
    int texWidth = 0;
    int texHeight = 0;
    int downscale = 1;
    double frameMs = 1000.0 / 30.0;
    double durationSec = 0.0;
    double nextDueMs = 0.0;
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    bool hasFrame = false;
    bool playing = false;
    bool loop = true;
    bool eof = false;
    bool paused = false;
    ULONGLONG pausedAtMs = 0;
    double lastTimestampSec = 0.0;
    bool pitchLogged = false;
    bool closed = false;
    // v0.31.7: ui.load_audio() entries are audio-only (no video texture/frames).
    // They share this table and the video_* / audio_* control family with ui.load_video().
    bool audioOnly = false;
    // Audio-only seek offset (PCM byte offset). Always block-aligned. Video entries leave it 0.
    size_t audioOffsetBytes = 0;
    lua_State* owner = nullptr;
    std::vector<unsigned char> pcm;
    WAVEFORMATEX wfx{};
    HWAVEOUT waveOut = nullptr;
    WAVEHDR waveHdr{};
    bool wavePrepared = false;
    bool hasAudio = false;
};
std::vector<std::unique_ptr<LuaVideo>> g_luaVideos;

bool LuaMfEnsureStarted() {
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, []() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr != S_OK && hr != S_FALSE && hr != RPC_E_CHANGED_MODE) {
            Log("MEDIA: CoInitializeEx hr=0x%08lX", static_cast<unsigned long>(hr));
        }
        hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
        ok = SUCCEEDED(hr);
        Log("MEDIA: MFStartup hr=0x%08lX ok=%d", static_cast<unsigned long>(hr), ok ? 1 : 0);
    });
    return ok;
}

bool LuaOpenVideoReader(const std::wstring& path, Microsoft::WRL::ComPtr<IMFSourceReader>& reader,
                        int& width, int& height, int& stride, double& frameMs, double& durationSec,
                        int maxDim, std::string& error) {
    using Microsoft::WRL::ComPtr;
    HRESULT hr = S_OK;
    ComPtr<IMFAttributes> attrs;
    hr = MFCreateAttributes(attrs.GetAddressOf(), 1);
    if (FAILED(hr)) { error = "MFCreateAttributes failed"; return false; }
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    hr = MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), reader.GetAddressOf());
    if (FAILED(hr)) {
        char b[96]; std::snprintf(b, sizeof(b), "MFCreateSourceReaderFromURL hr=0x%08lX", static_cast<unsigned long>(hr));
        error = b; return false;
    }
    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    hr = reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    if (FAILED(hr)) { error = "no video stream"; return false; }
    ComPtr<IMFMediaType> wanted;
    hr = MFCreateMediaType(wanted.GetAddressOf());
    if (FAILED(hr)) { error = "MFCreateMediaType failed"; return false; }
    wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    // v0.30.3: request NV12, NOT RGB32. Benchmark: a 1080p H264 -> RGB32 via the
    // SourceReader video processor took ~31.7 ms/frame (31.5 fps max, and that is
    // before upload), while NV12 ReadSample+contiguous-buffer cost only ~3.8 ms/frame
    // (>400 fps). The bottleneck was the software colour conversion MFT, not H264.
    // We do a fast integer NV12->BGRA conversion ourselves in LuaVideoDecodeFrame.
    (void)maxDim;
    wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, wanted.Get());
    if (FAILED(hr)) { error = "SetCurrentMediaType(NV12) failed"; return false; }
    ComPtr<IMFMediaType> actual;
    hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, actual.GetAddressOf());
    if (FAILED(hr)) { error = "GetCurrentMediaType failed"; return false; }
    UINT32 w = 0, h = 0;
    if (FAILED(MFGetAttributeSize(actual.Get(), MF_MT_FRAME_SIZE, &w, &h)) || w == 0 || h == 0 || w > 8192 || h > 8192) {
        error = "invalid frame size"; return false;
    }
    width = static_cast<int>(w); height = static_cast<int>(h);
    UINT32 num = 0, den = 0;
    if (SUCCEEDED(MFGetAttributeRatio(actual.Get(), MF_MT_FRAME_RATE, &num, &den)) && num != 0 && den != 0) {
        const double fps = static_cast<double>(num) / static_cast<double>(den);
        if (fps > 1.0 && fps < 240.0) frameMs = 1000.0 / fps;
    }
    INT32 st = static_cast<INT32>(width);
    UINT32 attrStride = 0;
    if (SUCCEEDED(actual->GetUINT32(MF_MT_DEFAULT_STRIDE, &attrStride))) st = static_cast<INT32>(attrStride);
    if (st < width) st = width;
    stride = st;
    PROPVARIANT var{};
    if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &var))) {
        if (var.vt == VT_UI8) durationSec = static_cast<double>(var.uhVal.QuadPart) / 10000000.0;
        else if (var.vt == VT_I8) durationSec = static_cast<double>(var.hVal.QuadPart) / 10000000.0;
    }
    PropVariantClear(&var);
    Log("MEDIA: video reader %dx%d NV12 reportedStride=%d frameMs=%.3f duration=%.2fs", width, height, stride, frameMs, durationSec);
    return true;
}

bool LuaOpenAudioReader(LuaVideo& v, std::string& error) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IMFSourceReader> reader;
    HRESULT hr = MFCreateSourceReaderFromURL(v.path.c_str(), nullptr, reader.GetAddressOf());
    if (FAILED(hr)) { error = "audio source reader failed"; return false; }
    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    hr = reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (FAILED(hr)) { error = "no audio stream"; return false; }
    ComPtr<IMFMediaType> wanted;
    if (FAILED(MFCreateMediaType(wanted.GetAddressOf()))) { error = "audio type alloc"; return false; }
    wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    hr = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, wanted.Get());
    if (FAILED(hr)) { error = "PCM audio media type unsupported"; return false; }
    ComPtr<IMFMediaType> actual;
    hr = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, actual.GetAddressOf());
    if (FAILED(hr)) { error = "audio GetCurrentMediaType failed"; return false; }
    UINT32 channels = 0, rate = 0, bits = 0;
    actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
    actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    actual->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
    if (channels == 0 || rate == 0 || bits != 16) {
        char b[128]; std::snprintf(b, sizeof(b), "unsupported PCM format ch=%u rate=%u bits=%u", channels, rate, bits);
        error = b; return false;
    }
    WAVEFORMATEX& w = v.wfx;
    ZeroMemory(&w, sizeof(w));
    w.wFormatTag = WAVE_FORMAT_PCM;
    w.nChannels = static_cast<WORD>(channels);
    w.nSamplesPerSec = rate;
    w.wBitsPerSample = static_cast<WORD>(bits);
    w.nBlockAlign = static_cast<WORD>(channels * bits / 8);
    w.nAvgBytesPerSec = rate * w.nBlockAlign;
    w.cbSize = 0;
    for (;;) {
        DWORD idx = 0, flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        hr = reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &idx, &flags, &ts, sample.GetAddressOf());
        if (FAILED(hr)) { error = "audio ReadSample failed"; return false; }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buf;
        if (FAILED(sample->ConvertToContiguousBuffer(buf.GetAddressOf()))) continue;
        BYTE* data = nullptr;
        DWORD len = 0;
        if (FAILED(buf->Lock(&data, nullptr, &len))) continue;
        if (len > 0) v.pcm.insert(v.pcm.end(), data, data + len);
        buf->Unlock();
    }
    if (v.pcm.empty()) { error = "audio PCM is empty"; return false; }
    v.audioReader = reader;
    v.hasAudio = true;
    Log("MEDIA: audio PCM channels=%u rate=%u bits=%u bytes=%zu dur=%.2fs",
        channels, rate, bits, v.pcm.size(),
        static_cast<double>(v.pcm.size()) / static_cast<double>(std::max<DWORD>(1, w.nAvgBytesPerSec)));
    return true;
}

bool LuaVideoCreateTexture(LuaVideo& v, std::string& error) {
    using Microsoft::WRL::ComPtr;
    if (!g_d3dDevice) { error = "d3d device not ready"; return false; }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(v.texWidth > 0 ? v.texWidth : v.width);
    desc.Height = static_cast<UINT>(v.texHeight > 0 ? v.texHeight : v.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ComPtr<ID3D11Texture2D> tex;
    HRESULT hr = g_d3dDevice->CreateTexture2D(&desc, nullptr, tex.GetAddressOf());
    if (FAILED(hr)) { error = "video CreateTexture2D failed"; return false; }
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;
    ComPtr<ID3D11ShaderResourceView> srv;
    hr = g_d3dDevice->CreateShaderResourceView(tex.Get(), &srvDesc, srv.GetAddressOf());
    if (FAILED(hr)) { error = "video CreateShaderResourceView failed"; return false; }
    v.tex = tex.Detach();
    v.srv = srv.Detach();
    return true;
}

bool LuaVideoDecodeFrame(LuaVideo& v) {
    using Microsoft::WRL::ComPtr;
    if (!v.videoReader) return false;
    for (int attempt = 0; attempt < 4; ++attempt) {
        DWORD idx = 0, flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        const HRESULT hr = v.videoReader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                                                     &idx, &flags, &ts, sample.GetAddressOf());
        if (FAILED(hr)) { Log("MEDIA: video ReadSample hr=0x%08lX", static_cast<unsigned long>(hr)); v.eof = true; return false; }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) { v.eof = true; return false; }
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buf;
        if (FAILED(sample->ConvertToContiguousBuffer(buf.GetAddressOf()))) continue;
        BYTE* data = nullptr;
        DWORD len = 0;
        if (FAILED(buf->Lock(&data, nullptr, &len))) continue;
        // NV12: Y plane is pitch*rows bytes; UV plane follows. The decoder pads
        // both dimensions (1918x1078 -> pitch 1920, rows 1088; 640x360 -> pitch
        // 640, rows 368) while MF_MT_DEFAULT_STRIDE only reports the visible width.
        // Recover the real pitch/rows from the contiguous buffer length.
        int pitch = v.width;
        int rows = v.height;
        if (len > 0) {
            const uint64_t minBytes = static_cast<uint64_t>(v.width) * static_cast<uint64_t>(v.height) * 3ull / 2ull;
            if (len >= minBytes) {
                for (int cand = v.width; cand <= v.width + 4096; cand += 2) {
                    const uint64_t denom = static_cast<uint64_t>(cand) * 3ull;
                    const uint64_t num = static_cast<uint64_t>(len) * 2ull;
                    if (num % denom != 0) continue;
                    const uint64_t r = num / denom;
                    if (r >= static_cast<uint64_t>(v.height) && r <= static_cast<uint64_t>(v.height) + 64ull) {
                        pitch = cand;
                        rows = static_cast<int>(r);
                        break;
                    }
                }
            }
        }
        if (pitch < v.width) pitch = v.width;
        if (rows < v.height) rows = v.height;
        const size_t uvOffset = static_cast<size_t>(pitch) * static_cast<size_t>(rows);
        const size_t needed = uvOffset + static_cast<size_t>(pitch) * static_cast<size_t>((rows + 1) / 2);
        if (len == 0 || needed > len) {
            buf->Unlock();
            Log("MEDIA: NV12 buffer too small len=%lu needed=%zu (w=%d h=%d pitch=%d rows=%d)",
                static_cast<unsigned long>(len), needed, v.width, v.height, pitch, rows);
            return false;
        }
        if (!v.pitchLogged) {
            v.pitchLogged = true;
            Log("MEDIA: first frame NV12 pitch=%d rows=%d len=%lu reportedStride=%d",
                pitch, rows, static_cast<unsigned long>(len), v.stride);
        }
        D3D11_MAPPED_SUBRESOURCE map{};
        const HRESULT mhr = g_d3dContext->Map(v.tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &map);
        if (FAILED(mhr)) {
            buf->Unlock();
            Log("MEDIA: video Map hr=0x%08lX", static_cast<unsigned long>(mhr));
            return false;
        }
        const int ds = std::max(1, v.downscale);
        const int texW = std::max(1, v.texWidth > 0 ? v.texWidth : v.width);
        const int texH = std::max(1, v.texHeight > 0 ? v.texHeight : v.height);
        for (int y = 0; y < texH; ++y) {
            const int sy = std::min(v.height - 1, y * ds);
            const BYTE* yRow = data + static_cast<size_t>(sy) * static_cast<size_t>(pitch);
            const BYTE* uvRow = data + uvOffset + static_cast<size_t>(sy >> 1) * static_cast<size_t>(pitch);
            BYTE* dstRow = static_cast<BYTE*>(map.pData) + static_cast<size_t>(y) * map.RowPitch;
            for (int x = 0; x < texW; ++x) {
                const int sx = std::min(v.width - 1, x * ds);
                const int ux = std::max(0, std::min(sx & ~1, v.width - 2));
                const int Y = yRow[sx];
                const int U = static_cast<int>(uvRow[ux]) - 128;
                const int V = static_cast<int>(uvRow[ux + 1]) - 128;
                const int c = std::max(0, Y - 16);
                int r = (298 * c + 409 * V + 128) >> 8;
                int g = (298 * c - 100 * U - 208 * V + 128) >> 8;
                int b = (298 * c + 516 * U + 128) >> 8;
                r = std::clamp(r, 0, 255); g = std::clamp(g, 0, 255); b = std::clamp(b, 0, 255);
                // DXGI_FORMAT_B8G8R8A8_UNORM memory order: B,G,R,A (opaque).
                dstRow[x * 4 + 0] = static_cast<BYTE>(b);
                dstRow[x * 4 + 1] = static_cast<BYTE>(g);
                dstRow[x * 4 + 2] = static_cast<BYTE>(r);
                dstRow[x * 4 + 3] = 0xFF;
            }
        }
        g_d3dContext->Unmap(v.tex, 0);
        buf->Unlock();
        v.lastTimestampSec = static_cast<double>(ts) / 10000000.0;
        v.hasFrame = true;
        return true;
    }
    return false;
}

bool LuaVideoSeekToStart(LuaVideo& v) {
    if (!v.videoReader) return false;
    PROPVARIANT var{};
    var.vt = VT_I8;
    var.hVal.QuadPart = 0;
    const HRESULT hr = v.videoReader->SetCurrentPosition(GUID_NULL, var);
    if (FAILED(hr)) { Log("MEDIA: SetCurrentPosition hr=0x%08lX", static_cast<unsigned long>(hr)); return false; }
    v.eof = false;
    v.hasFrame = false;
    return LuaVideoDecodeFrame(v);
}

void LuaVideoStopAudio(LuaVideo& v) {
    if (!v.waveOut) return;
    waveOutReset(v.waveOut);
    if (v.wavePrepared) {
        waveOutUnprepareHeader(v.waveOut, &v.waveHdr, sizeof(WAVEHDR));
        v.wavePrepared = false;
    }
}

bool LuaVideoStartAudio(LuaVideo& v) {
    if (!v.hasAudio) return false;
    if (v.waveOut) {
        LuaVideoStopAudio(v);
    } else {
        const MMRESULT mr = waveOutOpen(&v.waveOut, WAVE_MAPPER, &v.wfx, 0, 0, CALLBACK_NULL);
        if (mr != MMSYSERR_NOERROR) {
            Log("MEDIA: waveOutOpen failed mmr=%u", static_cast<unsigned>(mr));
            v.hasAudio = false;
            return false;
        }
    }
    ZeroMemory(&v.waveHdr, sizeof(v.waveHdr));
    const size_t offset = v.audioOnly ? std::min(v.audioOffsetBytes, v.pcm.size()) : 0;
    v.waveHdr.lpData = reinterpret_cast<LPSTR>(v.pcm.data() + offset);
    v.waveHdr.dwBufferLength = static_cast<DWORD>(v.pcm.size() - offset);
    MMRESULT mr = waveOutPrepareHeader(v.waveOut, &v.waveHdr, sizeof(WAVEHDR));
    if (mr != MMSYSERR_NOERROR) { Log("MEDIA: waveOutPrepareHeader mmr=%u", static_cast<unsigned>(mr)); return false; }
    mr = waveOutWrite(v.waveOut, &v.waveHdr, sizeof(WAVEHDR));
    if (mr != MMSYSERR_NOERROR) { Log("MEDIA: waveOutWrite mmr=%u", static_cast<unsigned>(mr)); return false; }
    v.wavePrepared = true;
    return true;
}

void LuaVideoTick(LuaVideo& v) {
    if (!v.playing) return;
    if (v.audioOnly) {
        // Audio-only entries have no video frames to drive looping. waveOut marks
        // the WAVEHDR done after the whole PCM buffer has been played; restart it
        // here when loop is enabled. The Lua music box handles state changes.
        if (!v.waveOut) { v.playing = false; return; }
        if (v.waveHdr.dwFlags & WHDR_DONE) {
            if (v.loop) {
                // Seek only affects the current pass; the next loop starts at track start.
                v.audioOffsetBytes = 0;
                if (!LuaVideoStartAudio(v)) v.playing = false;
            } else {
                v.playing = false;
            }
        }
        return;
    }
    const double now = static_cast<double>(GetTickCount64());
    int guard = 0;
    while (v.playing && now >= v.nextDueMs && guard++ < 5) {
        if (!LuaVideoDecodeFrame(v)) {
            if (v.eof) {
                if (v.loop) {
                    if (!LuaVideoSeekToStart(v)) { v.playing = false; break; }
                    LuaVideoStartAudio(v);
                    v.nextDueMs = now + v.frameMs;
                    break;
                }
                v.playing = false;
                break;
            }
            break;
        }
        v.nextDueMs += v.frameMs;
    }
    if (v.playing && now > v.nextDueMs + v.frameMs * 8.0) v.nextDueMs = now + v.frameMs;
}

void LuaPollVideos() {
    if (g_gameHwnd && IsIconic(g_gameHwnd)) {
        for (size_t i = 0; i < g_luaVideos.size(); ++i) {
            LuaVideo* v = g_luaVideos[i].get();
            if (v && !v->closed && (v->playing || v->waveOut)) {
                v->playing = false;
                v->paused = false;
                LuaVideoStopAudio(*v);
                Log("MEDIA: stop video id=%zu (game window minimized)", i + 1);
            }
        }
        return;
    }
    for (auto& v : g_luaVideos) if (v) LuaVideoTick(*v);
}

void LuaReleaseVideo(LuaVideo& v) {
    if (v.waveOut) {
        LuaVideoStopAudio(v);
        waveOutClose(v.waveOut);
        v.waveOut = nullptr;
    }
    if (v.srv) { v.srv->Release(); v.srv = nullptr; }
    if (v.tex) { v.tex->Release(); v.tex = nullptr; }
    v.videoReader.Reset();
    v.audioReader.Reset();
    v.playing = false;
    v.paused = false;
    v.hasFrame = false;
    v.closed = true;
    v.owner = nullptr;
}

void LuaReleaseMedia() {
    for (auto& vp : g_luaVideos) {
        if (vp && !vp->closed) LuaReleaseVideo(*vp);
    }
    g_luaVideos.clear();
}

void LuaReleaseMediaForState(lua_State* state) {
    if (!state) return;
    for (size_t i = 0; i < g_luaVideos.size(); ++i) {
        LuaVideo* v = g_luaVideos[i].get();
        if (v && !v->closed && v->owner == state) {
            LuaReleaseVideo(*v);
            Log("MEDIA: release video id=%zu (lua state stopped)", i + 1);
        }
    }
}

LuaVideo* LuaVideoGet(lua_State* L, int index) {
    if (!lua_isinteger(L, index)) return nullptr;
    const lua_Integer id = lua_tointeger(L, index);
    if (id < 1 || static_cast<size_t>(id) > g_luaVideos.size()) return nullptr;
    LuaVideo* v = g_luaVideos[static_cast<size_t>(id) - 1].get();
    if (!v || v->closed) return nullptr;
    return v;
}

int LuaUILoadVideo(lua_State* L) {
    const char* utf8Path = luaL_checkstring(L, 1);
    if (!g_d3dDevice) { lua_pushnil(L); return 1; }
    const std::wstring wide = ConfigPathUtf8ToWide(utf8Path);
    if (wide.empty() || GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("LUA: load_video failed path=%s (file not found)", utf8Path);
        lua_pushnil(L); return 1;
    }
    int maxDim = 960;
    if (!lua_isnoneornil(L, 2)) maxDim = static_cast<int>(luaL_checkinteger(L, 2));
    if (maxDim < 0) maxDim = 0;
    if (maxDim > 8192) maxDim = 8192;
    const std::string key = std::string("video:") + utf8Path + "|" + std::to_string(maxDim);
    for (size_t i = 0; i < g_luaVideos.size(); ++i) {
        if (!g_luaVideos[i]->closed && g_luaVideos[i]->key == key) { lua_pushinteger(L, static_cast<lua_Integer>(i + 1)); return 1; }
    }
    if (!LuaMfEnsureStarted()) { Log("LUA: load_video MF not started"); lua_pushnil(L); return 1; }
    auto v = std::make_unique<LuaVideo>();
    v->key = key;
    v->path = wide;
    v->owner = L;
    std::string error;
    if (!LuaOpenVideoReader(v->path, v->videoReader, v->width, v->height, v->stride, v->frameMs, v->durationSec, maxDim, error)) {
        Log("LUA: load_video failed path=%s: %s", utf8Path, error.c_str());
        lua_pushnil(L); return 1;
    }
    v->texWidth = v->width;
    v->texHeight = v->height;
    if (maxDim > 0 && std::max(v->width, v->height) > maxDim) {
        while (std::max(v->width / v->downscale, v->height / v->downscale) > maxDim) v->downscale *= 2;
        v->texWidth = std::max(1, v->width / v->downscale);
        v->texHeight = std::max(1, v->height / v->downscale);
        Log("MEDIA: CPU colour-convert downscale x%d -> texture %dx%d (source %dx%d)",
            v->downscale, v->texWidth, v->texHeight, v->width, v->height);
    }
    if (!LuaVideoCreateTexture(*v, error)) {
        Log("LUA: load_video texture failed path=%s: %s", utf8Path, error.c_str());
        lua_pushnil(L); return 1;
    }
    error.clear();
    const ULONGLONG audioStart = GetTickCount64();
    if (!LuaOpenAudioReader(*v, error)) {
        Log("LUA: load_video audio unavailable path=%s: %s", utf8Path, error.c_str());
    } else {
        Log("LUA: load_video audio decoded in %llu ms", static_cast<unsigned long long>(GetTickCount64() - audioStart));
    }
    if (LuaVideoSeekToStart(*v)) v->hasFrame = true;
    const size_t id = g_luaVideos.size() + 1;
    Log("LUA: loaded video path=%s %dx%d stride=%d frameMs=%.2f dur=%.1fs audio=%d id=%zu",
        utf8Path, v->width, v->height, v->stride, v->frameMs, v->durationSec, v->hasAudio ? 1 : 0, id);
    g_luaVideos.push_back(std::move(v));
    lua_pushinteger(L, static_cast<lua_Integer>(id));
    return 1;
}

int LuaUIVideoPlay(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_play: invalid video id");
    LuaVideoStopAudio(*v);
    v->playing = false;
    v->paused = false;
    if (v->audioOnly) {
        // v0.31.8: ui.audio_play(id[, startSeconds]) starts from a PCM offset.
        double startSec = 0.0;
        if (!lua_isnoneornil(L, 2)) startSec = luaL_checknumber(L, 2);
        size_t offset = 0;
        if (startSec > 0.0 && v->wfx.nAvgBytesPerSec > 0 && !v->pcm.empty()) {
            const double bytes = startSec * static_cast<double>(v->wfx.nAvgBytesPerSec);
            if (bytes < static_cast<double>(v->pcm.size())) {
                offset = static_cast<size_t>(bytes);
                const size_t align = v->wfx.nBlockAlign > 0 ? v->wfx.nBlockAlign : 1;
                offset -= offset % align;
            }
        }
        v->audioOffsetBytes = offset;
        if (!LuaVideoStartAudio(*v)) { lua_pushboolean(L, 0); return 1; }
        v->playing = true;
        v->lastTimestampSec = 0.0;
        Log("MEDIA: audio-only play start=%.2fs offset=%zu/%zu loop=%d",
            startSec, offset, v->pcm.size(), v->loop ? 1 : 0);
        lua_pushboolean(L, 1);
        return 1;
    }
    if (!LuaVideoSeekToStart(*v)) { lua_pushboolean(L, 0); return 1; }
    v->playing = true;
    v->nextDueMs = static_cast<double>(GetTickCount64()) + v->frameMs;
    LuaVideoStartAudio(*v);
    lua_pushboolean(L, 1);
    return 1;
}

int LuaUIVideoStop(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_stop: invalid video id");
    v->playing = false;
    v->paused = false;
    LuaVideoStopAudio(*v);
    return 0;
}

// v0.31.8: seek audio-only playback while it is playing or paused. Restarts the
// waveOut buffer at the requested block-aligned PCM offset and keeps play/pause state.
int LuaUIVideoSeek(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.audio_seek: invalid audio id");
    if (!v->audioOnly) { lua_pushboolean(L, 0); return 1; }
    double sec = luaL_checknumber(L, 2);
    if (!(sec > 0.0)) sec = 0.0;
    if (!v->playing && !v->paused) { lua_pushboolean(L, 0); return 1; }
    size_t offset = 0;
    if (sec > 0.0 && v->wfx.nAvgBytesPerSec > 0 && !v->pcm.empty()) {
        const double bytes = sec * static_cast<double>(v->wfx.nAvgBytesPerSec);
        if (bytes < static_cast<double>(v->pcm.size())) {
            offset = static_cast<size_t>(bytes);
            const size_t align = v->wfx.nBlockAlign > 0 ? v->wfx.nBlockAlign : 1;
            offset -= offset % align;
        }
    }
    const bool wasPaused = v->paused;
    v->audioOffsetBytes = offset;
    LuaVideoStopAudio(*v);
    if (!LuaVideoStartAudio(*v)) {
        v->playing = false;
        v->paused = false;
        lua_pushboolean(L, 0);
        return 1;
    }
    if (wasPaused) {
        waveOutPause(v->waveOut);
        v->playing = false;
        v->paused = true;
    } else {
        v->playing = true;
        v->paused = false;
    }
    Log("MEDIA: audio-only seek start=%.2fs offset=%zu/%zu paused=%d",
        sec, offset, v->pcm.size(), wasPaused ? 1 : 0);
    lua_pushboolean(L, 1);
    return 1;
}

int LuaUIVideoPause(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_pause: invalid video id");
    if (!v->playing || v->paused) { lua_pushboolean(L, 0); return 1; }
    v->paused = true;
    v->playing = false;
    v->pausedAtMs = GetTickCount64();
    if (v->waveOut) waveOutPause(v->waveOut);
    lua_pushboolean(L, 1);
    return 1;
}

int LuaUIVideoResume(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_resume: invalid video id");
    if (!v->paused) { lua_pushboolean(L, 0); return 1; }
    const ULONGLONG now = GetTickCount64();
    if (now > v->pausedAtMs) v->nextDueMs += static_cast<double>(now - v->pausedAtMs);
    v->paused = false;
    v->playing = true;
    if (v->waveOut) waveOutRestart(v->waveOut);
    lua_pushboolean(L, 1);
    return 1;
}

int LuaUIVideoIsPaused(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_is_paused: invalid video id");
    lua_pushboolean(L, v->paused ? 1 : 0);
    return 1;
}

int LuaUIVideoTime(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_time: invalid video id");
    lua_pushnumber(L, v->lastTimestampSec);
    return 1;
}

int LuaUIVideoSetLoop(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_set_loop: invalid video id");
    v->loop = lua_toboolean(L, 2) != 0;
    return 0;
}

int LuaUIVideoIsPlaying(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_is_playing: invalid video id");
    lua_pushboolean(L, v->playing ? 1 : 0);
    return 1;
}

int LuaUIVideoDuration(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_duration: invalid video id");
    lua_pushnumber(L, v->durationSec);
    return 1;
}

int LuaUIVideoSize(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_size: invalid video id");
    lua_pushinteger(L, v->width);
    lua_pushinteger(L, v->height);
    return 2;
}

// v0.31.7: audio-only playback. Decode the whole track to PCM with Media Foundation
// (same decoder already used for the audio track of videos), then play via waveOut.
// Audio ids live in the same table as video ids and use the audio_* aliases below.
int LuaUILoadAudio(lua_State* L) {
    const char* utf8Path = luaL_checkstring(L, 1);
    const std::wstring wide = ConfigPathUtf8ToWide(utf8Path);
    if (wide.empty() || GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("LUA: load_audio failed path=%s (file not found)", utf8Path);
        lua_pushnil(L);
        return 1;
    }
    const std::string key = std::string("audio:") + utf8Path;
    for (size_t i = 0; i < g_luaVideos.size(); ++i) {
        if (!g_luaVideos[i]->closed && g_luaVideos[i]->key == key) {
            lua_pushinteger(L, static_cast<lua_Integer>(i + 1));
            return 1;
        }
    }
    if (!LuaMfEnsureStarted()) {
        Log("LUA: load_audio MF not started path=%s", utf8Path);
        lua_pushnil(L);
        return 1;
    }
    auto v = std::make_unique<LuaVideo>();
    v->key = key;
    v->path = wide;
    v->owner = L;
    v->audioOnly = true;
    v->loop = true;
    std::string error;
    const ULONGLONG started = GetTickCount64();
    if (!LuaOpenAudioReader(*v, error)) {
        Log("LUA: load_audio failed path=%s: %s", utf8Path, error.c_str());
        lua_pushnil(L);
        return 1;
    }
    v->durationSec = static_cast<double>(v->pcm.size()) /
                     static_cast<double>(std::max<DWORD>(1u, v->wfx.nAvgBytesPerSec));
    // The PCM is already fully decoded; keep no extra media source handles.
    v->audioReader.Reset();
    const size_t id = g_luaVideos.size() + 1;
    Log("LUA: loaded audio path=%s duration=%.2fs rate=%u channels=%u pcm=%zu id=%zu decodeMs=%llu",
        utf8Path, v->durationSec, v->wfx.nSamplesPerSec, v->wfx.nChannels, v->pcm.size(), id,
        static_cast<unsigned long long>(GetTickCount64() - started));
    g_luaVideos.push_back(std::move(v));
    lua_pushinteger(L, static_cast<lua_Integer>(id));
    return 1;
}

int LuaUIDrawVideo(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video: invalid video id");
    if (!v->srv) return 0;
    const float x = static_cast<float>(luaL_checknumber(L, 2));
    const float y = static_cast<float>(luaL_checknumber(L, 3));
    const float w = lua_isnoneornil(L, 4) ? static_cast<float>(v->width) : static_cast<float>(luaL_checknumber(L, 4));
    const float h = lua_isnoneornil(L, 5) ? w * static_cast<float>(v->height) / static_cast<float>(std::max(1, v->width))
                                          : static_cast<float>(luaL_checknumber(L, 5));
    const float r = static_cast<float>(luaL_optnumber(L, 6, 1.0));
    const float g = static_cast<float>(luaL_optnumber(L, 7, 1.0));
    const float b = static_cast<float>(luaL_optnumber(L, 8, 1.0));
    const float a = static_cast<float>(luaL_optnumber(L, 9, 1.0));
    const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a));
    ImGui::GetWindowDrawList()->AddImage(
        ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(v->srv))),
        ImVec2(x, y), ImVec2(x + w, y + h), ImVec2(0, 0), ImVec2(1, 1), col);
    return 0;
}

int LuaUIImageVideo(lua_State* L) {
    LuaVideo* v = LuaVideoGet(L, 1);
    if (!v) return luaL_error(L, "ui.video_image: invalid video id");
    if (!v->srv) return 0;
    const float w = lua_isnoneornil(L, 2) ? static_cast<float>(v->width) : static_cast<float>(luaL_checknumber(L, 2));
    const float h = lua_isnoneornil(L, 3) ? w * static_cast<float>(v->height) / static_cast<float>(std::max(1, v->width))
                                          : static_cast<float>(luaL_checknumber(L, 3));
    ImGui::Image(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(v->srv))), ImVec2(w, h));
    return 0;
}

// ---------- helpers exposed under pgst.* ----------
int LuaPgstOnDraw(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    g_luaDrawCallbacks.push_back(LuaDrawCallback{L, ref});
    Log("LUA: on_draw registered ref=%d count=%zu", ref, g_luaDrawCallbacks.size());
    return 0;
}

int LuaPgstAfter(lua_State* L) {
    const lua_Integer ms = luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (ms < 0) return luaL_argerror(L, 1, "delay must be >= 0 ms");
    lua_pushvalue(L, 2);
    LuaTimer timer;
    timer.id = g_luaNextTimerId++;
    timer.state = L;
    timer.ref = luaL_ref(L, LUA_REGISTRYINDEX);
    timer.nextMs = GetTickCount64() + static_cast<uint64_t>(ms);
    timer.intervalMs = 0;
    timer.repeat = false;
    g_luaTimers.push_back(timer);
    lua_pushinteger(L, static_cast<lua_Integer>(timer.id));
    return 1;
}

int LuaPgstEvery(lua_State* L) {
    const lua_Integer ms = luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (ms <= 0 || ms > 24 * 60 * 60 * 1000LL) return luaL_argerror(L, 1, "interval must be 1..86400000 ms");
    lua_pushvalue(L, 2);
    LuaTimer timer;
    timer.id = g_luaNextTimerId++;
    timer.state = L;
    timer.ref = luaL_ref(L, LUA_REGISTRYINDEX);
    timer.intervalMs = static_cast<uint32_t>(ms);
    timer.nextMs = GetTickCount64() + static_cast<uint64_t>(ms);
    timer.repeat = true;
    g_luaTimers.push_back(timer);
    lua_pushinteger(L, static_cast<lua_Integer>(timer.id));
    return 1;
}

int LuaPgstCancel(lua_State* L) {
    const lua_Integer id = luaL_checkinteger(L, 1);
    for (size_t i = 0; i < g_luaTimers.size(); ++i) {
        if (g_luaTimers[i].id != static_cast<uint64_t>(id)) continue;
        luaL_unref(g_luaTimers[i].state, LUA_REGISTRYINDEX, g_luaTimers[i].ref);
        g_luaTimers.erase(g_luaTimers.begin() + i);
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushboolean(L, 0);
    return 1;
}

int LuaPgstKeyDown(lua_State* L) {
    const int vk = static_cast<int>(luaL_checkinteger(L, 1));
    lua_pushboolean(L, (GetAsyncKeyState(vk) & 0x8000) != 0 ? 1 : 0);
    return 1;
}

int LuaPgstOnEvent(lua_State* L) {
    const char* event = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    LuaEventCallback cb;
    cb.state = L;
    cb.ref = luaL_ref(L, LUA_REGISTRYINDEX);
    cb.event = event;
    g_luaEventCallbacks.push_back(cb);
    Log("LUA: on_event '%s' registered ref=%d count=%zu", event, cb.ref, g_luaEventCallbacks.size());
    return 0;
}

int LuaPgstOnKey(lua_State* L) {
    const int vk = static_cast<int>(luaL_checkinteger(L, 1));
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (vk <= 0 || vk > 255) return luaL_argerror(L, 1, "vk must be 1..255");
    lua_pushvalue(L, 2);
    LuaKeyBinding kb;
    kb.state = L;
    kb.ref = luaL_ref(L, LUA_REGISTRYINDEX);
    kb.vk = vk;
    kb.wasDown = (GetAsyncKeyState(vk) & 0x8000) != 0;
    g_luaKeyBindings.push_back(kb);
    Log("LUA: on_key vk=%d registered ref=%d count=%zu", vk, kb.ref, g_luaKeyBindings.size());
    return 0;
}

// ---------- v0.21.0: Lua input.* — Win32 keyboard/mouse send + mouse listeners ----------
bool LuaInputGameForeground() {
    return g_gameHwnd != nullptr && GetForegroundWindow() == g_gameHwnd;
}

bool LuaInputIsExtendedVk(int vk) {
    switch (vk) {
        case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
        case VK_PRIOR: case VK_NEXT: case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN:
        case VK_RMENU: case VK_RCONTROL: case VK_NUMLOCK: case VK_DIVIDE: case VK_APPS:
            return true;
        default: return false;
    }
}

bool LuaInputSendKey(int vk, bool down) {
    if (vk <= 0 || vk > 255) return false;
    if (down && !LuaInputGameForeground()) return false;
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = static_cast<WORD>(vk);
    const UINT scancode = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    input.ki.wScan = static_cast<WORD>(scancode);
    DWORD flags = down ? 0 : KEYEVENTF_KEYUP;
    if (scancode != 0) flags |= KEYEVENTF_SCANCODE;
    if (LuaInputIsExtendedVk(vk)) flags |= KEYEVENTF_EXTENDEDKEY;
    input.ki.dwFlags = flags;
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

bool LuaInputMouseButtonVk(int button, int& vk) {
    switch (button) {
        case 1: vk = VK_LBUTTON; return true;
        case 2: vk = VK_RBUTTON; return true;
        case 3: vk = VK_MBUTTON; return true;
        case 4: vk = VK_XBUTTON1; return true;
        case 5: vk = VK_XBUTTON2; return true;
        default: vk = 0; return false;
    }
}

bool LuaInputSendMouseButton(int button, bool down) {
    DWORD downFlag = 0, upFlag = 0;
    DWORD mouseData = 0;
    switch (button) {
        case 1: downFlag = MOUSEEVENTF_LEFTDOWN; upFlag = MOUSEEVENTF_LEFTUP; break;
        case 2: downFlag = MOUSEEVENTF_RIGHTDOWN; upFlag = MOUSEEVENTF_RIGHTUP; break;
        case 3: downFlag = MOUSEEVENTF_MIDDLEDOWN; upFlag = MOUSEEVENTF_MIDDLEUP; break;
        case 4: downFlag = MOUSEEVENTF_XDOWN; upFlag = MOUSEEVENTF_XUP; mouseData = XBUTTON1; break;
        case 5: downFlag = MOUSEEVENTF_XDOWN; upFlag = MOUSEEVENTF_XUP; mouseData = XBUTTON2; break;
        default: return false;
    }
    if (down && !LuaInputGameForeground()) return false;
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = down ? downFlag : upFlag;
    input.mi.mouseData = mouseData;
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

void LuaRunInputReleases() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (g_luaPendingKeyUps.empty() && g_luaPendingMouseUps.empty()) return;
    const uint64_t now = GetTickCount64();
    for (size_t i = 0; i < g_luaPendingKeyUps.size();) {
        if (g_luaPendingKeyUps[i].dueMs <= now) {
            LuaInputSendKey(g_luaPendingKeyUps[i].vk, false);
            g_luaPendingKeyUps.erase(g_luaPendingKeyUps.begin() + i);
        } else ++i;
    }
    for (size_t i = 0; i < g_luaPendingMouseUps.size();) {
        if (g_luaPendingMouseUps[i].dueMs <= now) {
            LuaInputSendMouseButton(g_luaPendingMouseUps[i].button, false);
            g_luaPendingMouseUps.erase(g_luaPendingMouseUps.begin() + i);
        } else ++i;
    }
}

void LuaFlushInputReleases() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    for (const LuaPendingKeyUp& p : g_luaPendingKeyUps) LuaInputSendKey(p.vk, false);
    for (const LuaPendingMouseUp& p : g_luaPendingMouseUps) LuaInputSendMouseButton(p.button, false);
    g_luaPendingKeyUps.clear();
    g_luaPendingMouseUps.clear();
}

int LuaInputKeyDown(lua_State* L) {
    const int vk = static_cast<int>(luaL_checkinteger(L, 1));
    lua_pushboolean(L, LuaInputSendKey(vk, true) ? 1 : 0);
    return 1;
}

int LuaInputKeyUp(lua_State* L) {
    const int vk = static_cast<int>(luaL_checkinteger(L, 1));
    const bool ok = LuaInputSendKey(vk, false);
    if (ok) {
        g_luaPendingKeyUps.erase(std::remove_if(g_luaPendingKeyUps.begin(), g_luaPendingKeyUps.end(),
            [vk](const LuaPendingKeyUp& p) { return p.vk == vk; }), g_luaPendingKeyUps.end());
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaInputKeyTap(lua_State* L) {
    const int vk = static_cast<int>(luaL_checkinteger(L, 1));
    const int hold = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 2, 60), 1, 5000));
    if (!LuaInputSendKey(vk, true)) { lua_pushboolean(L, 0); return 1; }
    g_luaPendingKeyUps.push_back(LuaPendingKeyUp{GetTickCount64() + static_cast<uint64_t>(hold), vk});
    lua_pushboolean(L, 1);
    return 1;
}

int LuaInputIsKeyDown(lua_State* L) {
    const int vk = static_cast<int>(luaL_checkinteger(L, 1));
    lua_pushboolean(L, (GetAsyncKeyState(vk) & 0x8000) != 0 ? 1 : 0);
    return 1;
}

int LuaInputMouseDown(lua_State* L) {
    const int button = static_cast<int>(luaL_optinteger(L, 1, 1));
    lua_pushboolean(L, LuaInputSendMouseButton(button, true) ? 1 : 0);
    return 1;
}

int LuaInputMouseUp(lua_State* L) {
    const int button = static_cast<int>(luaL_optinteger(L, 1, 1));
    const bool ok = LuaInputSendMouseButton(button, false);
    if (ok) {
        g_luaPendingMouseUps.erase(std::remove_if(g_luaPendingMouseUps.begin(), g_luaPendingMouseUps.end(),
            [button](const LuaPendingMouseUp& p) { return p.button == button; }), g_luaPendingMouseUps.end());
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaInputMouseClick(lua_State* L) {
    const int button = static_cast<int>(luaL_optinteger(L, 1, 1));
    const int hold = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 2, 60), 1, 5000));
    if (!LuaInputSendMouseButton(button, true)) { lua_pushboolean(L, 0); return 1; }
    g_luaPendingMouseUps.push_back(LuaPendingMouseUp{GetTickCount64() + static_cast<uint64_t>(hold), button});
    lua_pushboolean(L, 1);
    return 1;
}

int LuaInputIsMouseDown(lua_State* L) {
    const int button = static_cast<int>(luaL_optinteger(L, 1, 1));
    int vk = 0;
    if (!LuaInputMouseButtonVk(button, vk)) return luaL_argerror(L, 1, "mouse button must be 1..5");
    lua_pushboolean(L, (GetAsyncKeyState(vk) & 0x8000) != 0 ? 1 : 0);
    return 1;
}

int LuaInputMouseMove(lua_State* L) {
    const int x = static_cast<int>(std::lround(luaL_checknumber(L, 1)));
    const int y = static_cast<int>(std::lround(luaL_checknumber(L, 2)));
    if (!LuaInputGameForeground()) { lua_pushboolean(L, 0); return 1; }
    lua_pushboolean(L, SetCursorPos(x, y) ? 1 : 0);
    return 1;
}

int LuaInputMouseMoveRelative(lua_State* L) {
    const int dx = static_cast<int>(std::lround(luaL_checknumber(L, 1)));
    const int dy = static_cast<int>(std::lround(luaL_checknumber(L, 2)));
    if (!LuaInputGameForeground()) { lua_pushboolean(L, 0); return 1; }
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    lua_pushboolean(L, SendInput(1, &input, sizeof(INPUT)) == 1 ? 1 : 0);
    return 1;
}

int LuaInputMousePos(lua_State* L) {
    POINT p{};
    if (!GetCursorPos(&p)) { lua_pushnil(L); lua_pushnil(L); return 2; }
    lua_pushinteger(L, p.x);
    lua_pushinteger(L, p.y);
    return 2;
}

int LuaInputMouseWheel(lua_State* L) {
    const double notches = luaL_checknumber(L, 1);
    if (!LuaInputGameForeground()) { lua_pushboolean(L, 0); return 1; }
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    input.mi.mouseData = static_cast<DWORD>(static_cast<int>(std::lround(notches * WHEEL_DELTA)));
    lua_pushboolean(L, SendInput(1, &input, sizeof(INPUT)) == 1 ? 1 : 0);
    return 1;
}

int LuaInputOnMouse(lua_State* L) {
    const int button = static_cast<int>(luaL_checkinteger(L, 1));
    int vk = 0;
    if (!LuaInputMouseButtonVk(button, vk)) return luaL_argerror(L, 1, "mouse button must be 1..5");
    lua_pushinteger(L, vk);
    lua_replace(L, 1);
    return LuaPgstOnKey(L);
}

int LuaInputIsForeground(lua_State* L) {
    lua_pushboolean(L, LuaInputGameForeground() ? 1 : 0);
    return 1;
}

int LuaPgstVersion(lua_State* L) {
    lua_pushliteral(L, "0.31.8-lua");
    return 1;
}

int LuaPgstSetMainVisible(lua_State* L) {
    g_showOverlay = lua_toboolean(L, 1) != 0;
    return 0;
}

int LuaPgstGetMainVisible(lua_State* L) { lua_pushboolean(L, g_showOverlay ? 1 : 0); return 1; }
int LuaPgstScriptsDir(lua_State* L) { lua_pushlstring(L, g_luaScriptDirUtf8.data(), g_luaScriptDirUtf8.size()); return 1; }
int LuaPgstNow(lua_State* L) { lua_pushinteger(L, static_cast<lua_Integer>(GetTickCount64())); return 1; }

int LuaUEName(lua_State* L);
int LuaUEFname(lua_State* L);
int LuaUEClassName(lua_State* L);
int LuaUEClass(lua_State* L);
int LuaUEFind(lua_State* L);
int LuaUEProps(lua_State* L);
int LuaUEFunctions(lua_State* L);
int LuaUEFunction(lua_State* L);
int LuaUEGet(lua_State* L);
int LuaUEGetValue(lua_State* L);
int LuaUESet(lua_State* L);
int LuaUECallRaw(lua_State* L);
int LuaUECall(lua_State* L);
bool LuaUEPropertyTypeName(uintptr_t prop, std::string& out);

// v0.28.0: ui.* needs an ImGui frame on the render thread. The before_drink hook runs
// its callbacks on the game thread with no ImGui frame, so reject ui.* there instead
// of letting it touch the render thread's live ImGui context.
int LuaUIHookCallbackGuard(lua_State* L) {
    if (t_luaBeforeDrinkCallback) {
        return luaL_error(L, "ui.* is not available in before_drink/drink_before callbacks; return a number instead");
    }
    lua_CFunction f = lua_tocfunction(L, lua_upvalueindex(1));
    if (f == nullptr) return luaL_error(L, "ui function is unavailable");
    return f(L);
}

void LuaRegisterApi(lua_State* L) {
    lua_pushcfunction(L, Lua_print);
    lua_setglobal(L, "print");
    static const luaL_Reg memFuncs[] = {
        {"read", LuaMemRead}, {"write", LuaMemWrite},
        {"read_bytes", LuaMemReadBytes}, {"write_bytes", LuaMemWriteBytes},
        {"read_cstr", LuaMemReadCStr}, {"read_wstr", LuaMemReadWStr},
        {"chain", LuaMemChain}, {"alloc", LuaMemAlloc}, {"free", LuaMemFree},
        {"scan", LuaMemScan}, {"base", LuaMemModuleBase}, {"self", LuaMemSelfBase}, {"pid", LuaMemPid},
        {"first_scan", LuaMemFirstScan}, {"scan_value", LuaMemFirstScan},
        {"next_scan", LuaMemNextScan}, {"scan_next", LuaMemNextScan},
        {"scan_count", LuaMemScanCount}, {"scan_results", LuaMemScanResults},
        {"scan_reset", LuaMemScanReset}, {"scan_truncated", LuaMemScanTruncated},
        {nullptr, nullptr}
    };
    luaL_newlib(L, memFuncs);
    lua_setglobal(L, "mem");
    static const luaL_Reg gameFuncs[] = {
        {"side", LuaGameSide}, {"you", LuaGameYou}, {"femme", LuaGameFemme},
        {"set_current", LuaGameSetCurrent}, {"set_max", LuaGameSetMax},
        {"lock_current", LuaGameLockCurrent}, {"lock_max", LuaGameLockMax},
        {"progress", LuaGameProgress}, {"set_progress", LuaGameSetProgress},
        {"state", LuaGameState}, {"round_state", LuaGameState},
        {"glasses", LuaGameGlasses}, {"set_cup", LuaGameSetCup}, {"reveal", LuaGameReveal},
        {"hand", LuaGameHand}, {"hand_add", LuaGameHandAdd}, {"hand_remove", LuaGameHandRemove},
        {"hand_replace", LuaGameHandReplace}, {"hand_clear", LuaGameHandClear}, {"hand_set", LuaGameHandSet},
        {"skills", LuaGameSkills}, {"set_skill_state", LuaGameSetSkillState}, {"set_all_skills_max", LuaGameSetAllMax},
        {"refresh", LuaGameRefresh},
        {nullptr, nullptr}
    };
    luaL_newlib(L, gameFuncs);
    lua_setglobal(L, "game");
    static const luaL_Reg uiFuncs[] = {
        {"window", LuaUIWindow}, {"text", LuaUIText}, {"colored_text", LuaUIColorText},
        {"button", LuaUIButton}, {"checkbox", LuaUICheckbox},
        {"input_int", LuaUIInputInt}, {"input_float", LuaUIInputFloat},
        {"slider_int", LuaUISliderInt}, {"slider_float", LuaUISliderFloat},
        {"input_text", LuaUIInputText}, {"input_text_multiline", LuaUIInputTextMultiline},
        {"combo", LuaUICombo}, {"progress", LuaUIProgress},
        {"tab_bar", LuaUITabBar}, {"tab_item", LuaUITabItem},
        {"table", LuaUITable}, {"table_setup_column", LuaUITableSetupColumn},
        {"table_headers_row", LuaUITableHeadersRow}, {"table_next_row", LuaUITableNextRow},
        {"table_next_column", LuaUITableNextColumn}, {"table_set_column", LuaUITableSetColumn},
        {"table_column_count", LuaUITableGetColumnCount},
        {"menu_bar", LuaUIMenuBar}, {"main_menu_bar", LuaUIMainMenuBar},
        {"menu", LuaUIMenu}, {"menu_item", LuaUIMenuItem},
        {"open_popup", LuaUIOpenPopup}, {"is_popup_open", LuaUIIsPopupOpen}, {"popup", LuaUIPopup},
        {"close_current_popup", LuaUICloseCurrentPopup},
        {"open_modal", LuaUIOpenModal}, {"modal", LuaUIModal}, {"close_modal", LuaUICloseModal},
        {"listbox", LuaUIListBox}, {"plot_lines", LuaUIPlotLines}, {"plot_histogram", LuaUIPlotHistogram},
        {"selectable", LuaUISelectable}, {"radio_button", LuaUIRadioButton},
        {"tree", LuaUITree}, {"collapsing_header", LuaUICollapsingHeader},
        {"child", LuaUIChild}, {"push_id", LuaUIPushId}, {"disabled", LuaUIWithDisabled},
        {"drag_int", LuaUIDragInt}, {"drag_float", LuaUIDragFloat}, {"color_edit", LuaUIColorEdit},
        {"is_item_hovered", LuaUIIsItemHovered}, {"is_item_active", LuaUIIsItemActive}, {"is_item_clicked", LuaUIIsItemClicked},
        {"separator", LuaUISeparator}, {"spacing", LuaUISpacing}, {"new_line", LuaUINewLine}, {"same_line", LuaUISameLine},
        {"tooltip", LuaUITooltip}, {"set_main_visible", LuaPgstSetMainVisible}, {"get_main_visible", LuaPgstGetMainVisible},
        {"draw_line", LuaUIDrawLine}, {"draw_rect", LuaUIDrawRect}, {"draw_rect_filled", LuaUIDrawRectFilled},
        {"draw_rect_gradient", LuaUIDrawRectGradient}, {"draw_circle", LuaUIDrawCircle},
        {"draw_circle_filled", LuaUIDrawCircleFilled}, {"draw_text", LuaUIDrawText},
        {"draw_triangle_filled", LuaUIDrawTriangleFilled}, {"draw_triangle", LuaUIDrawTriangle},
        {"draw_polyline", LuaUIDrawPolyline}, {"with_clip_rect", LuaUIWithClipRect},
        {"text_size", LuaUITextSize}, {"window_rect", LuaUIWindowRect},
        {"cursor_screen_pos", LuaUICursorScreenPos}, {"set_cursor_screen_pos", LuaUISetCursorScreenPos},
        {"client_to_screen", LuaUIClientToScreen},
        {"dummy", LuaUIDummy}, {"available_size", LuaUIAvailable},
        {"load_font", LuaUILoadFont}, {"with_font", LuaUIWithFont},
        {"current_font", LuaUICurrentFont}, {"set_default_font", LuaUISetDefaultFont},
        {"load_image", LuaUILoadImage}, {"image", LuaUIImage}, {"image_size", LuaUIImageSize},
        {"image_button", LuaUIImageButton}, {"draw_image", LuaUIDrawImage},
        {"load_gif", LuaUILoadGif}, {"create_texture", LuaUICreateTexture},
        {"draw_image_uv", LuaUIDrawImageUV}, {"draw_image_quad", LuaUIDrawImageQuad},
        {"draw_image_3d", LuaUIDrawImage3D}, {"project_world", LuaUIProjectWorld},
        {"draw_image_sliced", LuaUIDrawImageSliced},
        {"gif_frame_count", LuaUIGifFrameCount},
        {"load_video", LuaUILoadVideo}, {"video", LuaUIDrawVideo}, {"video_image", LuaUIImageVideo},
        {"video_play", LuaUIVideoPlay}, {"video_stop", LuaUIVideoStop}, {"video_set_loop", LuaUIVideoSetLoop},
        {"video_pause", LuaUIVideoPause}, {"video_resume", LuaUIVideoResume},
        {"video_is_playing", LuaUIVideoIsPlaying}, {"video_is_paused", LuaUIVideoIsPaused},
        {"video_time", LuaUIVideoTime}, {"video_duration", LuaUIVideoDuration}, {"video_size", LuaUIVideoSize},
        {"load_audio", LuaUILoadAudio},
        {"audio_play", LuaUIVideoPlay}, {"audio_stop", LuaUIVideoStop}, {"audio_set_loop", LuaUIVideoSetLoop},
        {"audio_pause", LuaUIVideoPause}, {"audio_resume", LuaUIVideoResume},
        {"audio_is_playing", LuaUIVideoIsPlaying}, {"audio_is_paused", LuaUIVideoIsPaused},
        {"audio_duration", LuaUIVideoDuration}, {"audio_seek", LuaUIVideoSeek},
        {"style_color", LuaUIStyleColor}, {"style_var", LuaUIStyleVar},
        {nullptr, nullptr}
    };
    luaL_newlib(L, uiFuncs);
    for (size_t i = 0; uiFuncs[i].name != nullptr; ++i) {
        lua_pushcfunction(L, uiFuncs[i].func);
        lua_pushcclosure(L, LuaUIHookCallbackGuard, 1);
        lua_setfield(L, -2, uiFuncs[i].name);
    }
    lua_setglobal(L, "ui");
    static const luaL_Reg ueFuncs[] = {
        {"name", LuaUEName}, {"fname", LuaUEFname}, {"class_name", LuaUEClassName}, {"class", LuaUEClass},
        {"find", LuaUEFind}, {"props", LuaUEProps}, {"functions", LuaUEFunctions},
        {"function", LuaUEFunction}, {"get_function", LuaUEFunction}, {"get", LuaUEGetValue}, {"set", LuaUESet},
        {"call_raw", LuaUECallRaw}, {"call", LuaUECall},
        {nullptr, nullptr}
    };
    luaL_newlib(L, ueFuncs);
    lua_setglobal(L, "ue");
    static const luaL_Reg pgstFuncs[] = {
        {"log", Lua_print}, {"on_draw", LuaPgstOnDraw}, {"on_tick", LuaPgstOnDraw},
        {"after", LuaPgstAfter}, {"every", LuaPgstEvery}, {"cancel", LuaPgstCancel}, {"key_down", LuaPgstKeyDown},
        {"on_event", LuaPgstOnEvent}, {"on_key", LuaPgstOnKey},
        {"version", LuaPgstVersion}, {"set_main_visible", LuaPgstSetMainVisible}, {"get_main_visible", LuaPgstGetMainVisible},
        {"scripts_dir", LuaPgstScriptsDir}, {"now", LuaPgstNow},
        {nullptr, nullptr}
    };
    luaL_newlib(L, pgstFuncs);
    lua_setglobal(L, "pgst");
    static const luaL_Reg inputFuncs[] = {
        {"key_down", LuaInputKeyDown}, {"key_up", LuaInputKeyUp}, {"key_tap", LuaInputKeyTap},
        {"is_key_down", LuaInputIsKeyDown},
        {"mouse_down", LuaInputMouseDown}, {"mouse_up", LuaInputMouseUp}, {"mouse_click", LuaInputMouseClick},
        {"is_mouse_down", LuaInputIsMouseDown}, {"mouse_move", LuaInputMouseMove},
        {"mouse_move_relative", LuaInputMouseMoveRelative}, {"mouse_move_rel", LuaInputMouseMoveRelative},
        {"mouse_pos", LuaInputMousePos},
        {"mouse_wheel", LuaInputMouseWheel},
        {"on_key", LuaPgstOnKey}, {"on_mouse", LuaInputOnMouse}, {"is_foreground", LuaInputIsForeground},
        {nullptr, nullptr}
    };
    luaL_newlib(L, inputFuncs);
    lua_setglobal(L, "input");

    // require() looks in the same Public folder and its lib subfolder.
    // Example: require("inspect"), require("dkjson"), require("lib.mymodule").
    lua_getglobal(L, "package");
    if (lua_istable(L, -1)) {
        std::string dir = g_luaScriptDirUtf8;
        for (char& c : dir) if (c == '\\') c = '/';
        lua_getfield(L, -1, "path");
        const char* oldPath = lua_tostring(L, -1);
        std::string path = oldPath ? oldPath : "";
        path += ";" + dir + "/?.lua;" + dir + "/?/init.lua;" + dir + "/lib/?.lua;" + dir + "/lib/?/init.lua";
        lua_pop(L, 1);
        lua_pushlstring(L, path.data(), path.size());
        lua_setfield(L, -2, "path");
    }
    lua_pop(L, 1);
}

// ---------- script list <-> config.ini [scripts] section ----------
void AppendScriptConfigSection(std::string& text) {
    if (!text.empty() && text.back() != '\n') text += "\r\n";
    text += "[scripts]\r\n";
    for (const LuaScriptInfo& script : g_luaScripts) {
        text += script.name + "=" + (script.autoRun ? "1" : "0") + "\r\n";
    }
}

void LuaParseScriptFlags(const std::string& text, std::unordered_map<std::string, bool>& flags) {
    flags.clear();
    bool inScripts = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = TrimConfigText(text.substr(pos, end - pos));
        pos = end + 1;
        if (!line.empty() && line[0] == '[') {
            inScripts = _stricmp(line.c_str(), "[scripts]") == 0;
            continue;
        }
        if (!inScripts || line.empty() || line[0] == '#' || line[0] == ';') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = TrimConfigText(line.substr(0, eq));
        const std::string value = TrimConfigText(line.substr(eq + 1));
        if (key.empty()) continue;
        flags[key] = std::strtol(value.c_str(), nullptr, 10) != 0;
    }
}

void LuaApplyAutoRunFlagsFromConfigText(const std::string& text) {
    std::unordered_map<std::string, bool> flags;
    LuaParseScriptFlags(text, flags);
    for (LuaScriptInfo& script : g_luaScripts) {
        auto it = flags.find(script.name);
        if (it != flags.end()) script.autoRun = it->second;
    }
}

std::string LuaReplaceScriptsSection(const std::string& original) {
    std::string kept;
    bool skipping = false;
    size_t pos = 0;
    while (pos < original.size()) {
        size_t nl = original.find('\n', pos);
        const size_t end = (nl == std::string::npos) ? original.size() : nl + 1;
        const std::string raw = original.substr(pos, end - pos);
        pos = end;
        const std::string line = TrimConfigText(raw);
        if (!line.empty() && line[0] == '[') skipping = _stricmp(line.c_str(), "[scripts]") == 0;
        if (skipping) continue;
        kept += raw;
    }
    while (!kept.empty() && (kept.back() == '\n' || kept.back() == '\r')) kept.pop_back();
    if (!kept.empty()) kept += "\r\n";
    kept += "[scripts]\r\n";
    for (const LuaScriptInfo& script : g_luaScripts) {
        kept += script.name + "=" + (script.autoRun ? "1" : "0") + "\r\n";
    }
    return kept;
}

bool LuaPersistScriptsSection() {
    std::string original;
    DWORD readError = 0;
    const bool existed = ReadConfigFile(g_configPath, original, readError);
    if (!existed && readError != ERROR_FILE_NOT_FOUND && readError != ERROR_PATH_NOT_FOUND) {
        Log("LUA: cannot read config for [scripts] update path=%s err=%lu", g_configPath, (unsigned long)readError);
        return false;
    }
    if (!existed) original.clear();
    const std::string updated = LuaReplaceScriptsSection(original);
    DWORD writeError = 0;
    const bool ok = WriteConfigFile(g_configPath, updated, writeError);
    Log("LUA: [scripts] section %s path=%s err=%lu", ok ? "written" : "WRITE FAILED", g_configPath, (unsigned long)writeError);
    return ok;
}

void LuaRefreshStatusText() {
    int running = 0;
    for (const LuaScriptInfo& script : g_luaScripts) if (script.running) ++running;
    g_luaStatusText = std::string("Lua ") + LUA_VERSION_MAJOR + "." + LUA_VERSION_MINOR + "." + LUA_VERSION_RELEASE +
                      " · 脚本 " + std::to_string(g_luaScripts.size()) + " · 运行 " + std::to_string(running);
}

// ---------- one isolated Lua state per script: execute / stop / reload ----------
void LuaRemoveCallbacksForState(lua_State* state) {
    if (!state) return;
    g_luaDrawCallbacks.erase(std::remove_if(g_luaDrawCallbacks.begin(), g_luaDrawCallbacks.end(),
        [state](const LuaDrawCallback& cb) { return cb.state == state; }), g_luaDrawCallbacks.end());
    g_luaTimers.erase(std::remove_if(g_luaTimers.begin(), g_luaTimers.end(),
        [state](const LuaTimer& timer) { return timer.state == state; }), g_luaTimers.end());
    g_luaEventCallbacks.erase(std::remove_if(g_luaEventCallbacks.begin(), g_luaEventCallbacks.end(),
        [state](const LuaEventCallback& cb) { return cb.state == state; }), g_luaEventCallbacks.end());
    g_luaKeyBindings.erase(std::remove_if(g_luaKeyBindings.begin(), g_luaKeyBindings.end(),
        [state](const LuaKeyBinding& kb) { return kb.state == state; }), g_luaKeyBindings.end());
}

void LuaStopScript(size_t index) {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (index >= g_luaScripts.size()) return;
    LuaScriptInfo& script = g_luaScripts[index];
    if (script.state) {
        LuaReleaseMediaForState(script.state);
        LuaRemoveCallbacksForState(script.state);
        lua_close(script.state);
        script.state = nullptr;
        script.running = false;
        script.ok = false;
        script.error.clear();
        // Don't leave the user locked out of the built-in menu if this script hid it.
        g_showOverlay = true;
        Log("LUA: stop %s", script.name.c_str());
    }
    LuaRefreshStatusText();
}

bool LuaStartScript(size_t index) {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (index >= g_luaScripts.size()) return false;
    LuaScriptInfo& script = g_luaScripts[index];
    if (script.state) return true;
    std::string source;
    DWORD readError = 0;
    if (!ReadConfigFile(script.path, source, readError)) {
        script.running = false;
        script.ok = false;
        script.error = "读取失败 err=" + std::to_string(static_cast<unsigned long>(readError));
        LuaLogError(script.name + ": " + script.error);
        LuaRefreshStatusText();
        return false;
    }
    lua_State* L = luaL_newstate();
    if (!L) {
        script.running = false;
        script.ok = false;
        script.error = "luaL_newstate 失败";
        LuaRefreshStatusText();
        return false;
    }
    luaL_openlibs(L);
    LuaRegisterApi(L);
    std::string error;
    const bool executed = LuaRunChunk(L, source, script.path, error, false);
    if (executed) {
        script.state = L;
        script.running = true;
        script.ok = true;
        script.error.clear();
        Log("LUA: execute %s -> OK", script.name.c_str());
    } else {
        LuaRemoveCallbacksForState(L);
        lua_close(L);
        script.state = nullptr;
        script.running = false;
        script.ok = false;
        script.error = error;
        LuaLogError("execute " + script.name + ": " + error);
    }
    LuaRefreshStatusText();
    return executed;
}

void LuaReloadScript(size_t index) {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    LuaStopScript(index);
    LuaStartScript(index);
}

void LuaStopAllScripts() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    for (size_t i = 0; i < g_luaScripts.size(); ++i) LuaStopScript(i);
}

void LuaShutdownRuntime() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    for (LuaScriptInfo& script : g_luaScripts) {
        if (script.state) {
            LuaReleaseMediaForState(script.state);
            lua_close(script.state);
            script.state = nullptr;
        }
        script.running = false;
    }
    g_luaScripts.clear();
    if (g_lua) {
        LuaReleaseMediaForState(g_lua);
        lua_close(g_lua);
        g_lua = nullptr;
    }
    LuaReleaseMedia();
    g_luaReady = false;
    g_luaDrawCallbacks.clear();
    g_luaTimers.clear();
    g_luaNextTimerId = 1;
    g_luaEventCallbacks.clear();
    g_luaKeyBindings.clear();
    g_luaPrevCupsReady = false;
    g_luaHandSigValid = false;
    g_luaProgressSigValid = false;
    g_luaProgressSig = 0;
    g_luaRoundPrevValid = false;
    g_luaRoundPrev = RoundStateView{};
    g_luaPrevMousePosValid = false;
    g_luaPendingWheelDelta.store(0);
}

void LuaInitRuntime() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (g_lua || !g_luaScripts.empty()) LuaShutdownRuntime();
    g_luaInitTried = true;
    g_luaConsoleOutput.clear();
    g_luaScriptDirUtf8 = LuaWideToUtf8(LuaGetScriptDirWide());
    std::error_code ec;
    const std::filesystem::path dir = LuaGetScriptDirWide();
    std::filesystem::create_directories(dir, ec);
    std::vector<std::filesystem::path> files;
    if (!ec) {
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            if (it->path().extension() == L".lua") files.push_back(it->path());
        }
        std::sort(files.begin(), files.end());
    }

    // Read [scripts] from config.ini. New scripts default to autoRun=false. Entries
    // naming a .lua that no longer exists are dropped (and the ini is rewritten).
    std::string original;
    DWORD readError = 0;
    const bool configExisted = ReadConfigFile(g_configPath, original, readError);
    if (!configExisted) original.clear();
    std::unordered_map<std::string, bool> flags;
    LuaParseScriptFlags(original, flags);
    std::unordered_map<std::string, bool> seen;
    int added = 0, removed = 0;
    for (const auto& path : files) {
        LuaScriptInfo info;
        info.path = LuaWideToUtf8(path.wstring());
        info.name = LuaWideToUtf8(path.filename().wstring());
        auto it = flags.find(info.name);
        if (it == flags.end()) { info.autoRun = false; ++added; }
        else { info.autoRun = it->second; seen[info.name] = true; }
        g_luaScripts.push_back(info);
    }
    for (const auto& pair : flags) if (!seen.count(pair.first)) ++removed;
    const std::string updated = LuaReplaceScriptsSection(original);
    if (!configExisted || updated != original) {
        DWORD writeError = 0;
        const bool wrote = WriteConfigFile(g_configPath, updated, writeError);
        Log("LUA: synced [scripts] -> config=%s err=%lu added=%d removedMissing=%d",
            wrote ? "OK" : "FAILED", (unsigned long)writeError, added, removed);
    }

    g_lua = luaL_newstate();
    if (!g_lua) {
        g_luaStatusText = "luaL_newstate 失败";
        g_luaReady = false;
        Log("LUA: luaL_newstate failed");
        return;
    }
    luaL_openlibs(g_lua);
    LuaRegisterApi(g_lua);
    g_luaReady = true;

    int started = 0, failed = 0;
    for (size_t i = 0; i < g_luaScripts.size(); ++i) {
        if (!g_luaScripts[i].autoRun) continue;
        if (LuaStartScript(i)) ++started; else ++failed;
    }
    LuaRefreshStatusText();
    Log("LUA: runtime initialized version=%s dir=%s scripts=%zu autoStarted=%d autoFailed=%d added=%d removedMissing=%d",
        LUA_RELEASE, g_luaScriptDirUtf8.c_str(), g_luaScripts.size(), started, failed, added, removed);
}

void EnsureLuaInitialized() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (g_luaInitTried) return;
    LuaInitRuntime();
}

void LuaRunDrawCallbacks() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (!g_luaReady) return;
    const size_t budget = g_luaDrawCallbacks.size();
    size_t i = 0;
    while (i < budget && i < g_luaDrawCallbacks.size()) {
        const LuaDrawCallback cb = g_luaDrawCallbacks[i];
        lua_State* L = cb.state;
        if (!L) { g_luaDrawCallbacks.erase(g_luaDrawCallbacks.begin() + i); continue; }
        lua_rawgeti(L, LUA_REGISTRYINDEX, cb.ref);
        const int rc = lua_pcall(L, 0, 0, 0);
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError("on_draw #" + std::to_string(i) + ": " + std::string(msg ? msg : "?", len));
            lua_settop(L, 0);
            g_luaDrawCallbacks.erase(g_luaDrawCallbacks.begin() + i);
            continue;
        }
        lua_settop(L, 0);
        ++i;
    }
}

void LuaRunTimers() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (!g_luaReady) return;
    const uint64_t now = GetTickCount64();
    std::vector<uint64_t> due;
    for (const LuaTimer& timer : g_luaTimers) if (timer.nextMs <= now) due.push_back(timer.id);
    for (uint64_t id : due) {
        int index = -1;
        for (size_t i = 0; i < g_luaTimers.size(); ++i) if (g_luaTimers[i].id == id) { index = static_cast<int>(i); break; }
        if (index < 0) continue;
        const LuaTimer timer = g_luaTimers[static_cast<size_t>(index)];
        lua_State* L = timer.state;
        if (timer.repeat) {
            g_luaTimers[static_cast<size_t>(index)].nextMs = now + timer.intervalMs;
        } else {
            g_luaTimers.erase(g_luaTimers.begin() + index);
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, timer.ref);
        const int rc = lua_pcall(L, 0, 0, 0);
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError("timer #" + std::to_string(id) + ": " + std::string(msg ? msg : "?", len));
            // Drop a repeating timer after an error to avoid spamming every interval.
            if (timer.repeat) {
                for (size_t i = 0; i < g_luaTimers.size(); ++i) {
                    if (g_luaTimers[i].id != id) continue;
                    luaL_unref(L, LUA_REGISTRYINDEX, g_luaTimers[i].ref);
                    g_luaTimers.erase(g_luaTimers.begin() + i);
                    break;
                }
            } else {
                luaL_unref(L, LUA_REGISTRYINDEX, timer.ref);
            }
        } else if (!timer.repeat) {
            luaL_unref(L, LUA_REGISTRYINDEX, timer.ref);
        }
        lua_settop(L, 0);
    }
}

void LuaDispatchEvent(const char* eventName, int nargs = 0, lua_Integer a0 = 0, lua_Integer a1 = 0) {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (!g_luaReady || g_luaEventCallbacks.empty()) return;
    const size_t budget = g_luaEventCallbacks.size();
    size_t i = 0;
    while (i < budget && i < g_luaEventCallbacks.size()) {
        const LuaEventCallback cb = g_luaEventCallbacks[i];
        if (cb.event != eventName) { ++i; continue; }
        lua_State* L = cb.state;
        lua_rawgeti(L, LUA_REGISTRYINDEX, cb.ref);
        if (nargs >= 1) lua_pushinteger(L, a0);
        if (nargs >= 2) lua_pushinteger(L, a1);
        const int rc = lua_pcall(L, nargs, 0, 0);
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError(std::string("event '") + eventName + "': " + std::string(msg ? msg : "?", len));
            lua_settop(L, 0);
            luaL_unref(L, LUA_REGISTRYINDEX, cb.ref);
            g_luaEventCallbacks.erase(g_luaEventCallbacks.begin() + i);
            continue;
        }
        lua_settop(L, 0);
        ++i;
    }
}

} // namespace

// ============================================================================
// v0.28.0: write-before Lua override.
// Called by drink_pre_thunk.asm from the injected cave, on the game thread that is
// executing the game's `mov [rsi+0x124], eax`, BEFORE that write happens. The return
// value is what the cave writes (it may still be replaced by the legacy static lock
// later in the cave, so an enabled UI lock keeps priority).
//
// Event names: "before_drink" and the v0.27.0 name "drink_before" are aliases.
// Callback: fn(side, value) -> number|nil
//   side  : 0 = player, 1 = opponent
//   value : the candidate value (the game's original for the first callback,
//           then the previous callback's return value)
//   return: a number to replace the candidate; nil/false/non-number keeps it.
// Callbacks run in registration order; the last numeric return wins.
//
// Threading: Lua is otherwise only touched by the Present/render thread. Every
// Lua entry point takes g_luaApiMutex; here we only try_lock_for() briefly so that
// a render thread stuck inside a callback can never deadlock the game thread — in
// that (rare) case the original value is written unchanged and we log it.
// ============================================================================
extern "C" __declspec(noinline) int32_t LuaDrinkPreValue(int side, int32_t original) {
    static thread_local bool inPreHook = false;
    if (inPreHook) return original;  // re-entered from a callback: leave game value alone
    inPreHook = true;
    struct InPreHookReset {
        bool* flag;
        ~InPreHookReset() { *flag = false; }
    } reentryReset{&inPreHook};

    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex, std::defer_lock);
    if (!luaLock.try_lock_for(std::chrono::milliseconds(25))) {
        static std::atomic<uint32_t> skipped{0};
        const uint32_t n = skipped.fetch_add(1) + 1;
        if (n <= 5 || (n % 100) == 0) {
            Log("DRINK PRE: lua busy -> passthrough side=%d original=%d skipped=%u", side, original, n);
        }
        return original;
    }
    if (!g_luaReady || g_luaEventCallbacks.empty()) return original;

    int32_t candidate = original;
    int applied = 0;
    int errors = 0;
    const size_t budget = g_luaEventCallbacks.size();
    size_t i = 0;
    while (i < budget && i < g_luaEventCallbacks.size()) {
        const LuaEventCallback cb = g_luaEventCallbacks[i];
        if (cb.event != "before_drink" && cb.event != "drink_before") { ++i; continue; }
        lua_State* L = cb.state;
        if (!L) {
            g_luaEventCallbacks.erase(g_luaEventCallbacks.begin() + i);
            continue;
        }
        const int top = lua_gettop(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, cb.ref);
        lua_pushinteger(L, side);
        lua_pushinteger(L, candidate);
        t_luaBeforeDrinkCallback = true;
        const int rc = lua_pcall(L, 2, 1, 0);
        t_luaBeforeDrinkCallback = false;
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError(std::string("before_drink: ") + std::string(msg ? msg : "?", len));
            lua_settop(L, top);
            luaL_unref(L, LUA_REGISTRYINDEX, cb.ref);
            g_luaEventCallbacks.erase(g_luaEventCallbacks.begin() + i);
            ++errors;
            continue;
        }
        bool accepted = false;
        lua_Integer numeric = 0;
        if (lua_isinteger(L, -1)) {
            numeric = lua_tointeger(L, -1);
            accepted = true;
        } else if (lua_type(L, -1) == LUA_TNUMBER) {
            const lua_Number d = lua_tonumber(L, -1);
            if (std::isfinite(static_cast<double>(d))) {
                numeric = static_cast<lua_Integer>(d);
                accepted = true;
            }
        }
        if (accepted) {
            candidate = static_cast<int32_t>(std::clamp<lua_Integer>(numeric, 0, kCupFieldLimit));
            ++applied;
        }
        lua_settop(L, top);
        ++i;
    }
    if (applied > 0 || errors > 0) {
        Log("DRINK PRE: side=%d original=%d -> %d applied=%d errors=%d", side, original, candidate, applied, errors);
    }
    return candidate;
}

namespace {

bool LuaCurrentHandSignature(uint64_t& signature, int& countOut) {
    std::vector<uintptr_t> items;
    int n = 0, cap = 0;
    if (!ReadCurrentHand(items, n, cap)) return false;
    uint64_t h = 1469598103934665603ull;
    h = (h ^ static_cast<uint64_t>(n)) * 1099511628211ull;
    for (uintptr_t item : items) {
        h ^= static_cast<uint64_t>(item);
        h *= 1099511628211ull;
    }
    signature = h;
    countOut = n;
    return true;
}

// v0.29.0: poll BCS_MainGameSubsystem round state each frame and dispatch change events.
void LuaPollRoundState() {
    RoundStateView cur;
    if (!ReadRoundState(cur)) return;
    if (!g_luaRoundPrevValid) {
        g_luaRoundPrevValid = true;
        g_luaRoundPrev = cur;
        Log("ROUND STATE init: phase=%d turn=%d in_game=%d cheer=%d event=%d gauge=%d",
            cur.phase, cur.turn, cur.inGame ? 1 : 0, cur.firstCheerDone ? 1 : 0,
            cur.eventScene ? 1 : 0, cur.famRuleGauge);
        return;
    }
    const RoundStateView prev = g_luaRoundPrev;
    if (cur.phase == prev.phase && cur.turn == prev.turn && cur.inGame == prev.inGame &&
        cur.firstCheerDone == prev.firstCheerDone && cur.eventScene == prev.eventScene &&
        cur.famRuleGauge == prev.famRuleGauge) {
        return;
    }
    g_luaRoundPrev = cur;
    Log("ROUND STATE change: phase %d->%d turn %d->%d in_game %d->%d cheer %d->%d event %d->%d gauge %d->%d",
        prev.phase, cur.phase, prev.turn, cur.turn, prev.inGame ? 1 : 0, cur.inGame ? 1 : 0,
        prev.firstCheerDone ? 1 : 0, cur.firstCheerDone ? 1 : 0, prev.eventScene ? 1 : 0,
        cur.eventScene ? 1 : 0, prev.famRuleGauge, cur.famRuleGauge);
    if (cur.phase != prev.phase) LuaDispatchEvent("phase_changed", 2, prev.phase, cur.phase);
    if (cur.turn != prev.turn) LuaDispatchEvent("turn_changed", 2, prev.turn, cur.turn);
    if (cur.inGame != prev.inGame) LuaDispatchEvent("game_phase_changed", 2, prev.inGame ? 1 : 0, cur.inGame ? 1 : 0);
    if (cur.firstCheerDone != prev.firstCheerDone) LuaDispatchEvent("first_cheer_changed", 2, prev.firstCheerDone ? 1 : 0, cur.firstCheerDone ? 1 : 0);
    if (cur.eventScene != prev.eventScene) LuaDispatchEvent("event_scene_changed", 2, prev.eventScene ? 1 : 0, cur.eventScene ? 1 : 0);
    if (cur.famRuleGauge != prev.famRuleGauge) LuaDispatchEvent("fam_rule_gauge_changed", 2, prev.famRuleGauge, cur.famRuleGauge);
    LuaDispatchEvent("round_state_changed");
}

void LuaPollEvents() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (!g_luaReady) return;
    LuaPollRoundState();
    LuaPollVideos();
    // Key hotkeys are only active while the game window itself is foreground.
    const bool foreground = (g_gameHwnd != nullptr && GetForegroundWindow() == g_gameHwnd);
    const size_t keyBudget = g_luaKeyBindings.size();
    for (size_t i = 0; i < keyBudget && i < g_luaKeyBindings.size(); ++i) {
        const LuaKeyBinding kb = g_luaKeyBindings[i];
        const bool down = foreground && (GetAsyncKeyState(kb.vk) & 0x8000) != 0;
        const bool trigger = down && !g_luaKeyBindings[i].wasDown;
        g_luaKeyBindings[i].wasDown = down;
        if (!trigger) continue;
        lua_State* L = kb.state;
        lua_rawgeti(L, LUA_REGISTRYINDEX, kb.ref);
        lua_pushinteger(L, kb.vk);
        const int rc = lua_pcall(L, 1, 0, 0);
        if (rc != LUA_OK) {
            size_t len = 0;
            const char* msg = lua_tolstring(L, -1, &len);
            LuaLogError("on_key vk=" + std::to_string(kb.vk) + ": " + std::string(msg ? msg : "?", len));
        }
        lua_settop(L, 0);
    }

    const bool cupsReady = g_cupsDisplayReady.load();
    if (cupsReady && !g_luaPrevCupsReady) LuaDispatchEvent("cups_ready");
    else if (!cupsReady && g_luaPrevCupsReady) LuaDispatchEvent("cups_lost");
    g_luaPrevCupsReady = cupsReady;

    uint64_t hs = 0;
    int handCount = 0;
    if (LuaCurrentHandSignature(hs, handCount)) {
        if (g_luaHandSigValid && hs != g_luaHandSig) LuaDispatchEvent("hand_changed", 1, handCount);
        g_luaHandSig = hs;
        g_luaHandSigValid = true;
    }

    // v0.24.0: progress/coins/xp snapshot diff.
    if (g_progressAddr.load() != 0) {
        uint64_t ph = 1469598103934665603ull;
        bool valid = true;
        for (int i = 0; i < kProgressFieldCount; ++i) {
            int value = 0;
            if (!ReadProgressField(i, value)) { valid = false; break; }
            ph ^= static_cast<uint32_t>(value);
            ph *= 1099511628211ull;
        }
        if (valid) {
            if (g_luaProgressSigValid && ph != g_luaProgressSig) LuaDispatchEvent("progress_changed");
            g_luaProgressSig = ph;
            g_luaProgressSigValid = true;
        }
    }

    // v0.24.0: mouse position change event, only while the game is foreground.
    if (foreground) {
        POINT mp{};
        if (GetCursorPos(&mp)) {
            if (g_luaPrevMousePosValid && (mp.x != g_luaPrevMouseX || mp.y != g_luaPrevMouseY)) {
                LuaDispatchEvent("mouse_moved", 2, static_cast<lua_Integer>(mp.x), static_cast<lua_Integer>(mp.y));
            }
            g_luaPrevMouseX = mp.x;
            g_luaPrevMouseY = mp.y;
            g_luaPrevMousePosValid = true;
        }
    } else {
        g_luaPrevMousePosValid = false;
    }

    const int wheel = g_luaPendingWheelDelta.exchange(0);
    if (wheel != 0) LuaDispatchEvent("mouse_wheel", 1, wheel);
}

// v0.28.0: called from HookedPresent when the hook cave reports a new drink. Takes the
// Lua API mutex and dispatches the post-write "drink" snapshot event. The pre-write
// before_drink/drink_before callbacks ran earlier on the game thread.
void LuaNotifyDrinkFromPresent(uintptr_t lastval) {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    if (!g_luaReady || g_luaEventCallbacks.empty()) return;
    const bool isPlayer = lastval == *g_hookPlayerSlot;
    const bool isOther = lastval == *g_hookOtherSlot;
    if (!isPlayer && !isOther) return;
    StatusView after{};
    int current = 0;
    if (!LoadStatus(lastval, after)) ReadValue(lastval + 0x124, current);
    else current = after.current;
    const int side = isPlayer ? 0 : 1;
    const int original = isPlayer ? *g_hookOriginalPlayerValue : *g_hookOriginalOtherValue;
    const int luaResult = isPlayer ? *g_hookLuaPlayerValue : *g_hookLuaOtherValue;
    Log("DRINK PRE HOOK: side=%d original=%d lua=%d written=%d preHits=%u",
        side, original, luaResult, current,
        g_hookPreHookHits ? static_cast<unsigned>(*g_hookPreHookHits) : 0u);
    // v0.28.0: drink_before/before_drink are dispatched from the game-thread
    // trampoline *before* the write; only the post-write "drink" event remains here.
    LuaDispatchEvent("drink", 2, side, current);
}

bool LuaFrameNeeded() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    return g_luaReady && (!g_luaDrawCallbacks.empty() || !g_luaTimers.empty() ||
                          !g_luaEventCallbacks.empty() || !g_luaKeyBindings.empty());
}

void DrawLuaControls() {
    std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex);
    const ImVec4 green(0.30f, 1.00f, 0.55f, 1.0f);
    const ImVec4 amber(1.00f, 0.72f, 0.36f, 1.0f);
    const ImVec4 red(1.00f, 0.45f, 0.45f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, green);
    ImGui::TextUnformatted("Lua 脚本");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", g_luaStatusText.c_str());
    if (ImGui::SmallButton("重新扫描脚本")) LuaInitRuntime();
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("停止全部脚本，重新读取脚本目录和 config.ini 的 [scripts] 启动标记；默认0的脚本不会自动运行");
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("全部停止")) LuaStopAllScripts();
    ImGui::SameLine();
    if (ImGui::SmallButton("清空输出")) g_luaConsoleOutput.clear();
    MainTextWrapped("脚本与参数同目录：%s", g_luaScriptDirUtf8.c_str());
    ImGui::TextDisabled("启动时是否自动执行由 config.ini 的 [scripts] 下 文件名=0/1 决定；默认0=不执行");
    if (g_luaScripts.empty()) ImGui::TextDisabled("没有找到 .lua 脚本文件");
    for (size_t i = 0; i < g_luaScripts.size(); ++i) {
        LuaScriptInfo& script = g_luaScripts[i];
        ImGui::PushID(0x7100 + static_cast<int>(i));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(script.running ? green : (script.error.empty() ? amber : red), "%s", script.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", script.running ? "运行中" : (script.error.empty() ? "已停止" : "出错"));
        bool autoChanged = ImGui::Checkbox("启动自动执行", &script.autoRun);
        if (autoChanged) LuaPersistScriptsSection();
        ImGui::SameLine();
        if (ImGui::SmallButton("执行")) LuaStartScript(i);
        ImGui::SameLine();
        if (ImGui::SmallButton("停止")) LuaStopScript(i);
        ImGui::SameLine();
        if (ImGui::SmallButton("重载")) LuaReloadScript(i);
        if (!script.error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, red);
            MainTextWrapped("%s", script.error.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    ImGui::InputTextMultiline("##luaConsoleInput", g_luaConsoleInput, sizeof(g_luaConsoleInput), ImVec2(-1.0f, 64.0f));
    if (ImGui::Button("执行 Lua")) LuaExecuteConsole();
    ImGui::SameLine();
    ImGui::TextDisabled("print / pgst.log / mem / game / ui");
    ImGui::BeginChild("##luaConsoleOutput", ImVec2(0.0f, 120.0f), true);
    if (g_luaConsoleOutput.empty()) ImGui::TextDisabled("(输出)");
    else ImGui::TextUnformatted(g_luaConsoleOutput.c_str());
    ImGui::EndChild();
    ImGui::TextDisabled("示例：pgst.log(game.you().current)");
}

// ============================================================================
// Lua ue.* — generic UE5 reflection subset (GObjects, FProperty, UFunction)
// ============================================================================
std::string LuaLowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool LuaContainsNoCase(const std::string& hay, const std::string& loweredNeedle) {
    return LuaLowerAscii(hay).find(loweredNeedle) != std::string::npos;
}

bool LuaGetFFieldName(uintptr_t field, std::string& out) {
    out.clear();
    uint32_t compIndex = 0;
    int32_t number = 0;
    if (!ReadValue(field + 0x20, compIndex) || !ReadValue(field + 0x24, number)) return false;
    if (!GetFNameText(compIndex, out)) return false;
    if (number > 0) out += "_" + std::to_string(number - 1);
    return true;
}

bool LuaGetPropertyByObject(uintptr_t obj, const char* propName, int& outOffset, int& outSize, int& outArrayDim, uintptr_t* outProp = nullptr) {
    uintptr_t cls = 0;
    if (!IsCanonicalPtr(obj) || !ReadValue(obj + kObjectClassOffset, cls) || !IsCanonicalPtr(cls)) return false;
    for (int depth = 0; depth < 32 && IsCanonicalPtr(cls); ++depth) {
        uintptr_t prop = 0;
        if (!ReadValue(cls + 0x50, prop)) break;
        for (int guard = 0; guard < 2048 && IsCanonicalPtr(prop); ++guard) {
            std::string name;
            if (LuaGetFFieldName(prop, name) && name == propName) {
                int32_t dim = 0, size = 0, off = 0;
                if (!ReadValue(prop + 0x30, dim) || !ReadValue(prop + 0x34, size) || !ReadValue(prop + 0x44, off)) return false;
                outArrayDim = dim; outSize = size; outOffset = off;
                if (outProp) *outProp = prop;
                return true;
            }
            uintptr_t next = 0;
            if (!ReadValue(prop + 0x18, next) || next == prop) break;
            prop = next;
        }
        uintptr_t super = 0;
        if (!ReadValue(cls + kStructSuperOffset, super) || super == cls) break;
        cls = super;
    }
    return false;
}

int LuaUEName(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    std::string name;
    if (!IsCanonicalPtr(obj) || !GetUObjectName(obj, name)) { lua_pushnil(L); return 1; }
    lua_pushlstring(L, name.data(), name.size());
    return 1;
}

int LuaUEFname(lua_State* L) {
    size_t len = 0;
    const char* s = luaL_checklstring(L, 1, &len);
    uint32_t compIndex = 0;
    int32_t number = 0;
    if (!LuaResolveFNameString(std::string(s, len), compIndex, number)) { lua_pushnil(L); return 1; }
    lua_pushinteger(L, static_cast<lua_Integer>(compIndex));
    lua_pushinteger(L, number);
    return 2;
}

int LuaUEClassName(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    uintptr_t cls = 0;
    std::string name;
    if (!IsCanonicalPtr(obj) || !ReadValue(obj + kObjectClassOffset, cls) || !IsCanonicalPtr(cls) ||
        !GetUObjectName(cls, name)) { lua_pushnil(L); return 1; }
    lua_pushlstring(L, name.data(), name.size());
    return 1;
}

int LuaUEClass(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    uintptr_t cls = 0;
    if (!IsCanonicalPtr(obj) || !ReadValue(obj + kObjectClassOffset, cls) || !IsCanonicalPtr(cls)) { lua_pushnil(L); return 1; }
    lua_pushinteger(L, static_cast<lua_Integer>(cls));
    return 1;
}

int LuaUEFind(lua_State* L) {
    const char* pattern = nullptr;
    if (!lua_isnoneornil(L, 1)) pattern = luaL_checkstring(L, 1);
    const char* classPattern = nullptr;
    if (!lua_isnoneornil(L, 2)) classPattern = luaL_checkstring(L, 2);
    const int limit = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 3, 32), 1, 512));
    const std::string loweredPat = pattern ? LuaLowerAscii(pattern) : "";
    const std::string loweredClass = classPattern ? LuaLowerAscii(classPattern) : "";
    lua_newtable(L);
    int count = 0;
    uintptr_t chunkTable = 0;
    int32_t num = 0;
    if (g_moduleBase == 0) return 1;
    if (!ReadValue(g_moduleBase + kRvaGUObjectArray, chunkTable) || !IsCanonicalPtr(chunkTable)) return 1;
    if (!ReadValue(g_moduleBase + kRvaGUObjectArray + 8, num) || num <= 0 || num > 2000000) return 1;
    const int32_t chunks = (num + kObjectChunkSize - 1) / kObjectChunkSize;
    for (int32_t c = 0; c < chunks && count < limit; ++c) {
        uintptr_t chunk = 0;
        if (!ReadValue(chunkTable + static_cast<uintptr_t>(c) * 8, chunk) || !IsCanonicalPtr(chunk)) continue;
        const int32_t items = std::min<int32_t>(kObjectChunkSize, num - c * kObjectChunkSize);
        for (int32_t i = 0; i < items && count < limit; ++i) {
            uintptr_t obj = 0;
            if (!ReadValue(chunk + static_cast<uintptr_t>(i) * kObjectItemSize + 8, obj) || !IsCanonicalPtr(obj)) continue;
            std::string name;
            if (!GetUObjectName(obj, name)) continue;
            if (!loweredPat.empty() && !LuaContainsNoCase(name, loweredPat)) continue;
            if (!loweredClass.empty()) {
                uintptr_t cls = 0;
                std::string className;
                if (!ReadValue(obj + kObjectClassOffset, cls) || !IsCanonicalPtr(cls) ||
                    !GetUObjectName(cls, className) || !LuaContainsNoCase(className, loweredClass)) continue;
            }
            lua_pushinteger(L, static_cast<lua_Integer>(obj));
            lua_rawseti(L, -2, ++count);
        }
    }
    return 1;
}

int LuaUEProps(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    uintptr_t cls = 0;
    if (!IsCanonicalPtr(obj) || !ReadValue(obj + kObjectClassOffset, cls) || !IsCanonicalPtr(cls)) return luaL_error(L, "ue.props: invalid object");
    lua_newtable(L);
    int index = 0;
    for (int depth = 0; depth < 32 && IsCanonicalPtr(cls); ++depth) {
        std::string ownerName;
        if (!GetUObjectName(cls, ownerName)) ownerName = "?";
        uintptr_t prop = 0;
        if (!ReadValue(cls + 0x50, prop)) break;
        for (int guard = 0; guard < 2048 && IsCanonicalPtr(prop); ++guard) {
            std::string name;
            if (LuaGetFFieldName(prop, name)) {
                int32_t dim = 0, size = 0, off = 0;
                uint64_t flags = 0;
                lua_createtable(L, 0, 8);
                lua_pushlstring(L, name.data(), name.size()); lua_setfield(L, -2, "name");
                std::string typeName;
                if (LuaUEPropertyTypeName(prop, typeName)) { lua_pushlstring(L, typeName.data(), typeName.size()); lua_setfield(L, -2, "type"); }
                if (ReadValue(prop + 0x30, dim)) { lua_pushinteger(L, dim); lua_setfield(L, -2, "array_dim"); }
                if (ReadValue(prop + 0x34, size)) { lua_pushinteger(L, size); lua_setfield(L, -2, "size"); }
                if (ReadValue(prop + 0x44, off)) { lua_pushinteger(L, off); lua_setfield(L, -2, "offset"); }
                if (ReadValue(prop + 0x38, flags)) { lua_pushinteger(L, static_cast<lua_Integer>(flags)); lua_setfield(L, -2, "flags"); }
                lua_pushlstring(L, ownerName.data(), ownerName.size()); lua_setfield(L, -2, "class");
                lua_pushinteger(L, static_cast<lua_Integer>(prop)); lua_setfield(L, -2, "address");
                lua_rawseti(L, -2, ++index);
            }
            uintptr_t next = 0;
            if (!ReadValue(prop + 0x18, next) || next == prop) break;
            prop = next;
        }
        uintptr_t super = 0;
        if (!ReadValue(cls + kStructSuperOffset, super) || super == cls) break;
        cls = super;
    }
    return 1;
}

int LuaUEFunctions(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    uintptr_t cls = 0;
    if (!IsCanonicalPtr(obj) || !ReadValue(obj + kObjectClassOffset, cls) || !IsCanonicalPtr(cls)) return luaL_error(L, "ue.functions: invalid object");
    lua_newtable(L);
    int index = 0;
    for (int depth = 0; depth < 32 && IsCanonicalPtr(cls); ++depth) {
        uintptr_t child = 0;
        if (ReadValue(cls + 0x48, child)) {
            for (int guard = 0; guard < 1024 && IsCanonicalPtr(child); ++guard) {
                std::string name;
                uintptr_t childClass = 0;
                std::string childClassName;
                if (GetUObjectName(child, name) && ReadValue(child + kObjectClassOffset, childClass) &&
                    IsCanonicalPtr(childClass) && GetUObjectName(childClass, childClassName) && childClassName == "Function") {
                    lua_createtable(L, 0, 3);
                    lua_pushlstring(L, name.data(), name.size()); lua_setfield(L, -2, "name");
                    lua_pushinteger(L, static_cast<lua_Integer>(child)); lua_setfield(L, -2, "address");
                    lua_pushinteger(L, depth); lua_setfield(L, -2, "depth");
                    lua_rawseti(L, -2, ++index);
                }
                uintptr_t next = 0;
                if (!ReadValue(child + 0x28, next) || next == child) break;
                child = next;
            }
        }
        uintptr_t super = 0;
        if (!ReadValue(cls + kStructSuperOffset, super) || super == cls) break;
        cls = super;
    }
    return 1;
}

int LuaUEFunction(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const char* name = luaL_checkstring(L, 2);
    const uintptr_t fn = FindGlassFunction(obj, name);
    if (!fn) lua_pushnil(L); else lua_pushinteger(L, static_cast<lua_Integer>(fn));
    return 1;
}

bool LuaUEReadPropValue(lua_State* L, uintptr_t addr, int size, const char* type) {
    if (!type || !*type) {
        if (size == 1) { uint8_t v = 0; if (!ReadValue(addr, v)) { lua_pushnil(L); return false; } lua_pushinteger(L, v); return true; }
        if (size == 2) { uint16_t v = 0; if (!ReadValue(addr, v)) { lua_pushnil(L); return false; } lua_pushinteger(L, v); return true; }
        if (size == 4) { uint32_t v = 0; if (!ReadValue(addr, v)) { lua_pushnil(L); return false; } lua_pushinteger(L, static_cast<lua_Integer>(v)); return true; }
        if (size == 8) { uint64_t v = 0; if (!ReadValue(addr, v)) { lua_pushnil(L); return false; } lua_pushinteger(L, static_cast<lua_Integer>(v)); return true; }
        if (size > 0 && size <= 4096) {
            std::string bytes(static_cast<size_t>(size), '\0');
            if (!SafeRead(addr, &bytes[0], bytes.size())) { lua_pushnil(L); return false; }
            lua_pushlstring(L, bytes.data(), bytes.size()); return true;
        }
        lua_pushnil(L); return false;
    }
    if (!strcmp(type, "u8")) { uint8_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushinteger(L,v); return true; }
    if (!strcmp(type, "i8")) { int8_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushinteger(L,v); return true; }
    if (!strcmp(type, "u16")) { uint16_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushinteger(L,v); return true; }
    if (!strcmp(type, "i16")) { int16_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushinteger(L,v); return true; }
    if (!strcmp(type, "u32")) { uint32_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushinteger(L,v); return true; }
    if (!strcmp(type, "i32")) { int32_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushinteger(L,v); return true; }
    if (!strcmp(type, "u64") || !strcmp(type, "ptr")) { uint64_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushinteger(L, static_cast<lua_Integer>(v)); return true; }
    if (!strcmp(type, "i64")) { int64_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushinteger(L,v); return true; }
    if (!strcmp(type, "bool")) { uint8_t v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushboolean(L, v != 0); return true; }
    if (!strcmp(type, "f32")) { float v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushnumber(L,v); return true; }
    if (!strcmp(type, "f64")) { double v=0; if (!ReadValue(addr,v)) { lua_pushnil(L); return false; } lua_pushnumber(L,v); return true; }
    if (!strcmp(type, "bytes")) {
        if (size <= 0 || size > 4096) { lua_pushnil(L); return false; }
        std::string bytes(static_cast<size_t>(size), '\0');
        if (!SafeRead(addr, &bytes[0], bytes.size())) { lua_pushnil(L); return false; }
        lua_pushlstring(L, bytes.data(), bytes.size()); return true;
    }
    if (!strcmp(type, "fstring")) {
        uintptr_t data = 0; int32_t count = 0;
        if (!ReadValue(addr, data) || !ReadValue(addr + 8, count) || count < 0 || count > 4096) { lua_pushnil(L); return false; }
        if (count <= 1) { lua_pushliteral(L, ""); return true; } // UE empty FString can have Num=0 or 1 with null Data
        if (!IsCanonicalPtr(data)) { lua_pushnil(L); return false; }
        std::wstring wide(static_cast<size_t>(count - 1), L'\0');
        if (!wide.empty() && !SafeRead(data, &wide[0], wide.size() * sizeof(wchar_t))) { lua_pushnil(L); return false; }
        const std::string utf8 = LuaWideToUtf8(wide);
        lua_pushlstring(L, utf8.data(), utf8.size()); return true;
    }
    if (!strcmp(type, "name")) {
        uint32_t nameIndex = 0;
        int32_t nameNumber = 0;
        std::string name;
        if (!ReadValue(addr, nameIndex) || !ReadValue(addr + 4, nameNumber) || !GetFNameText(nameIndex, name)) {
            lua_pushnil(L); return false;
        }
        if (nameNumber > 0) name += "_" + std::to_string(nameNumber - 1);
        lua_pushlstring(L, name.data(), name.size());
        return true;
    }
    if (!strcmp(type, "ftext")) {
        const std::string text = ResolveFTextUtf8(addr);
        if (text.empty()) { lua_pushnil(L); return false; }
        lua_pushlstring(L, text.data(), text.size());
        return true;
    }
    return luaL_error(L, "ue: unknown property type '%s'", type);
}

int LuaUEGet(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const char* propName = luaL_checkstring(L, 2);
    const char* type = luaL_optstring(L, 3, nullptr);
    int offset = 0, size = 0, dim = 0;
    if (!LuaGetPropertyByObject(obj, propName, offset, size, dim)) return luaL_error(L, "ue.get: property '%s' not found on %llX", propName, (unsigned long long)obj);
    if (size <= 0 || size > 4096 || offset < 0) { lua_pushnil(L); return 1; }
    LuaUEReadPropValue(L, obj + static_cast<uintptr_t>(offset), size, type);
    return 1;
}

int LuaUESet(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const char* propName = luaL_checkstring(L, 2);
    const char* type = luaL_optstring(L, 4, nullptr);
    int offset = 0, size = 0, dim = 0;
    if (!LuaGetPropertyByObject(obj, propName, offset, size, dim)) return luaL_error(L, "ue.set: property '%s' not found on %llX", propName, (unsigned long long)obj);
    if (size <= 0 || size > 8 || offset < 0) return luaL_error(L, "ue.set: only scalar properties <= 8 bytes supported (size=%d)", size);
    const uintptr_t addr = obj + static_cast<uintptr_t>(offset);
    bool ok = false;
    auto isFloaty = [](const char* t) { return t && (!strcmp(t, "f32") || !strcmp(t, "f64")); };
    const bool autoFloat = (!type || !*type) && !lua_isinteger(L, 3);
    if (isFloaty(type) || (autoFloat && size >= 4)) {
        const double d = luaL_checknumber(L, 3);
        if (size == 4) { const float v = static_cast<float>(d); ok = LuaRawWrite(addr, &v, sizeof(v)); }
        else if (size == 8) { ok = LuaRawWrite(addr, &d, sizeof(d)); }
    } else if (!type || !*type || !strcmp(type, "bool") || !strcmp(type, "u8") || !strcmp(type, "i8") ||
               !strcmp(type, "u16") || !strcmp(type, "i16") || !strcmp(type, "u32") || !strcmp(type, "i32") ||
               !strcmp(type, "u64") || !strcmp(type, "i64") || !strcmp(type, "ptr")) {
        const lua_Integer wide = lua_isboolean(L, 3) ? (lua_toboolean(L, 3) ? 1 : 0) : luaL_checkinteger(L, 3);
        if (size == 1) { const uint8_t v = static_cast<uint8_t>(wide); ok = LuaRawWrite(addr, &v, sizeof(v)); }
        else if (size == 2) { const uint16_t v = static_cast<uint16_t>(wide); ok = LuaRawWrite(addr, &v, sizeof(v)); }
        else if (size == 4) { const uint32_t v = static_cast<uint32_t>(wide); ok = LuaRawWrite(addr, &v, sizeof(v)); }
        else if (size == 8) { const uint64_t v = static_cast<uint64_t>(wide); ok = LuaRawWrite(addr, &v, sizeof(v)); }
    } else if (!strcmp(type, "f32") || !strcmp(type, "f64")) {
        // handled above
    } else {
        return luaL_error(L, "ue.set: unsupported type '%s'", type);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int LuaUECallRaw(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const uintptr_t fn = static_cast<uintptr_t>(luaL_checkinteger(L, 2));
    uintptr_t params = 0;
    if (!lua_isnoneornil(L, 3)) params = static_cast<uintptr_t>(luaL_checkinteger(L, 3));
    const bool ok = CallObjectUFunction(obj, fn, reinterpret_cast<void*>(params));
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

struct LuaUEParamInfo {
    int offset = 0;
    int size = 0;
    int arrayDim = 1;
    uint64_t flags = 0;
    uintptr_t prop = 0;
    std::string name;
};

bool LuaUEPropertyTypeName(uintptr_t prop, std::string& out) {
    out.clear();
    uintptr_t fieldClass = 0;
    uint32_t nameIndex = 0;
    if (!ReadValue(prop + 8, fieldClass) || !IsCanonicalPtr(fieldClass) || !ReadValue(fieldClass + 8, nameIndex)) return false;
    if (!GetFNameText(nameIndex, out)) return false;
    // Some callers present the base class name for object pointers.
    if (out.rfind("ObjectProperty", 0) == 0) return true;
    return true;
}

const char* LuaUEScalarHintFromPropertyType(const std::string& type, int size) {
    if (type == "FloatProperty") return "f32";
    if (type == "DoubleProperty") return "f64";
    if (type == "IntProperty") return "i32";
    if (type == "Int64Property") return "i64";
    if (type == "Int16Property") return "i16";
    if (type == "Int8Property") return "i8";
    if (type == "UInt16Property") return "u16";
    if (type == "UInt32Property") return "u32";
    if (type == "UInt64Property") return "u64";
    if (type == "BoolProperty") return "bool";
    if (type == "StrProperty") return "fstring";
    if (type == "ObjectProperty" || type == "ObjectPropertyBase" || type == "ClassProperty" ||
        type == "WeakObjectProperty" || type == "LazyObjectProperty") return "ptr";
    if (type == "ByteProperty" || type == "EnumProperty") {
        if (size == 1) return "u8";
        if (size == 2) return "u16";
        if (size == 4) return "u32";
        if (size == 8) return "u64";
    }
    return nullptr;
}

bool LuaUEPushPropertyValue(lua_State* L, const LuaUEParamInfo& p, uintptr_t addr, const std::string& overrideHint = "") {
    std::string type;
    LuaUEPropertyTypeName(p.prop, type);
    if (overrideHint == "bytes") return LuaUEReadPropValue(L, addr, p.size, "bytes");
    if (!overrideHint.empty()) return LuaUEReadPropValue(L, addr, p.size, overrideHint.c_str());
    if (type == "ArrayProperty") {
        uintptr_t inner = 0;
        int innerSize = 0;
        std::string innerName;
        if (!ReadValue(p.prop + 0x78, inner) || !IsCanonicalPtr(inner) ||
            !ReadValue(inner + 0x34, innerSize) ||
            !LuaGetFFieldName(inner, innerName)) { lua_pushnil(L); return false; }
        std::string innerType;
        LuaUEPropertyTypeName(inner, innerType);
        uintptr_t data = 0;
        int32_t num = 0;
        if (!ReadValue(addr, data) || !ReadValue(addr + 8, num) || num < 0 || num > 200000 || innerSize <= 0 || innerSize > 4096) {
            lua_pushnil(L); return false;
        }
        if (num > 0 && !IsCanonicalPtr(data)) { lua_pushnil(L); return false; }
        lua_createtable(L, num, 0);
        for (int32_t i = 0; i < num; ++i) {
            const uintptr_t element = data + static_cast<uintptr_t>(i) * static_cast<uintptr_t>(innerSize);
            if (innerType == "TextProperty") {
                const std::string text = ResolveFTextUtf8(element);
                if (!text.empty()) lua_pushlstring(L, text.data(), text.size());
                else if (innerSize <= 4096) {
                    std::string bytes(static_cast<size_t>(innerSize), '\0');
                    if (SafeRead(element, &bytes[0], bytes.size())) lua_pushlstring(L, bytes.data(), bytes.size());
                    else lua_pushnil(L);
                } else lua_pushnil(L);
            } else if (innerType == "StructProperty" || innerType == "MapProperty" || innerType == "SetProperty") {
                if (innerSize <= 4096) {
                    std::string bytes(static_cast<size_t>(innerSize), '\0');
                    if (SafeRead(element, &bytes[0], bytes.size())) lua_pushlstring(L, bytes.data(), bytes.size());
                    else lua_pushnil(L);
                } else lua_pushnil(L);
            } else if (innerType == "NameProperty" && innerSize == 8) {
                uint32_t nameIndex = 0; int32_t number = 0; std::string name;
                if (!ReadValue(element, nameIndex) || !ReadValue(element + 4, number) || !GetFNameText(nameIndex, name)) lua_pushnil(L);
                else {
                    if (number > 0) name += "_" + std::to_string(number - 1);
                    lua_pushlstring(L, name.data(), name.size());
                }
            } else {
                const char* hint = LuaUEScalarHintFromPropertyType(innerType, innerSize);
                if (!hint && (innerType == "ObjectProperty" || innerType == "ObjectPropertyBase")) hint = "ptr";
                LuaUEReadPropValue(L, element, innerSize, hint);
            }
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        return true;
    }
    if (type == "TextProperty") {
        const std::string text = ResolveFTextUtf8(addr);
        if (!text.empty()) { lua_pushlstring(L, text.data(), text.size()); return true; }
        return LuaUEReadPropValue(L, addr, p.size, "bytes");
    }
    if (type == "StructProperty" || type == "MapProperty" || type == "SetProperty") {
        return LuaUEReadPropValue(L, addr, p.size, "bytes");
    }
    if (type == "NameProperty" && p.size == 8) {
        uint32_t nameIndex = 0; int32_t number = 0; std::string name;
        if (ReadValue(addr, nameIndex) && ReadValue(addr + 4, number) && GetFNameText(nameIndex, name)) {
            if (number > 0) name += "_" + std::to_string(number - 1);
            lua_pushlstring(L, name.data(), name.size());
            return true;
        }
        lua_pushnil(L); return false;
    }
    const char* hint = LuaUEScalarHintFromPropertyType(type, p.size);
    return LuaUEReadPropValue(L, addr, p.size, hint);
}

// v0.26.0: construct a real FText from a Lua UTF-8 string using
// UKismetTextLibrary::Conv_StringToText (FString in @0, FText return @0x10).
bool LuaUEMakeFTextFromLuaString(const char* utf8, size_t len, uint8_t* out16, std::vector<std::vector<wchar_t>>& wideBuffers) {
    const uintptr_t cdo = g_kismetTextCdo.load();
    if (cdo == 0) return false;
    static uintptr_t convFn = 0;
    if (convFn == 0) convFn = FindGlassFunction(cdo, "Conv_StringToText");
    if (convFn == 0) return false;
    std::wstring w = ConfigPathUtf8ToWide(std::string(utf8, len));
    w.push_back(L'\0');
    wideBuffers.push_back(std::vector<wchar_t>(w.begin(), w.end()));
    struct RawFString { wchar_t* data; int32_t num; int32_t max; };
    struct RawFText { uint8_t bytes[16]; };
    struct MakeParams { RawFString inString; RawFText returnValue; };
    static_assert(offsetof(MakeParams, returnValue) == 0x10);
    MakeParams params{};
    params.inString.data = wideBuffers.back().data();
    params.inString.num = static_cast<int32_t>(wideBuffers.back().size());
    params.inString.max = params.inString.num;
    if (!CallObjectUFunction(cdo, convFn, &params)) return false;
    memcpy(out16, params.returnValue.bytes, 16);
    return true;
}

// v0.25.0: type-aware ue.get. With no explicit type, arrays decode to Lua tables,
// Name/FText decode to strings, structs/maps fall back to raw byte strings.
int LuaUEGetValue(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    const char* propName = luaL_checkstring(L, 2);
    const char* type = luaL_optstring(L, 3, nullptr);
    int offset = 0, size = 0, dim = 0;
    uintptr_t prop = 0;
    if (!LuaGetPropertyByObject(obj, propName, offset, size, dim, &prop)) {
        return luaL_error(L, "ue.get: property '%s' not found on %llX", propName, (unsigned long long)obj);
    }
    if (offset < 0 || size <= 0 || size > 65536) { lua_pushnil(L); return 1; }
    if (type && *type) {
        LuaUEReadPropValue(L, obj + static_cast<uintptr_t>(offset), size, type);
        return 1;
    }
    LuaUEParamInfo info;
    info.prop = prop;
    info.offset = offset;
    info.size = size;
    info.arrayDim = dim;
    info.name = propName;
    LuaUEPushPropertyValue(L, info, obj + static_cast<uintptr_t>(offset));
    return 1;
}

// Generic reflected UFunction call (v0.23.0; TArray/Out added in v0.22.0):
//   local ok, ret, outs = ue.call(obj, "FuncName", {arg1, ...}, {rettype="f32"})
// Supports scalar/FString/struct-raw inputs, TArray inputs (simple element types),
// ReturnValue (scalar or TArray), pure Out params and non-const ref params via outs table.
int LuaUECall(lua_State* L) {
    const uintptr_t obj = static_cast<uintptr_t>(luaL_checkinteger(L, 1));
    uintptr_t fn = 0;
    if (lua_type(L, 2) == LUA_TSTRING) fn = FindGlassFunction(obj, lua_tostring(L, 2));
    else fn = static_cast<uintptr_t>(luaL_checkinteger(L, 2));
    if (!IsCanonicalPtr(obj) || !IsCanonicalPtr(fn)) { lua_pushboolean(L, 0); lua_pushnil(L); lua_newtable(L); return 3; }

    std::vector<LuaUEParamInfo> props;
    uintptr_t prop = 0;
    if (ReadValue(fn + 0x50, prop) && IsCanonicalPtr(prop)) {
        for (int guard = 0; guard < 512 && IsCanonicalPtr(prop); ++guard) {
            LuaUEParamInfo p;
            p.prop = prop;
            if (!LuaGetFFieldName(prop, p.name)) break;
            if (!ReadValue(prop + 0x30, p.arrayDim) || !ReadValue(prop + 0x34, p.size) ||
                !ReadValue(prop + 0x44, p.offset) || !ReadValue(prop + 0x38, p.flags)) break;
            props.push_back(p);
            uintptr_t next = 0;
            if (!ReadValue(prop + 0x18, next) || next == prop) break;
            prop = next;
        }
    }
    std::vector<LuaUEParamInfo> inputs;
    std::vector<LuaUEParamInfo> outputs;
    LuaUEParamInfo ret;
    bool hasRet = false;
    for (const LuaUEParamInfo& p : props) {
        if ((p.flags & 0x400ULL) != 0 || p.name == "ReturnValue") { ret = p; hasRet = true; continue; }
        const bool constParm = (p.flags & 0x2ULL) != 0;
        const bool outFlag = (p.flags & 0x100ULL) != 0;
        const bool referenceParm = (p.flags & 0x8000000ULL) != 0;
        if (outFlag && !constParm) {
            // Pure OutParm is not consumed from args. A non-const ReferenceParm is in/out:
            // caller passes its initial value and also gets it back in outs.
            if (referenceParm) inputs.push_back(p);
            outputs.push_back(p);
            continue;
        }
        inputs.push_back(p);
    }
    const auto byOffset = [](const LuaUEParamInfo& a, const LuaUEParamInfo& b) { return a.offset < b.offset; };
    std::sort(inputs.begin(), inputs.end(), byOffset);
    std::sort(outputs.begin(), outputs.end(), byOffset);
    const bool hasArgs = !lua_isnoneornil(L, 3);
    if (hasArgs && !lua_istable(L, 3)) return luaL_error(L, "ue.call: args must be a table (or nil)");
    const int nargs = hasArgs ? static_cast<int>(lua_rawlen(L, 3)) : 0;
    if (nargs < static_cast<int>(inputs.size())) {
        return luaL_error(L, "ue.call: function needs %d input args, got %d", static_cast<int>(inputs.size()), nargs);
    }
    int total = 0;
    for (const LuaUEParamInfo& p : props) {
        if (p.offset < 0 || p.size < 0 || p.offset + p.size > 65536) return luaL_error(L, "ue.call: bad parameter layout");
        total = std::max(total, p.offset + p.size);
    }
    std::vector<uint8_t> buffer(static_cast<size_t>(std::max(total, 1)), 0);
    std::vector<std::vector<wchar_t>> wideBuffers;
    std::vector<std::vector<uint8_t>> arrayBuffers;

    for (size_t ai = 0; ai < inputs.size(); ++ai) {
        const LuaUEParamInfo& p = inputs[ai];
        const int top = lua_gettop(L);
        lua_rawgeti(L, 3, static_cast<lua_Integer>(ai + 1));
        const int argIndex = lua_gettop(L);
        int valueIndex = argIndex;
        std::string typeHint;
        bool wrapped = false;
        if (lua_istable(L, argIndex)) {
            lua_getfield(L, argIndex, "value");
            if (!lua_isnil(L, -1)) {
                wrapped = true;
                valueIndex = lua_gettop(L);
                lua_getfield(L, argIndex, "type");
                if (lua_isstring(L, -1)) typeHint = lua_tostring(L, -1);
                lua_pop(L, 1);
            } else {
                lua_pop(L, 1);
            }
        }
        auto restore = [&]() { lua_settop(L, top); };
        auto fail = [&](const std::string& msg) -> int { lua_settop(L, top); return luaL_error(L, "ue.call arg %zu (%s): %s", ai + 1, p.name.c_str(), msg.c_str()); };
        uint8_t* dst = buffer.data() + p.offset;
        std::string propType;
        LuaUEPropertyTypeName(p.prop, propType);

        if (propType == "ArrayProperty" && typeHint != "bytes") {
            if (!lua_istable(L, valueIndex)) return fail("TArray parameter expects a Lua array table");
            uintptr_t inner = 0;
            int innerSize = 0;
            std::string innerName;
            if (!ReadValue(p.prop + 0x78, inner) || !IsCanonicalPtr(inner) ||
                !ReadValue(inner + 0x34, innerSize) || !LuaGetFFieldName(inner, innerName)) return fail("cannot read TArray Inner FProperty");
            std::string innerType;
            LuaUEPropertyTypeName(inner, innerType);
            if (innerSize <= 0 || innerSize > 4096) return fail("bad TArray element size");
            const int count = static_cast<int>(lua_rawlen(L, valueIndex));
            if (count < 0 || count > 200000 || static_cast<size_t>(count) * innerSize > 16ull * 1024 * 1024) return fail("TArray too large");
            std::vector<uint8_t> storage(static_cast<size_t>(count) * static_cast<size_t>(innerSize), 0);
            for (int i = 1; i <= count; ++i) {
                lua_rawgeti(L, valueIndex, i);
                const int elemIndex = lua_gettop(L);
                uint8_t* elem = storage.data() + static_cast<size_t>(i - 1) * static_cast<size_t>(innerSize);
                if (innerType == "FloatProperty" && innerSize == 4) {
                    const float v = static_cast<float>(luaL_checknumber(L, elemIndex)); memcpy(elem, &v, 4);
                } else if (innerType == "DoubleProperty" && innerSize == 8) {
                    const double v = luaL_checknumber(L, elemIndex); memcpy(elem, &v, 8);
                } else if (innerType == "BoolProperty" && innerSize == 1) {
                    uint8_t v = lua_toboolean(L, elemIndex) ? 1 : 0; memcpy(elem, &v, 1);
                } else if (innerType == "StrProperty" && innerSize == 16) {
                    size_t len = 0;
                    const char* s = luaL_checklstring(L, elemIndex, &len);
                    std::wstring w = ConfigPathUtf8ToWide(std::string(s, len));
                    w.push_back(L'\0');
                    wideBuffers.push_back(std::vector<wchar_t>(w.begin(), w.end()));
                    wchar_t* data = wideBuffers.back().data();
                    const int32_t n = static_cast<int32_t>(wideBuffers.back().size());
                    const int32_t cap = n;
                    memcpy(elem, &data, sizeof(data)); memcpy(elem + 8, &n, 4); memcpy(elem + 12, &cap, 4);
                } else if (innerType == "TextProperty" && innerSize == 16 && lua_type(L, elemIndex) == LUA_TSTRING) {
                    size_t len = 0;
                    const char* s = luaL_checklstring(L, elemIndex, &len);
                    if (!LuaUEMakeFTextFromLuaString(s, len, elem, wideBuffers)) return fail("Conv_StringToText failed for TArray<FText> element");
                } else if (innerType == "StructProperty" || innerType == "TextProperty" || innerType == "MapProperty" || innerType == "SetProperty") {
                    size_t len = 0;
                    const char* s = luaL_checklstring(L, elemIndex, &len);
                    if (len != static_cast<size_t>(innerSize)) return fail("raw struct/Text TArray element needs exactly " + std::to_string(innerSize) + " bytes");
                    memcpy(elem, s, len);
                } else if (innerType == "NameProperty" && innerSize == 8) {
                    size_t len = 0;
                    const char* s = luaL_checklstring(L, elemIndex, &len);
                    uint32_t nameIndex = 0;
                    int32_t nameNumber = 0;
                    if (!LuaResolveFNameString(std::string(s, len), nameIndex, nameNumber)) return fail("FName not found in pool: " + std::string(s, len));
                    memcpy(elem, &nameIndex, 4);
                    memcpy(elem + 4, &nameNumber, 4);
                } else {
                    const char* hint = LuaUEScalarHintFromPropertyType(innerType, innerSize);
                    const bool isIntegerHint = hint && (strcmp(hint, "ptr") == 0 || hint[0] == 'i' || hint[0] == 'u');
                    if (!isIntegerHint) return fail("unsupported TArray element type " + innerType + " size=" + std::to_string(innerSize));
                    if (innerSize != 1 && innerSize != 2 && innerSize != 4 && innerSize != 8) return fail("TArray integer element has bad size");
                    const uint64_t wide = static_cast<uint64_t>(luaL_checkinteger(L, elemIndex));
                    memcpy(elem, &wide, static_cast<size_t>(innerSize));
                }
                lua_pop(L, 1);
            }
            arrayBuffers.push_back(std::move(storage));
            uint8_t* arrayData = arrayBuffers.back().empty() ? nullptr : arrayBuffers.back().data();
            const int32_t num = count, max = count;
            memcpy(dst, &arrayData, sizeof(arrayData));
            memcpy(dst + 8, &num, 4);
            memcpy(dst + 12, &max, 4);
            restore();
            continue;
        }
        if (typeHint == "bytes") {
            size_t len = 0;
            const char* s = luaL_checklstring(L, valueIndex, &len);
            if (len != static_cast<size_t>(p.size)) return fail("bytes argument needs exactly " + std::to_string(p.size) + " bytes");
            memcpy(dst, s, len);
            restore();
            continue;
        }
        const char* mapped = LuaUEScalarHintFromPropertyType(propType, p.size);
        std::string effectiveType = typeHint.empty() && mapped ? mapped : typeHint;
        if (propType == "NameProperty" && p.size == 8 && typeHint.empty() && lua_type(L, valueIndex) == LUA_TSTRING) {
            size_t len = 0;
            const char* s = luaL_checklstring(L, valueIndex, &len);
            uint32_t nameIndex = 0;
            int32_t nameNumber = 0;
            if (!LuaResolveFNameString(std::string(s, len), nameIndex, nameNumber)) return fail("FName not found in pool: " + std::string(s, len));
            memcpy(dst, &nameIndex, 4);
            memcpy(dst + 4, &nameNumber, 4);
            restore();
            continue;
        }
        if (effectiveType == "fstring") {
            if (p.size != 16) return fail("FString property must be 16 bytes");
            size_t len = 0;
            const char* s = luaL_checklstring(L, valueIndex, &len);
            std::wstring w = ConfigPathUtf8ToWide(std::string(s, len));
            w.push_back(L'\0');
            wideBuffers.push_back(std::vector<wchar_t>(w.begin(), w.end()));
            wchar_t* data = wideBuffers.back().data();
            const int32_t count = static_cast<int32_t>(wideBuffers.back().size());
            const int32_t cap = count;
            memcpy(dst, &data, sizeof(data));
            memcpy(dst + 8, &count, sizeof(count));
            memcpy(dst + 12, &cap, sizeof(cap));
            restore();
            continue;
        }
        if (propType == "TextProperty" && p.size == 16 && (typeHint.empty() || typeHint == "ftext") && lua_type(L, valueIndex) == LUA_TSTRING) {
            size_t len = 0;
            const char* s = luaL_checklstring(L, valueIndex, &len);
            if (!LuaUEMakeFTextFromLuaString(s, len, dst, wideBuffers)) return fail("Conv_StringToText failed (KismetTextLibrary CDO not ready?)");
            restore();
            continue;
        }
        if ((propType == "StructProperty" || propType == "TextProperty") && typeHint.empty() && lua_isstring(L, valueIndex)) {
            size_t len = 0;
            const char* s = luaL_checklstring(L, valueIndex, &len);
            if (len != static_cast<size_t>(p.size)) return fail("raw "+propType+" argument needs exactly " + std::to_string(p.size) + " bytes");
            memcpy(dst, s, len);
            restore();
            continue;
        }
        if (effectiveType == "f32") {
            if (p.size != 4) return fail("f32 needs a 4-byte property");
            const float v = static_cast<float>(luaL_checknumber(L, valueIndex));
            memcpy(dst, &v, 4);
            restore();
            continue;
        }
        if (effectiveType == "f64") {
            if (p.size != 8) return fail("f64 needs an 8-byte property");
            const double v = luaL_checknumber(L, valueIndex);
            memcpy(dst, &v, 8);
            restore();
            continue;
        }
        const bool explicitInteger = effectiveType == "i8" || effectiveType == "u8" || effectiveType == "i16" || effectiveType == "u16" ||
                                     effectiveType == "i32" || effectiveType == "u32" || effectiveType == "i64" || effectiveType == "u64" || effectiveType == "ptr";
        if (explicitInteger) {
            if (p.size != 1 && p.size != 2 && p.size != 4 && p.size != 8) return fail("integer argument needs 1/2/4/8 byte property");
            const lua_Integer wide = lua_isboolean(L, valueIndex) ? (lua_toboolean(L, valueIndex) ? 1 : 0) : luaL_checkinteger(L, valueIndex);
            const uint64_t uv = static_cast<uint64_t>(wide);
            memcpy(dst, &uv, static_cast<size_t>(p.size));
            restore();
            continue;
        }
        if (effectiveType == "bool") {
            uint8_t v = lua_toboolean(L, valueIndex) ? 1 : 0;
            if (p.size >= 1) memcpy(dst, &v, 1);
            restore();
            continue;
        }
        // Unknown property type: keep the old size-based number heuristic.
        const bool plainInteger = effectiveType.empty() && (lua_isinteger(L, valueIndex) || lua_isboolean(L, valueIndex));
        const bool plainFloat = effectiveType.empty() && !plainInteger && lua_isnumber(L, valueIndex);
        if (plainFloat) {
            if (p.size == 4) { const float v = static_cast<float>(lua_tonumber(L, valueIndex)); memcpy(dst, &v, 4); }
            else if (p.size == 8) { const double v = lua_tonumber(L, valueIndex); memcpy(dst, &v, 8); }
            else return fail("float argument must map to 4/8 byte property");
            restore();
            continue;
        }
        if (plainInteger) {
            if (p.size != 1 && p.size != 2 && p.size != 4 && p.size != 8) return fail("integer argument needs 1/2/4/8 byte property");
            const lua_Integer wide = lua_isboolean(L, valueIndex) ? (lua_toboolean(L, valueIndex) ? 1 : 0) : lua_tointeger(L, valueIndex);
            const uint64_t uv = static_cast<uint64_t>(wide);
            memcpy(dst, &uv, static_cast<size_t>(p.size));
            restore();
            continue;
        }
        restore();
        return fail("unsupported argument type='" + propType + "' size=" + std::to_string(p.size) + " (use raw bytes or ue.call_raw)");
    }

    const bool called = CallObjectUFunction(obj, fn, buffer.data());
    if (!called) { lua_pushboolean(L, 0); lua_pushnil(L); lua_newtable(L); return 3; }
    lua_pushboolean(L, 1);
    std::string retType;
    if (lua_istable(L, 4)) {
        lua_getfield(L, 4, "rettype");
        if (lua_isstring(L, -1)) retType = lua_tostring(L, -1);
        lua_pop(L, 1);
    }
    if (!hasRet) {
        lua_pushnil(L);
    } else if (!retType.empty()) {
        LuaUEReadPropValue(L, reinterpret_cast<uintptr_t>(buffer.data() + ret.offset), ret.size, retType.c_str());
    } else {
        LuaUEPushPropertyValue(L, ret, reinterpret_cast<uintptr_t>(buffer.data() + ret.offset));
    }
    lua_newtable(L);
    for (const LuaUEParamInfo& p : outputs) {
        LuaUEPushPropertyValue(L, p, reinterpret_cast<uintptr_t>(buffer.data() + p.offset));
        lua_setfield(L, -2, p.name.c_str());
    }
    return 3;
}

int g_mainUiActiveTab = 0;
int g_mainUiLastLoggedTab = -1;
float g_mainUiLastLoggedWidth = -1.0f;

void DrawOverlay() {
    EnsureLuaInitialized();
    const std::vector<GlassInfo> cups = SnapshotGlasses();
    if (g_showOverlay) {
        // v0.31.6: main panel is freely resizable. No AlwaysAutoResize / automatic
        // size constraints — ImGui's normal drag handles control both width and height.
        const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
        const float defaultW = std::min(540.0f, std::max(360.0f, displaySize.x - 36.0f));
        const float defaultH = std::min(660.0f, std::max(320.0f, displaySize.y - 100.0f));
        ImGui::SetNextWindowPos(ImVec2(18.0f, 88.0f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(defaultW, defaultH), ImGuiCond_FirstUseEver);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("PGST Mod · 酒鬼女神的酒诡", nullptr, flags)) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 0.56f, 0.74f, 1.0f));
            ImGui::TextUnformatted("PGST Mod  v0.31.8");
            ImGui::PopStyleColor();

            const bool hp = (*g_hookPlayerSlot != 0);
            const bool ho = (*g_hookOtherSlot != 0);
            ImGui::SameLine();
            if (hp && ho) ImGui::TextColored(ImVec4(0.42f, 0.92f, 0.78f, 1.0f), "● Hook 就绪");
            else if (hp || ho) ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.40f, 1.0f), "◐ Hook 一半");
            else ImGui::TextDisabled("○ 自动扫描中");

            // Do NOT anchor this to GetWindowWidth(): that fed the old width back into
            // ContentSizeIdeal and prevented AlwaysAutoResize from shrinking on tab switch.
            ImGui::SameLine();
            ImGui::TextDisabled("  |  Insert 隐藏");

            ImGui::Separator();
            if (ImGui::BeginTabBar("##MainTabs", ImGuiTabBarFlags_None)) {
                // Only the (potentially very long) hand tab uses a bounded inner scroll area.
                // Other tabs auto-size so the window stays compact and the tab bar never scrolls.
                const float handBodyHeight = std::clamp(ImGui::GetIO().DisplaySize.y - 250.0f, 260.0f, 540.0f);

                if (ImGui::BeginTabItem("酒量")) {
                    g_mainUiActiveTab = 0;
                    DrawSide(0);
                    ImGui::Separator();
                    DrawSide(1);
                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.67f, 0.59f, 0.70f, 1.0f));
                    MainTextWrapped("勾选＝锁定（持续强制）；先勾选再取消＝应用一次（写入的值保留）。");
                    ImGui::PopStyleColor();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("酒透视")) {
                    g_mainUiActiveTab = 1;
                    DrawCupControls(cups);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("手牌")) {
                    g_mainUiActiveTab = 2;
                    ImGui::BeginChild("##tabBodyHand", ImVec2(0.0f, handBodyHeight), false);
                    DrawHandControls();
                    ImGui::Spacing();
                    DrawSkillBookControls();
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("成长")) {
                    g_mainUiActiveTab = 3;
                    DrawPlayerProgress();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("脚本")) {
                    g_mainUiActiveTab = 4;
                    DrawLuaControls();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("杂项")) {
                    g_mainUiActiveTab = 5;
                    DrawMiscControls();
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
            const float mainW = ImGui::GetWindowWidth();
            if (g_mainUiLastLoggedWidth < 0.0f || std::fabs(mainW - g_mainUiLastLoggedWidth) > 0.5f ||
                g_mainUiActiveTab != g_mainUiLastLoggedTab) {
                Log("MAINUI: activeTab=%d width=%.1f", g_mainUiActiveTab, mainW);
                g_mainUiLastLoggedTab = g_mainUiActiveTab;
                g_mainUiLastLoggedWidth = mainW;
            }
        }
        ImGui::End();
    }
    // Lua.on_draw callbacks run in the same ImGui frame. They can draw their own
    // windows even when the built-in PGST Mod menu is hidden with Insert.
    LuaPollEvents();
    LuaRunTimers();
    LuaRunDrawCallbacks();
    // Independent of Insert: the indicator and the green boxes have separate switches.
    DrawCupIndicator(cups);
    DrawCupEspBoxes(cups);
}

LRESULT CALLBACK UiWndProcHook(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_unloading.load(std::memory_order_acquire)) {
        return CallWindowProcW(g_origWndProc, hWnd, msg, wParam, lParam);
    }
    if (msg == WM_MOUSEWHEEL && g_luaReady) {
        g_luaPendingWheelDelta.fetch_add(GET_WHEEL_DELTA_WPARAM(wParam));
    }
    // Lua windows keep drawing after the built-in menu is hidden; they still need
    // ImGui to receive mouse/keyboard input in that state.
    bool luaHasDrawWindows = false;
    {
        std::unique_lock<std::recursive_timed_mutex> luaLock(g_luaApiMutex, std::try_to_lock);
        if (luaLock.owns_lock()) luaHasDrawWindows = g_luaReady && !g_luaDrawCallbacks.empty();
    }
    if ((g_showOverlay || luaHasDrawWindows) && ImGui::GetCurrentContext() != nullptr) {
        const LRESULT r = ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam);
        ImGuiIO& io = ImGui::GetIO();
        const bool mouseMsg = (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
                              msg == WM_MOUSEHWHEEL || msg == WM_MOUSELEAVE ||
                              msg == WM_NCMOUSEMOVE || msg == WM_NCMOUSELEAVE;
        const bool keyMsg = (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) ||
                            msg == WM_CHAR || msg == WM_SYSCHAR || msg == WM_IME_CHAR ||
                            msg == WM_IME_COMPOSITION;
        if ((mouseMsg && io.WantCaptureMouse) || (keyMsg && io.WantCaptureKeyboard)) return 1;
        if (r != 0) return r;
    }
    return CallWindowProcW(g_origWndProc, hWnd, msg, wParam, lParam);
}

void InitImGuiOnGame(IDXGISwapChain* swap) {
    ID3D11Device* device = nullptr;
    if (FAILED(swap->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) || !device) {
        return;
    }
    ID3D11DeviceContext* context = nullptr;
    device->GetImmediateContext(&context);
    if (!context) { device->Release(); return; }
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swap->GetDesc(&desc)) || !desc.OutputWindow) {
        context->Release(); device->Release(); return;
    }
    g_d3dDevice = device;
    g_d3dContext = context;
    g_gameHwnd = desc.OutputWindow;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ImFont* font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msyh.ttc", 17.0f, nullptr,
                                                io.Fonts->GetGlyphRangesChineseFull());
    if (!font) {
        Log("warning: msyh.ttc load failed, using default font");
        io.Fonts->AddFontDefault();
    }
    ImGui::StyleColorsDark();
    ApplyTrainerColors();

    ImGui_ImplWin32_Init(g_gameHwnd);
    ImGui_ImplDX11_Init(g_d3dDevice, g_d3dContext);

    g_origWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        g_gameHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&UiWndProcHook)));
    if (!g_origWndProc) Log("SetWindowLongPtrW(GWLP_WNDPROC) failed err=%lu", GetLastError());
    g_imguiInited = true;
    Log("ImGui initialized on game device=%p ctx=%p hwnd=%p wndproc=%p -> %p",
        g_d3dDevice, g_d3dContext, g_gameHwnd, g_origWndProc, &UiWndProcHook);
}

void RenderOverlayFrame(IDXGISwapChain* swap) {
    if (g_traceStage == 0) { Log("trace: before ImGui_ImplDX11_NewFrame"); g_traceStage = 1; }
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    {
        static bool loggedDisplay = false;
        if (!loggedDisplay) {
            const ImVec2 ds = ImGui::GetIO().DisplaySize;
            Log("ImGui display size = %.1f x %.1f", ds.x, ds.y);
            loggedDisplay = true;
        }
    }
    if (g_traceStage == 1) { Log("trace: NewFrame ok"); g_traceStage = 2; }
    DrawOverlay();
    if (g_traceStage == 2) { Log("trace: DrawOverlay ok"); g_traceStage = 3; }
    ImGui::Render();
    if (g_traceStage == 3) { Log("trace: ImGui::Render ok"); g_traceStage = 4; }
    ID3D11Texture2D* backBuffer = nullptr;
    if (SUCCEEDED(swap->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) && backBuffer) {
        ID3D11RenderTargetView* rtv = nullptr;
        if (SUCCEEDED(g_d3dDevice->CreateRenderTargetView(backBuffer, nullptr, &rtv)) && rtv) {
            if (g_traceStage == 4) { Log("trace: backbuffer+rtv ok"); g_traceStage = 5; }
            g_d3dContext->OMSetRenderTargets(1, &rtv, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (g_traceStage == 5) { Log("trace: RenderDrawData ok"); g_traceStage = 6; }
            rtv->Release();
        }
        backBuffer->Release();
    }
}

void EnforceOverrides() {
    // Publish current lock targets for the injected writer stub. Values first, flags last.
    *g_hookPlayerLockValue = g_ui[0].curField;
    *g_hookOtherLockValue = g_ui[1].curField;
    *g_hookPlayerLockFlag = g_ui[0].lockCurrent ? 1 : 0;
    *g_hookOtherLockFlag = g_ui[1].lockCurrent ? 1 : 0;

    for (int side = 0; side < 2; ++side) {
        const uintptr_t addr = ActiveAddrForSide(side);
        if (addr == 0) continue;
        StatusView s;
        if (!LoadStatus(addr, s)) continue;

        // Lock: keep current at the typed value even if the game writes through another path.
        if (g_ui[side].lockCurrent && s.current != g_ui[side].curField) {
            SetCurrent(addr, g_ui[side].curField);
        }

        // Max Apply: once applied, continuously re-assert the forced max (e.g. across rounds).
        if (g_ui[side].forceMax && s.max != g_ui[side].maxField) {
            SetMax(addr, g_ui[side].maxField);
        }
    }
}

// ---------- unload: restore hooks, stop worker, destroy overlay, free the DLL ----------
void RestorePresentHook() {
    if (g_presentVtableSlot == nullptr || g_origPresent == nullptr) return;
    DWORD oldProtect = 0;
    if (!VirtualProtect(g_presentVtableSlot, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
        Log("UNLOAD: VirtualProtect Present slot failed err=%lu", GetLastError());
        return;
    }
    *g_presentVtableSlot = reinterpret_cast<void*>(g_origPresent);
    VirtualProtect(g_presentVtableSlot, sizeof(void*), oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), g_presentVtableSlot, sizeof(void*));
    g_presentVtableSlot = nullptr;
    Log("UNLOAD: Present vtable restored");
}

void RestoreDrinkHook() {
    if (!g_drinkHookInstalled || g_hookSite == 0) return;
    // Let any in-flight invocation pass through untouched before restoring the site.
    if (g_hookPlayerLockFlag) *g_hookPlayerLockFlag = 0;
    if (g_hookOtherLockFlag) *g_hookOtherLockFlag = 0;
    DWORD oldProtect = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(g_hookSite), 6, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("UNLOAD: VirtualProtect drink site failed err=%lu", GetLastError());
        return;
    }
    memcpy(reinterpret_cast<void*>(g_hookSite), g_originalHookBytes, 6);
    VirtualProtect(reinterpret_cast<void*>(g_hookSite), 6, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<LPCVOID>(g_hookSite), 6);
    g_drinkHookInstalled = false;
    Log("UNLOAD: drink hook restored at %llX", (unsigned long long)g_hookSite);
}

void ShutdownImGuiForUnload() {
    if (!g_imguiInited) return;
    g_imguiInited = false;
    LuaFlushInputReleases();
    LuaReleaseTextures();
    LuaReleaseMedia();
    LuaShutdownRuntime();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (g_d3dContext) { g_d3dContext->Release(); g_d3dContext = nullptr; }
    if (g_d3dDevice) { g_d3dDevice->Release(); g_d3dDevice = nullptr; }
    Log("UNLOAD: ImGui context destroyed");
}

DWORD WINAPI UnloadWorker(LPVOID param) {
    const uintptr_t cave = reinterpret_cast<uintptr_t>(param);
    // We are still on the Present call path for one frame. Give that call time to
    // unwind completely before unmapping the module that owns the return address.
    Sleep(1500);
    if (cave) VirtualFree(reinterpret_cast<void*>(cave), 0, MEM_RELEASE);
    Log("UNLOAD: worker freeing module self=%p", g_self);
    if (g_logHandle != INVALID_HANDLE_VALUE) {
        CloseHandle(g_logHandle);
        g_logHandle = INVALID_HANDLE_VALUE;
    }
    FreeLibraryAndExitThread(g_self, 0);
}

HRESULT FinishUnload(IDXGISwapChain* swap, UINT syncInterval, UINT flags) {
    Log("UNLOAD: requested from UI");
    g_unloading.store(true, std::memory_order_release);
    g_unloadRequested.store(false);
    g_discoveryStop.store(true);

    RestorePresentHook();
    RestoreDrinkHook();
    if (g_gameHwnd && g_origWndProc) {
        SetLastError(0);
        const LONG_PTR prev = SetWindowLongPtrW(
            g_gameHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_origWndProc));
        Log("UNLOAD: WndProc restored prev=%p orig=%p err=%lu", reinterpret_cast<void*>(prev),
            reinterpret_cast<void*>(g_origWndProc), GetLastError());
    }

    // The scanner is detached; wait for its loop to observe the stop flag and exit.
    for (int i = 0; i < 1000 && !g_discoveryExited.load(std::memory_order_acquire); ++i) {
        Sleep(10);
    }
    if (!g_discoveryExited.load(std::memory_order_acquire)) {
        Log("UNLOAD: scanner has not exited yet; waiting before module free");
        while (!g_discoveryExited.load(std::memory_order_acquire)) Sleep(10);
    }
    Log("UNLOAD: scanner stopped");

    ShutdownImGuiForUnload();
    g_showOverlay = false;
    g_showIndicator = false;
    g_showEspBoxes = false;

    const uintptr_t cave = g_hookCave;
    g_hookCave = 0;
    HANDLE worker = CreateThread(nullptr, 0, UnloadWorker, reinterpret_cast<LPVOID>(cave), 0, nullptr);
    if (worker) {
        CloseHandle(worker);
        Log("UNLOAD: hooks restored, module free scheduled");
    } else {
        Log("UNLOAD: CreateThread failed err=%lu; hooks are off but module stays loaded", GetLastError());
    }

    // The current call still has to go back through the game; the worker waits 1.5 s
    // so this frame has long returned before FreeLibraryAndExitThread.
    HRESULT hr = g_origPresent ? g_origPresent(swap, syncInterval, flags) : S_OK;
    g_presentInFlight.fetch_sub(1);
    return hr;
}

HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* swap, UINT syncInterval, UINT flags) {
    if (g_unloading.load(std::memory_order_acquire)) return g_origPresent(swap, syncInterval, flags);
    g_presentInFlight.fetch_add(1);
    // Pending key-up / mouse-up from input.key_tap / input.mouse_click must run
    // every frame even if Lua rendering becomes inactive for a moment.
    LuaRunInputReleases();

    if (!g_imguiInited) InitImGuiOnGame(swap);

    // Poll Insert even if the game never forwards it to the WndProc hook.
    const bool insertDown = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
    if (insertDown && !g_lastInsertDown) {
        g_showOverlay = !g_showOverlay;
        Log("Insert -> %s", g_showOverlay ? "show overlay" : "hide overlay");
    }
    g_lastInsertDown = insertDown;

    // Log hook activity sparsely.
    const uintptr_t lastval = *g_hookLastSlot;
    const ULONGLONG nowTick = GetTickCount64();
    if (lastval != 0 && lastval != g_lastLoggedHookValue) {
        g_lastLoggedHookValue = lastval;
        g_lastHookHitLog = nowTick;
        // A drink is resolving: hide boxes/readout until the shuffle has started and
        // again settled into three valid cups (the restored "洗牌中" gate).
        g_cupsAwaitShuffle.store(true);
        g_cupsDisplayReady.store(false);
        Log("DRINK HOOK HIT: last=%llX player=%llX other=%llX lockP=%d(val %d) lockO=%d(val %d)",
            (unsigned long long)lastval, (unsigned long long)*g_hookPlayerSlot,
            (unsigned long long)*g_hookOtherSlot, (int)*g_hookPlayerLockFlag,
            (int)*g_hookPlayerLockValue, (int)*g_hookOtherLockFlag, (int)*g_hookOtherLockValue);
        // NOTE: kept in a helper function because HookedPresent uses __try and may not
        // contain objects that require C++ unwinding (std::unique_lock) itself.
        LuaNotifyDrinkFromPresent(lastval);
    }

    // Keep drawing when only the indicator or only the green boxes are enabled
    // (both are independent toggles unaffected by Insert).
    const bool luaNeedsFrame = LuaFrameNeeded();
    if ((g_showOverlay || g_showIndicator || g_showEspBoxes || luaNeedsFrame) && g_imguiInited && g_d3dDevice && g_d3dContext && !g_renderFailed) {
        __try {
            RenderOverlayFrame(swap);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("SEH in RenderOverlayFrame code=%08lX; disabling rendering for safety.",
                (unsigned long)GetExceptionCode());
            g_renderFailed = true;
        }
    }
    if (g_unloadRequested.exchange(false)) {
        return FinishUnload(swap, syncInterval, flags);
    }
    // Run after DrawOverlay: button/checkbox changes made this frame take effect immediately,
    // and while the overlay is hidden the same locks/forced max keep being enforced.
    EnforceCupLocks();
    EnforceReveal();
    EnforceProgressLocks();
    EnforceOverrides();
    const HRESULT hr = g_origPresent(swap, syncInterval, flags);
    if (g_traceStage == 6) { Log("trace: original Present returned hr=%08lX; first frame done", (unsigned long)hr); g_traceStage = 7; }
    g_presentInFlight.fetch_sub(1);
    return hr;
}

bool InstallPresentHook() {
    // Dummy hidden window/device/swapchain just to grab the IDXGISwapChain vtable.
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = g_self;
    wc.lpszClassName = L"PukeyOverlayDummyWndClass";
    RegisterClassExW(&wc);
    HWND dummy = CreateWindowExW(0, wc.lpszClassName, L"dummy", WS_POPUP, 0, 0, 16, 16,
                                 nullptr, nullptr, g_self, nullptr);
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = dummy;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dd = nullptr;
    ID3D11DeviceContext* dc = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                                               nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dd,
                                               &fl, &dc);
    if (FAILED(hr) || !sc) {
        Log("InstallPresentHook: dummy swapchain failed hr=%08lX", (unsigned long)hr);
        return false;
    }

    void** vt = *reinterpret_cast<void***>(sc);
    g_origPresent = reinterpret_cast<PresentFn>(vt[8]);
    DWORD oldProtect = 0;
    if (!VirtualProtect(&vt[8], sizeof(void*), PAGE_READWRITE, &oldProtect)) {
        Log("InstallPresentHook: VirtualProtect vtable failed err=%lu", GetLastError());
        return false;
    }
    vt[8] = reinterpret_cast<void*>(&HookedPresent);
    VirtualProtect(&vt[8], sizeof(void*), oldProtect, &oldProtect);
    g_presentVtableSlot = &vt[8];
    Log("InstallPresentHook OK: dummy=%p vtable=%p oldPresent=%p new=%p",
        sc, vt, g_origPresent, &HookedPresent);
    // Keep dummy objects alive on purpose (vtable page must stay valid).
    return true;
}

LONG CALLBACK CrashVeh(PEXCEPTION_POINTERS ep) {
    if (ep && ep->ExceptionRecord) {
        const EXCEPTION_RECORD* er = ep->ExceptionRecord;
        const uintptr_t rip = ep->ContextRecord ? (uintptr_t)ep->ContextRecord->Rip : 0;
        Log("VEH exception code=%08lX address=%p rip=%llX",
            (unsigned long)er->ExceptionCode, er->ExceptionAddress, (unsigned long long)rip);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

DWORD WINAPI InitThread(LPVOID) {
    // Fresh injection must start with every modification lock OFF. In particular do
    // not leave FEMME's current value locked at its initial 0.
    g_ui[0] = SideUi{};
    g_ui[1] = SideUi{};
    g_cupUi = CupUiState{};
    g_showOverlay = true;
    g_showIndicator = true;
    g_showEspBoxes = true;
    g_forceInspect = false;
    for (int i = 0; i < kProgressFieldCount; ++i) g_progressUi[i] = ProgressFieldUi{};

    g_logPath = GetDllLogPath();
    wchar_t hostPath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, hostPath, MAX_PATH);
    g_moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    g_statusVtableAbs = g_moduleBase + kStatusVtableRva;
    g_playerActorVtableAbs = g_moduleBase + kPlayerActorVtableRva;

    Log("defaults actual: YOU lock=%d max=%d | FEMME lock=%d max=%d | cup holds=%d%d%d",
        g_ui[0].lockCurrent ? 1 : 0, g_ui[0].forceMax ? 1 : 0,
        g_ui[1].lockCurrent ? 1 : 0, g_ui[1].forceMax ? 1 : 0,
        g_cupUi.hold[0] ? 1 : 0, g_cupUi.hold[1] ? 1 : 0, g_cupUi.hold[2] ? 1 : 0);
    Log("PGST Mod v0.31.8 loaded. host=%ls base=%llX self=%p",
        hostPath, (unsigned long long)g_moduleBase, g_self);
    if (wcsstr(hostPath, L"PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe") == nullptr) {
        Log("ERROR: wrong host process.");
        return 1;
    }

    bool hookOk = InstallDrinkHook();
    Log("drink hook installed=%d", hookOk ? 1 : 0);
    g_discoveryThread = std::thread(DiscoveryLoop);
    g_discoveryThread.detach();
    bool presentOk = InstallPresentHook();
    Log("present hook installed=%d", presentOk ? 1 : 0);
    if (!presentOk) Log("Present hook failed - overlay will not show.");
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE t = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
