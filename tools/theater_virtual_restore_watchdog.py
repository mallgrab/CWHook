"""Fail-safe: return to the original input desktop if its test exits or stalls."""
import ctypes as ct
from ctypes import wintypes as wt
import sys

user = ct.WinDLL("user32", use_last_error=True)
kernel = ct.WinDLL("kernel32", use_last_error=True)
user.OpenDesktopW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.BOOL, wt.DWORD]
user.OpenDesktopW.restype = wt.HANDLE
user.OpenInputDesktop.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
user.OpenInputDesktop.restype = wt.HANDLE
user.GetUserObjectInformationW.argtypes = [wt.HANDLE, ct.c_int, wt.LPVOID, wt.DWORD, ct.POINTER(wt.DWORD)]
user.GetUserObjectInformationW.restype = wt.BOOL
user.SwitchDesktop.argtypes = [wt.HANDLE]
user.SwitchDesktop.restype = wt.BOOL
user.CloseDesktop.argtypes = [wt.HANDLE]
kernel.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
kernel.OpenProcess.restype = wt.HANDLE
kernel.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
kernel.CloseHandle.argtypes = [wt.HANDLE]


def main():
    if len(sys.argv) != 4:
        raise ValueError("Expected controller PID, original desktop and test desktop")
    pid = int(sys.argv[1])
    name = sys.argv[2]
    test_name = sys.argv[3]
    original = user.OpenDesktopW(name, 0, False, 0x101)  # SWITCHDESKTOP | READOBJECTS
    if not original:
        raise ct.WinError(ct.get_last_error())
    try:
        process = kernel.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
        if not process:
            raise ct.WinError(ct.get_last_error())
        try:
            kernel.WaitForSingleObject(process, 45000)
        finally:
            kernel.CloseHandle(process)
        current = user.OpenInputDesktop(0, False, 0x101)
        if not current:
            raise ct.WinError(ct.get_last_error())
        try:
            buffer = ct.create_unicode_buffer(256)
            needed = wt.DWORD()
            if not user.GetUserObjectInformationW(current, 2, buffer, ct.sizeof(buffer), ct.byref(needed)):
                raise ct.WinError(ct.get_last_error())
            if buffer.value == test_name and not user.SwitchDesktop(original):
                raise ct.WinError(ct.get_last_error())
        finally:
            user.CloseDesktop(current)
    finally:
        user.CloseDesktop(original)


if __name__ == "__main__":
    main()
