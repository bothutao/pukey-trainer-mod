// PGST Launcher - embeds PukeyTrainerOverlay.dll as an RCDATA resource, launches
// the game through Steam (or uses the selected EXE as fallback), then injects
// the embedded DLL with a normal LoadLibraryW remote thread.
//
// Build: target PGSTLauncher. The DLL resource (ID 101, type RCDATA) is attached
// after linking by tools/embed_resource.py; without the resource the UI still
// opens but reports "内置 DLL 资源缺失".

#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <psapi.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <atomic>
#include <string>
#include <thread>
#include <vector>
#include <cstdio>
#include <cwchar>
#include <cstdarg>

#ifndef IDR_OVERLAY_DLL
#define IDR_OVERLAY_DLL 101
#endif

namespace {

constexpr wchar_t kGameProcessName[] = L"PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe";
constexpr wchar_t kOverlayModuleName[] = L"PukeyTrainerOverlay.dll";
constexpr wchar_t kSteamLaunchUri[] = L"steam://rungameid/4150720";
constexpr wchar_t kGameRelativePath[] =
    L"steamapps\\common\\PUKEY_GODDESS_SHOT_TRICK\\PUKEY_GODDESS_SHOT_TRICK\\"
    L"Binaries\\Win64\\PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe";

enum ControlId : int {
    IDC_PATH = 1001,
    IDC_BROWSE = 1002,
    IDC_AUTOFIND = 1003,
    IDC_START = 1004,
    IDC_INJECT = 1005,
    IDC_EXIT = 1006,
    IDC_STATUS = 1007,
    IDC_LOG = 1008,
};
constexpr UINT WM_APP_LOG = WM_APP + 1;
constexpr UINT WM_APP_STATUS = WM_APP + 2;
constexpr UINT WM_APP_DONE = WM_APP + 3;

HWND g_hWnd = nullptr;
HWND g_hPath = nullptr;
HWND g_hStatus = nullptr;
HWND g_hLog = nullptr;
HWND g_hBtnStart = nullptr;
HWND g_hBtnInject = nullptr;
HWND g_hBtnBrowse = nullptr;
HWND g_hBtnFind = nullptr;
HFONT g_font = nullptr;
std::atomic<bool> g_busy{false};

std::wstring Format(const wchar_t* fmt, ...) {
    wchar_t stack[2048]{};
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(stack, _TRUNCATE, fmt, ap);
    va_end(ap);
    return stack;
}

void PostLog(const std::wstring& text) {
    if (!g_hWnd) return;
    auto* p = new std::wstring(text + L"\r\n");
    if (!PostMessageW(g_hWnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(p))) delete p;
}
void PostStatus(const std::wstring& text) {
    if (!g_hWnd) return;
    auto* p = new std::wstring(text);
    if (!PostMessageW(g_hWnd, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(p))) delete p;
}

void Log(const wchar_t* fmt, ...) {
    wchar_t buf[4096]{};
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    PostLog(buf);
}

std::wstring GetEditText(HWND h) {
    const int n = GetWindowTextLengthW(h);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(static_cast<size_t>(wcslen(s.c_str())));
    return s;
}
bool FileExists(const std::wstring& path) {
    return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring ProcessPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"";
    wchar_t path[32768]{};
    DWORD n = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    const BOOL ok = QueryFullProcessImageNameW(h, 0, path, &n);
    CloseHandle(h);
    return ok ? std::wstring(path, n) : L"";
}

struct GameWindowFind { DWORD pid; };
BOOL CALLBACK EnumGameWindowProc(HWND hwnd, LPARAM lParam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    wchar_t title[256]{};
    if (GetWindowTextW(hwnd, title, 256) <= 0) return TRUE;
    if (wcsstr(title, L"酒鬼女神的酒诡") || wcsstr(title, L"PUKEY GODDESS SHOT TRICK")) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != 0) {
            reinterpret_cast<GameWindowFind*>(lParam)->pid = pid;
            return FALSE;
        }
    }
    return TRUE;
}

DWORD FindGamePid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, kGameProcessName) == 0) { pid = pe.th32ProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (pid != 0) return pid;
    // Some launch environments restrict CreateToolhelp32Snapshot but EnumWindows
    // sees the visible game window; use its owning PID as fallback.
    GameWindowFind wf{0};
    EnumWindows(EnumGameWindowProc, reinterpret_cast<LPARAM>(&wf));
    return wf.pid;
}

bool IsModuleLoaded(DWORD pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    bool found = false;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, kOverlayModuleName) == 0) { found = true; break; }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    if (found) return true;
    // Fallback: toolhelp snapshots can transiently miss a just-loaded module.
    HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!h) h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!h) return false;
    HMODULE mods[1024]{};
    DWORD needed = 0;
    if (EnumProcessModulesEx(h, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) {
        const DWORD n = needed / static_cast<DWORD>(sizeof(HMODULE));
        for (DWORD i = 0; i < n && i < 1024; ++i) {
            wchar_t base[MAX_PATH]{};
            if (GetModuleBaseNameW(h, mods[i], base, MAX_PATH) && _wcsicmp(base, kOverlayModuleName) == 0) {
                found = true;
                break;
            }
        }
    }
    CloseHandle(h);
    return found;
}

struct WindowSearch { DWORD pid; bool found; };
BOOL CALLBACK EnumWindowsForPid(HWND hwnd, LPARAM lParam) {
    auto* s = reinterpret_cast<WindowSearch*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == s->pid && IsWindowVisible(hwnd) && GetWindowTextLengthW(hwnd) > 0) {
        s->found = true;
        return FALSE;
    }
    return TRUE;
}
bool HasVisibleWindow(DWORD pid) {
    WindowSearch s{pid, false};
    EnumWindows(EnumWindowsForPid, reinterpret_cast<LPARAM>(&s));
    return s.found;
}

bool GetRegString(HKEY root, const wchar_t* subkey, const wchar_t* value, std::wstring& out) {
    wchar_t buf[2048]{};
    DWORD bytes = sizeof(buf) - sizeof(wchar_t);
    DWORD type = 0;
    if (RegGetValueW(root, subkey, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, &type, buf, &bytes) != ERROR_SUCCESS) return false;
    out = buf;
    return !out.empty();
}

std::wstring UnescapeVdf(const std::wstring& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size() && (s[i + 1] == L'\\' || s[i + 1] == L'"')) {
            out.push_back(s[++i]);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::vector<std::wstring> SteamLibraries() {
    std::vector<std::wstring> roots;
    std::wstring steam;
    if (GetRegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", steam) ||
        GetRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", steam)) {
        for (wchar_t& c : steam) if (c == L'/') c = L'\\';
        if (!steam.empty()) {
            roots.push_back(steam);
            std::wstring vdf = steam + L"\\steamapps\\libraryfolders.vdf";
            HANDLE h = CreateFileW(vdf.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                LARGE_INTEGER sz{};
                if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < 16 * 1024 * 1024) {
                    std::string data(static_cast<size_t>(sz.QuadPart), '\0');
                    DWORD got = 0;
                    ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &got, nullptr);
                    std::wstring text(data.begin(), data.end());
                    size_t i = 0;
                    while (i < text.size()) {
                        const size_t q1 = text.find(L'"', i);
                        if (q1 == std::wstring::npos) break;
                        const size_t q2 = text.find(L'"', q1 + 1);
                        if (q2 == std::wstring::npos) break;
                        std::wstring tok = UnescapeVdf(text.substr(q1 + 1, q2 - q1 - 1));
                        i = q2 + 1;
                        if (tok.find(L":\\") != std::wstring::npos && tok.size() < 1024 && FileExists(tok)) {
                            roots.push_back(tok);
                        }
                    }
                }
                CloseHandle(h);
            }
        }
    }
    return roots;
}

std::wstring DetectGameExe() {
    const DWORD running = FindGamePid();
    if (running) {
        std::wstring p = ProcessPath(running);
        if (!p.empty()) return p;
    }
    for (const std::wstring& root : SteamLibraries()) {
        std::wstring exe = root + L"\\" + kGameRelativePath;
        if (FileExists(exe)) return exe;
    }
    return L"";
}

std::wstring BaseName(const std::wstring& path) {
    const size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

std::wstring GetPublicPgstDir() {
    wchar_t pub[32768]{};
    if (GetEnvironmentVariableW(L"PUBLIC", pub, 32768) == 0 || pub[0] == 0) {
        wcscpy_s(pub, L"C:\\Users\\Public");
    }
    return std::wstring(pub) + L"\\PGSTMod";
}

bool FileEqualsData(const std::wstring& path, const void* data, DWORD size) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER fileSize{};
    bool same = false;
    if (GetFileSizeEx(f, &fileSize) && fileSize.QuadPart == static_cast<LONGLONG>(size)) {
        std::vector<BYTE> buf(size);
        DWORD total = 0;
        while (total < size) {
            DWORD got = 0;
            if (!ReadFile(f, buf.data() + total, size - total, &got, nullptr) || got == 0) break;
            total += got;
        }
        same = total == size && memcmp(buf.data(), data, size) == 0;
    }
    CloseHandle(f);
    return same;
}

// Every launcher start checks C:\Users\Public\PGSTMod\PukeyTrainerOverlay.dll
// against the embedded DLL bytes. Identical -> reuse without rewriting. Missing
// or different -> atomically write the embedded DLL there.
bool EnsureEmbeddedDll(std::wstring& outPath, std::wstring& err, bool& reused) {
    HMODULE self = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(IDR_OVERLAY_DLL), RT_RCDATA);
    if (!res) { err = L"内置 DLL 资源缺失（请用 tools/embed_resource.py 重新打包）"; return false; }
    const DWORD size = SizeofResource(self, res);
    HGLOBAL loaded = LoadResource(self, res);
    const void* data = loaded ? LockResource(loaded) : nullptr;
    if (!data || size < 1024) { err = L"内置 DLL 资源为空"; return false; }

    const std::wstring dir = GetPublicPgstDir();
    CreateDirectoryW(dir.c_str(), nullptr);
    outPath = dir + L"\\PukeyTrainerOverlay.dll";
    if (FileEqualsData(outPath, data, size)) { reused = true; return true; }
    reused = false;

    const std::wstring tempPath = outPath + L".new";
    HANDLE f = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        err = Format(L"无法写入 %ls (GetLastError=%lu)", tempPath.c_str(), GetLastError());
        return false;
    }
    const BYTE* p = reinterpret_cast<const BYTE*>(data);
    DWORD left = size;
    bool ok = true;
    while (left > 0) {
        DWORD chunk = left > 1024 * 1024 ? 1024 * 1024 : left;
        DWORD wrote = 0;
        if (!WriteFile(f, p, chunk, &wrote, nullptr) || wrote != chunk) { ok = false; break; }
        p += chunk; left -= chunk;
    }
    FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok) { DeleteFileW(tempPath.c_str()); err = L"写入 PGSTMod\\PukeyTrainerOverlay.dll 失败"; return false; }
    if (!MoveFileExW(tempPath.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD e = GetLastError();
        DeleteFileW(tempPath.c_str());
        err = Format(L"更新 PGSTMod\\PukeyTrainerOverlay.dll 失败 (GetLastError=%lu)。如游戏正在运行请关闭游戏后重试", e);
        return false;
    }
    return true;
}

bool InjectDll(DWORD pid, const std::wstring& dllPath, std::wstring& err) {
    const DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                         PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE;
    HANDLE hProc = OpenProcess(access, FALSE, pid);
    if (!hProc) {
        err = Format(L"OpenProcess 失败 (GetLastError=%lu)，可尝试以管理员身份运行启动器",
                     GetLastError());
        return false;
    }
    const SIZE_T bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(hProc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { err = Format(L"VirtualAllocEx 失败 (GetLastError=%lu)", GetLastError()); CloseHandle(hProc); return false; }
    SIZE_T written = 0;
    if (!WriteProcessMemory(hProc, remote, dllPath.c_str(), bytes, &written) || written != bytes) {
        err = Format(L"WriteProcessMemory 失败 (GetLastError=%lu)", GetLastError());
        VirtualFreeEx(hProc, remote, 0, MEM_RELEASE); CloseHandle(hProc); return false;
    }
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW"));
    if (!loadLibrary) { err = L"找不到 LoadLibraryW"; VirtualFreeEx(hProc, remote, 0, MEM_RELEASE); CloseHandle(hProc); return false; }
    DWORD tid = 0;
    HANDLE th = CreateRemoteThread(hProc, nullptr, 0, loadLibrary, remote, 0, &tid);
    if (!th) {
        err = Format(L"CreateRemoteThread 失败 (GetLastError=%lu)", GetLastError());
        VirtualFreeEx(hProc, remote, 0, MEM_RELEASE); CloseHandle(hProc); return false;
    }
    const DWORD waited = WaitForSingleObject(th, 20000);
    DWORD exitCode = 0;
    GetExitCodeThread(th, &exitCode);
    if (waited == WAIT_TIMEOUT) { err = L"LoadLibraryW 远程线程超时"; }
    else if (exitCode == 0) { err = L"LoadLibraryW 返回 0（DLL 加载失败）"; }
    else {
        // A non-zero LoadLibraryW return is authoritative: the module was mapped
        // (a false DllMain would make LoadLibraryW return 0). The optional module-list
        // check is only a diagnostic; toolhelp/psapi can miss a just-loaded module and
        // must never turn a successful injection into a reported failure.
        bool found = false;
        for (int i = 0; i < 20 && !(found = IsModuleLoaded(pid)); ++i) Sleep(100);
        if (!found) Log(L"注：LoadLibraryW 返回 0x%lX，但模块列表暂未列出 %ls（仍按注入成功处理）",
                        exitCode, kOverlayModuleName);
        err.clear();
    }
    CloseHandle(th);
    VirtualFreeEx(hProc, remote, 0, MEM_RELEASE);
    CloseHandle(hProc);
    return err.empty();
}

bool StartGameDirect(const std::wstring& exePath) {
    if (!FileExists(exePath)) return false;
    std::wstring dir = exePath;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash);
    std::wstring cmd = L"\"" + exePath + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
    mutableCmd.push_back(L'\0');
    const BOOL ok = CreateProcessW(exePath.c_str(), mutableCmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                   dir.empty() ? nullptr : dir.c_str(), &si, &pi);
    if (ok) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    return ok != FALSE;
}

bool LaunchThroughSteam(std::wstring& err) {
    HINSTANCE r = ShellExecuteW(nullptr, L"open", kSteamLaunchUri, nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) {
        err = Format(L"ShellExecute(%ls) 失败 (%lld)", kSteamLaunchUri, static_cast<long long>(reinterpret_cast<INT_PTR>(r)));
        return false;
    }
    return true;
}

void SetBusyUi(bool busy) {
    EnableWindow(g_hBtnStart, !busy);
    EnableWindow(g_hBtnInject, !busy);
    EnableWindow(g_hBtnBrowse, !busy);
    EnableWindow(g_hBtnFind, !busy);
    EnableWindow(g_hPath, !busy);
}

void Worker(bool launch, std::wstring exePath) {
    PostStatus(launch ? L"正在启动游戏..." : L"正在寻找已运行的游戏...");
    DWORD pid = FindGamePid();
    if (pid) {
        Log(L"发现游戏进程 PID=%lu", pid);
    } else if (!launch) {
        PostStatus(L"未找到正在运行的游戏");
        Log(L"没有找到 %ls。请先启动游戏，或点『启动并注入』。", kGameProcessName);
        PostMessageW(g_hWnd, WM_APP_DONE, 0, 0);
        return;
    } else {
        wchar_t title[128]{};
        std::wstring titleCopy; // not strictly needed for ShellExecute
        PostStatus(L"通过 Steam 启动（appid 4150720）...");
        Log(L"游戏未运行，正在调用 Steam 启动：%ls", kSteamLaunchUri);
        std::wstring serr;
        const bool steamOk = LaunchThroughSteam(serr);
        if (!steamOk) Log(L"%ls", serr.c_str());
        for (int i = 0; i < 240 && !pid; ++i) {  // 120s
            Sleep(500);
            pid = FindGamePid();
            if ((i % 20) == 19) PostStatus(L"等待游戏进程...（如长期无反应，请手动从 Steam 启动）");
        }
        if (!pid && steamOk) {
            // Steam URL sometimes stalls when the client is restarting; direct fallback.
            Log(L"Steam 启动等待超时，尝试直接启动 EXE 回退");
            if (StartGameDirect(exePath)) {
                for (int i = 0; i < 120 && !pid; ++i) { Sleep(500); pid = FindGamePid(); }
            }
        }
        if (!pid && !exePath.empty() && !steamOk) {
            Log(L"尝试直接启动 EXE：%ls", exePath.c_str());
            if (StartGameDirect(exePath)) {
                for (int i = 0; i < 120 && !pid; ++i) { Sleep(500); pid = FindGamePid(); }
            }
        }
        if (pid) Log(L"游戏已启动 PID=%lu", pid);
    }
    if (!pid) {
        PostStatus(L"启动/发现游戏失败");
        Log(L"没有找到游戏进程。请手动启动游戏后点『仅注入已运行游戏』。");
        PostMessageW(g_hWnd, WM_APP_DONE, 0, 0);
        return;
    }

    if (launch && !HasVisibleWindow(pid)) {
        PostStatus(L"等待游戏窗口...");
        bool seen = false;
        for (int i = 0; i < 240; ++i) {
            if (HasVisibleWindow(pid)) { seen = true; break; }
            Sleep(500);
        }
        if (seen) { Log(L"已看到游戏窗口，等待 2 秒让 D3D 设备就绪..."); Sleep(2000); }
        else Log(L"尚未看到游戏窗口（继续尝试注入）");
    }

    if (IsModuleLoaded(pid)) {
        PostStatus(L"该游戏进程已经加载了 PukeyTrainerOverlay.dll");
        Log(L"PID=%lu 已经加载 %ls，无需重复注入。", pid, kOverlayModuleName);
        PostMessageW(g_hWnd, WM_APP_DONE, 1, 0);
        return;
    }

    PostStatus(L"正在解压内置 DLL 并注入...");
    std::wstring dllPath, err;
    bool reused = false;
    if (!EnsureEmbeddedDll(dllPath, err, reused)) { Log(L"%ls", err.c_str()); PostStatus(L"PGSTMod DLL 检查/释放失败"); PostMessageW(g_hWnd, WM_APP_DONE, 0, 0); return; }
    if (reused) Log(L"PGSTMod DLL 已是最新（未重写）：%ls", dllPath.c_str());
    else Log(L"已释放内置 DLL 到 PGSTMod：%ls", dllPath.c_str());
    if (!InjectDll(pid, dllPath, err)) {
        Log(L"注入失败：%ls", err.c_str());
        PostStatus(L"注入失败，详见日志");
        PostMessageW(g_hWnd, WM_APP_DONE, 0, 0);
        return;
    }
    PostStatus(L"注入成功！按 Insert 可隐藏/显示主菜单");
    Log(L"注入成功：PID=%lu，DLL=%ls", pid, dllPath.c_str());
    Log(L"游戏内按 Insert 隐藏/显示菜单；脚本目录 C:\\Users\\Public\\PGSTMod\\");
    PostMessageW(g_hWnd, WM_APP_DONE, 1, 0);
}

void StartWorker(bool launch) {
    if (g_busy.exchange(true)) return;
    SetBusyUi(true);
    std::wstring exe = GetEditText(g_hPath);
    std::thread([launch, exe]() { Worker(launch, exe); }).detach();
}

LRESULT CALLBACK LogEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (msg == WM_CHAR && wParam == VK_RETURN) return 0;  // read-only, no beep on enter
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void AppendLogText(const std::wstring& s) {
    if (!g_hLog) return;
    const int n = GetWindowTextLengthW(g_hLog);
    SendMessageW(g_hLog, EM_SETSEL, n, n);
    SendMessageW(g_hLog, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(s.c_str()));
    SendMessageW(g_hLog, EM_SCROLLCARET, 0, 0);
}

HWND MakeControl(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h,
                 HMENU id, DWORD exStyle = 0) {
    style |= WS_CHILD;
    HWND c = CreateWindowExW(exStyle, cls, text, style, x, y, w, h, g_hWnd, id, GetModuleHandleW(nullptr), nullptr);
    if (c && g_font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    return c;
}

void CreateControls(HWND hWnd) {
    g_hWnd = hWnd;
    g_font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (!g_font) g_font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

    MakeControl(L"STATIC", L"PGST Mod 启动器  ·  v0.31.6", WS_VISIBLE | SS_LEFT, 18, 14, 600, 26, nullptr);
    MakeControl(L"STATIC", L"内置 PukeyTrainerOverlay.dll。启动游戏（Steam appid 4150720）并注入。", WS_VISIBLE | SS_LEFT, 18, 44, 680, 22, nullptr);
    MakeControl(L"STATIC", L"游戏 EXE 路径（自动查找，也可修改；用于显示或直接启动回退）", WS_VISIBLE | SS_LEFT, 18, 78, 660, 22, nullptr);
    g_hPath = MakeControl(L"EDIT", L"", WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | ES_LEFT, 18, 102, 500, 26, reinterpret_cast<HMENU>(IDC_PATH), WS_EX_CLIENTEDGE);
    g_hBtnBrowse = MakeControl(L"BUTTON", L"浏览...", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 526, 102, 68, 26, reinterpret_cast<HMENU>(IDC_BROWSE));
    g_hBtnFind = MakeControl(L"BUTTON", L"自动查找", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 602, 102, 80, 26, reinterpret_cast<HMENU>(IDC_AUTOFIND));
    g_hBtnStart = MakeControl(L"BUTTON", L"启动并注入", WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 18, 144, 150, 38, reinterpret_cast<HMENU>(IDC_START));
    g_hBtnInject = MakeControl(L"BUTTON", L"仅注入已运行游戏", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 180, 144, 170, 38, reinterpret_cast<HMENU>(IDC_INJECT));
    MakeControl(L"BUTTON", L"退出", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 602, 144, 80, 38, reinterpret_cast<HMENU>(IDC_EXIT));
    g_hStatus = MakeControl(L"STATIC", L"就绪", WS_VISIBLE | SS_LEFT | SS_SUNKEN, 18, 192, 664, 26, reinterpret_cast<HMENU>(IDC_STATUS));
    MakeControl(L"STATIC", L"日志", WS_VISIBLE | SS_LEFT, 18, 226, 120, 20, nullptr);
    g_hLog = MakeControl(L"EDIT", L"", WS_VISIBLE | WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                         18, 250, 664, 230, reinterpret_cast<HMENU>(IDC_LOG), WS_EX_CLIENTEDGE);
    SetWindowSubclass(g_hLog, LogEditProc, 1, 0);

    std::wstring exe = DetectGameExe();
    if (!exe.empty()) SetWindowTextW(g_hPath, exe.c_str());
    else SetWindowTextW(g_hPath, L"");
    Log(L"启动器就绪。内置 DLL 字节数：%lu", static_cast<unsigned long>(SizeofResource(GetModuleHandleW(nullptr), FindResourceW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDR_OVERLAY_DLL), RT_RCDATA))));
    {
        std::wstring p, e;
        bool r = false;
        if (EnsureEmbeddedDll(p, e, r)) {
            if (r) Log(L"启动检查：PGSTMod DLL 已存在且内容一致，跳过释放：%ls", p.c_str());
            else Log(L"启动检查：已释放/更新 PGSTMod\\PukeyTrainerOverlay.dll：%ls", p.c_str());
        } else {
            Log(L"启动检查：PGSTMod\\PukeyTrainerOverlay.dll 检查失败：%ls", e.c_str());
        }
    }
    if (exe.empty()) Log(L"未能自动找到游戏 EXE；可直接点『启动并注入』走 Steam 启动，或手动浏览选择。");
    else Log(L"自动找到游戏：%ls", exe.c_str());
    if (FindGamePid() != 0) Log(L"检测到游戏已运行 PID=%lu，可直接点『仅注入已运行游戏』。", FindGamePid());
    SetFocus(g_hBtnStart);
}

void BrowseGame() {
    std::wstring cur = GetEditText(g_hPath);
    wchar_t file[MAX_PATH]{};
    if (!cur.empty()) wcsncpy_s(file, cur.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hWnd;
    ofn.lpstrFilter = L"游戏可执行文件 (*.exe)\0*.exe\0所有文件\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"选择 PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (GetOpenFileNameW(&ofn)) SetWindowTextW(g_hPath, file);
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: CreateControls(hWnd); return 0;
        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            if (id == IDC_EXIT) {
                if (g_busy.load()) MessageBoxW(hWnd, L"正在处理中，请等待操作结束。", L"PGST Mod 启动器", MB_OK | MB_ICONINFORMATION);
                else DestroyWindow(hWnd);
            } else if (id == IDC_BROWSE) BrowseGame();
            else if (id == IDC_AUTOFIND) {
                std::wstring exe = DetectGameExe();
                SetWindowTextW(g_hPath, exe.c_str());
                if (exe.empty()) Log(L"自动查找未找到，请手动浏览选择 EXE，或直接走 Steam 启动。");
                else Log(L"自动查找：%ls", exe.c_str());
            } else if (id == IDC_START) StartWorker(true);
            else if (id == IDC_INJECT) StartWorker(false);
            return 0;
        }
        case WM_APP_LOG: {
            std::wstring* p = reinterpret_cast<std::wstring*>(lParam);
            if (p) { AppendLogText(*p); delete p; }
            return 0;
        }
        case WM_APP_STATUS: {
            std::wstring* p = reinterpret_cast<std::wstring*>(lParam);
            if (p) { SetWindowTextW(g_hStatus, p->c_str()); delete p; }
            return 0;
        }
        case WM_APP_DONE: {
            g_busy.store(false);
            SetBusyUi(false);
            if (wParam) {
                SetWindowTextW(g_hStatus, L"完成：DLL 已注入");
                MessageBeep(MB_ICONINFORMATION);
            } else {
                SetWindowTextW(g_hStatus, L"未完成：请查看下方日志");
                MessageBeep(MB_ICONWARNING);
            }
            return 0;
        }
        case WM_CLOSE:
            if (g_busy.load()) { MessageBoxW(hWnd, L"正在处理中，请等待操作结束。", L"PGST Mod 启动器", MB_OK | MB_ICONINFORMATION); return 0; }
            DestroyWindow(hWnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int nCmdShow) {
    // Per-monitor DPI (Win10 1703+) — fall back silently on older Windows.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PGSTLauncherWindow";
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc)) return 1;

    RECT r{0, 0, 718, 512};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX & ~WS_THICKFRAME, FALSE);
    HWND hWnd = CreateWindowExW(0, wc.lpszClassName, L"PGST Mod 启动器  ·  内置 Overlay DLL",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                                nullptr, nullptr, hInstance, nullptr);
    if (!hWnd) return 1;
    ShowWindow(hWnd, nCmdShow);
    UpdateWindow(hWnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (g_font) DeleteObject(g_font);
    return 0;
}
