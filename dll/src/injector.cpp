// PukeyInjector.exe - minimal x64 DLL injector for PukeyTrainer.dll
//
// Usage:
//   PukeyInjector.exe [pid] [full path to PukeyTrainer.dll]
// With no arguments: auto-detect PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe and use
// PukeyTrainer.dll next to this executable.
//
// Method: OpenProcess -> VirtualAllocEx -> WriteProcessMemory -> CreateRemoteThread(LoadLibraryW).

#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cwchar>
#include <string>

namespace {

std::wstring GetExecutableDirectory() {
    wchar_t path[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path, n);
    const size_t slash = s.find_last_of(L"\\/");
    if (slash != std::wstring::npos) s.resize(slash + 1);
    return s;
}

DWORD FindGamePid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile,
                         L"PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe") == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

void PrintLastError(const wchar_t* what) {
    std::wprintf(L"%ls failed: GetLastError=%lu\n", what, GetLastError());
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    DWORD pid = 0;
    if (argc >= 2) {
        pid = static_cast<DWORD>(wcstoul(argv[1], nullptr, 10));
    } else {
        pid = FindGamePid();
    }
    if (pid == 0) {
        std::wprintf(L"Usage: PukeyInjector.exe <pid> [dll path]\n");
        std::wprintf(L"Could not auto-detect PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe.\n");
        return 2;
    }

    std::wstring dllPath = GetExecutableDirectory() + L"PukeyTrainer.dll";
    if (argc >= 3) dllPath = argv[2];

    const DWORD attrs = GetFileAttributesW(dllPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        std::wprintf(L"DLL not found: %ls\n", dllPath.c_str());
        return 3;
    }

    std::wprintf(L"Target PID: %lu\nDLL: %ls\n", pid, dllPath.c_str());

    const DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                         PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                         SYNCHRONIZE;
    HANDLE hProc = OpenProcess(access, FALSE, pid);
    if (!hProc) {
        PrintLastError(L"OpenProcess");
        std::wprintf(L"Hint: run the injector as Administrator if access is denied.\n");
        return 4;
    }

    const SIZE_T bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(hProc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE,
                                  PAGE_READWRITE);
    if (!remote) {
        PrintLastError(L"VirtualAllocEx");
        CloseHandle(hProc);
        return 5;
    }

    SIZE_T written = 0;
    if (!WriteProcessMemory(hProc, remote, dllPath.c_str(), bytes, &written) ||
        written != bytes) {
        PrintLastError(L"WriteProcessMemory");
        VirtualFreeEx(hProc, remote, 0, MEM_RELEASE);
        CloseHandle(hProc);
        return 6;
    }

    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE loadLibrary =
        reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(kernel32, "LoadLibraryW"));
    if (!loadLibrary) {
        std::wprintf(L"GetProcAddress(LoadLibraryW) failed.\n");
        VirtualFreeEx(hProc, remote, 0, MEM_RELEASE);
        CloseHandle(hProc);
        return 7;
    }

    DWORD threadId = 0;
    HANDLE hThread = CreateRemoteThread(hProc, nullptr, 0, loadLibrary, remote, 0, &threadId);
    if (!hThread) {
        PrintLastError(L"CreateRemoteThread");
        VirtualFreeEx(hProc, remote, 0, MEM_RELEASE);
        CloseHandle(hProc);
        return 8;
    }

    WaitForSingleObject(hThread, 10000);
    DWORD exitCode = 0;
    GetExitCodeThread(hThread, &exitCode);

    CloseHandle(hThread);
    VirtualFreeEx(hProc, remote, 0, MEM_RELEASE);
    CloseHandle(hProc);

    if (exitCode == 0) {
        std::wprintf(L"Remote LoadLibraryW returned NULL (load failed). exitCode=0\n");
        return 9;
    }

    std::wprintf(L"Injection sent. Remote LoadLibraryW exit code=%lu (non-zero).\n",
                 exitCode);
    std::wprintf(L"Check PukeyTrainer_dll.log next to the DLL for the worker log.\n");
    return 0;
}
