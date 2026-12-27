// PukeyTrainer.dll - step 3 prototype (no GUI)
//
// Target: PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe version 1.0.2.3104 (x64)
//
// Goal of this iteration: single modification.
//   Find the ACTIVE player's UBCS_DrinkerStatusComponent and set AlcoholMax (+0x12C) to 99.
//
// Discovery (no hook, read/write only):
//   1. Status component vtable is at module RVA 0x78C05B8 (same for every DrinkStatusComponent).
//   2. Its Outer pointer at +0x20 is the owning ABCS_Drinker actor.
//   3. The player's actor vtable is at module RVA 0x78C1940.
//   4. Multiple stale/other DrinkStatusComponents exist in the process (we observed 8),
//      so among player-class candidates we pick the one with the highest plausible
//      AlcoholMax. In the current save the active player has max 17 while stale ones have 10.
//      This heuristic is intentionally temporary for the single-value prototype; a later
//      version will use the drink-write hook to identify the active component exactly.
//
// The worker thread re-checks the chosen field and re-applies 99 if the game overwrites it.

#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace {

constexpr uintptr_t kStatusVtableRva = 0x78C05B8ull;
constexpr uintptr_t kPlayerActorVtableRva = 0x78C1940ull;
constexpr int kTargetAlcoholMax = 99;
constexpr int kMaxPlausibleAlcoholMax = 1000000;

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
    s += L"PukeyTrainer_dll.log";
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

bool SafeRead(uintptr_t addr, void* out, size_t size) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), out,
                             size, &got) != FALSE && got == size;
}

template <typename T>
bool ReadValue(uintptr_t addr, T& out) {
    return SafeRead(addr, &out, sizeof(T));
}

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

std::vector<Candidate> ScanCandidates(uintptr_t moduleBase, uintptr_t statusVtableAbs) {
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

        // UObjects live in committed MEM_PRIVATE heap pages.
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
                        if (value == statusVtableAbs) hits.push_back(chunkBase + i);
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
        if (c.actorVt >= moduleBase) c.actorVtRva = c.actorVt - moduleBase;
        if (!ReadValue(h + 0x124, c.current)) continue;
        if (!ReadValue(h + 0x128, c.previous)) continue;
        if (!ReadValue(h + 0x12C, c.max)) continue;
        if (!ReadValue(h + 0x130, c.pct)) continue;
        int32_t bustedRaw = 0;
        if (ReadValue(h + 0x120, bustedRaw)) c.busted = bustedRaw & 0xFF;
        result.push_back(c);
    }
    return result;
}

bool ApplyMax(uintptr_t statusAddr, int newMax, int& oldMaxOut) {
    oldMaxOut = 0;
    int* field = reinterpret_cast<int*>(statusAddr + 0x12C);
    if (!ReadValue(statusAddr + 0x12C, oldMaxOut)) return false;

    DWORD oldProtect = 0;
    if (!VirtualProtect(field, sizeof(int), PAGE_READWRITE, &oldProtect)) {
        Log("VirtualProtect failed err=%lu", GetLastError());
        return false;
    }
    *reinterpret_cast<volatile int*>(field) = newMax;
    VirtualProtect(field, sizeof(int), oldProtect, &oldProtect);

    int readback = 0;
    const bool ok = ReadValue(statusAddr + 0x12C, readback) && readback == newMax;
    Log("write max: status=%llX old=%d new=%d readback=%d ok=%d",
        static_cast<unsigned long long>(statusAddr), oldMaxOut, newMax,
        readback, ok ? 1 : 0);
    return ok;
}

DWORD WINAPI WorkerThread(LPVOID) {
    g_logPath = GetDllLogPath();

    wchar_t hostPath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, hostPath, MAX_PATH);
    HMODULE mainModule = GetModuleHandleW(nullptr);
    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(mainModule);

    Log("PukeyTrainer.dll loaded (step-3 prototype, no GUI).");
    Log("host=%ls", hostPath);
    Log("module base=%llX self=%p", static_cast<unsigned long long>(moduleBase), g_self);

    if (wcsstr(hostPath, L"PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe") == nullptr) {
        Log("ERROR: host is not PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe. Aborting.");
        return 1;
    }

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(moduleBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        Log("ERROR: bad DOS header.");
        return 1;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(moduleBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        Log("ERROR: not an x64 PE image.");
        return 1;
    }
    Log("imageSize=%X", nt->OptionalHeader.SizeOfImage);

    const uintptr_t statusVtableAbs = moduleBase + kStatusVtableRva;
    const uintptr_t playerActorVtableAbs = moduleBase + kPlayerActorVtableRva;
    Log("statusVtable=%llX playerActorVtable=%llX targetMax=%d",
        static_cast<unsigned long long>(statusVtableAbs),
        static_cast<unsigned long long>(playerActorVtableAbs), kTargetAlcoholMax);

    uintptr_t tracked = 0;
    bool reported_no_candidates = false;

    for (;;) {
        if (tracked == 0) {
            std::vector<Candidate> all = ScanCandidates(moduleBase, statusVtableAbs);
            if (all.empty()) {
                if (!reported_no_candidates) {
                    Log("no status component found yet; waiting for an active drinking screen...");
                    reported_no_candidates = true;
                }
            } else {
                reported_no_candidates = false;
                Log("scan: %zu status candidate(s)", all.size());
                std::vector<Candidate> playerCandidates;
                for (const Candidate& c : all) {
                    Log("  cand=%llX outer=%llX actorVtRva=%llX cur=%d prev=%d max=%d pct=%.5f busted=%d",
                        static_cast<unsigned long long>(c.addr),
                        static_cast<unsigned long long>(c.outer),
                        static_cast<unsigned long long>(c.actorVtRva),
                        c.current, c.previous, c.max, c.pct, c.busted);
                    if (c.actorVt == playerActorVtableAbs && c.max > 0 &&
                        c.max <= kMaxPlausibleAlcoholMax) {
                        playerCandidates.push_back(c);
                    }
                }
                if (!playerCandidates.empty()) {
                    std::sort(playerCandidates.begin(), playerCandidates.end(),
                              [](const Candidate& a, const Candidate& b) {
                                  if (a.max != b.max) return a.max > b.max;
                                  return a.addr > b.addr;
                              });
                    const Candidate& pick = playerCandidates.front();
                    tracked = pick.addr;
                    Log("selected player status=%llX (highest max among %zu player candidates: max=%d)",
                        static_cast<unsigned long long>(tracked), playerCandidates.size(), pick.max);
                    if (pick.max != kTargetAlcoholMax) {
                        int oldMax = 0;
                        ApplyMax(tracked, kTargetAlcoholMax, oldMax);
                    } else {
                        Log("selected candidate already has max=%d", kTargetAlcoholMax);
                    }
                }
            }
        }

        if (tracked != 0) {
            int nowMax = 0;
            if (!ReadValue(tracked + 0x12C, nowMax)) {
                Log("tracked status %llX is no longer readable; rescanning.",
                    static_cast<unsigned long long>(tracked));
                tracked = 0;
            } else if (nowMax != kTargetAlcoholMax) {
                Log("tracked max changed to %d (maybe level-up/game recompute); re-applying.",
                    nowMax);
                int oldMax = 0;
                ApplyMax(tracked, kTargetAlcoholMax, oldMax);
            }
        }

        Sleep(500);
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE h = CreateThread(nullptr, 0, WorkerThread, nullptr, 0, nullptr);
        if (h) CloseHandle(h);
    }
    return TRUE;
}
