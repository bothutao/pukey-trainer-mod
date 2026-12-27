"""Attach PukeyTrainerOverlay.dll to a PE as RCDATA resource id 101.

Usage: python tools/embed_resource.py PGSTLauncher.exe PukeyTrainerOverlay.dll output.exe
"""
import ctypes
import os
import shutil
import sys
from ctypes import wintypes as wt

RT_RCDATA = 10
RESOURCE_ID = 101


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: embed_resource.py <launcher.exe> <overlay.dll> <output.exe>")
        return 2
    src_exe, dll_path, out_exe = [os.path.abspath(x) for x in sys.argv[1:]]
    if not os.path.isfile(src_exe) or not os.path.isfile(dll_path):
        print("input file missing")
        return 3
    os.makedirs(os.path.dirname(out_exe), exist_ok=True)
    shutil.copy2(src_exe, out_exe)

    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.BeginUpdateResourceW.argtypes = [wt.LPCWSTR, wt.BOOL]
    k.BeginUpdateResourceW.restype = wt.HANDLE
    k.UpdateResourceW.argtypes = [wt.HANDLE, wt.LPVOID, wt.LPVOID, wt.WORD, wt.LPVOID, wt.DWORD]
    k.UpdateResourceW.restype = wt.BOOL
    k.EndUpdateResourceW.argtypes = [wt.HANDLE, wt.BOOL]
    k.EndUpdateResourceW.restype = wt.BOOL

    data = open(dll_path, "rb").read()
    h = k.BeginUpdateResourceW(out_exe, False)
    if not h:
        raise ctypes.WinError(ctypes.get_last_error())
    buf = ctypes.create_string_buffer(data, len(data))
    ok = k.UpdateResourceW(h, RT_RCDATA, RESOURCE_ID, 0, buf, len(data))
    if not ok:
        err = ctypes.get_last_error()
        k.EndUpdateResourceW(h, True)
        raise ctypes.WinError(err)
    ok = k.EndUpdateResourceW(h, False)
    if not ok:
        raise ctypes.WinError(ctypes.get_last_error())
    print(f"embedded {len(data)} bytes as RT_RCDATA/{RESOURCE_ID} into {out_exe}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print("ERROR:", exc, file=sys.stderr)
        raise
