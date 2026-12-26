"""One bounded action for a foreground Cold War process held by a test runner.

No desktop creation, no blind input: requires COLDWAR lock, exact PID and
foreground window. Capture slots create new files and never overwrite data.
"""
import argparse
import ctypes as ct
from ctypes import wintypes as wt
from pathlib import Path
import time

from theater_foreground_dismiss_probe import GAME, capture, find_window, mouse_button, user
from theater_foreground_input_diagnostic import AnyInput, absolute_mouse_move


def send_key(vk):
    if vk not in (0x0D, 0x1B, 0x2D, 0x54, 0x5A, 0xC0):  # Enter, Esc, Insert, T, Z, console
        raise ValueError(f"Key {vk:#x} is not allowed in this test helper")
    for flags in (0, 0x0002):
        event = AnyInput()
        event.kind = 1
        event.data.keyboard.vk = vk
        event.data.keyboard.flags = flags
        if user.SendInput(1, ct.byref(event), ct.sizeof(event)) != 1:
            raise ct.WinError(ct.get_last_error())


def require_game_process(pid):
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    kernel.OpenProcess.restype = wt.HANDLE
    kernel.QueryFullProcessImageNameW.argtypes = [
        wt.HANDLE, wt.DWORD, wt.LPWSTR, ct.POINTER(wt.DWORD)]
    kernel.CloseHandle.argtypes = [wt.HANDLE]
    handle = kernel.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        raise ct.WinError(ct.get_last_error())
    try:
        name = ct.create_unicode_buffer(32768)
        length = wt.DWORD(len(name))
        if not kernel.QueryFullProcessImageNameW(handle, 0, name, ct.byref(length)):
            raise ct.WinError(ct.get_last_error())
        if Path(name.value).resolve() != GAME.resolve():
            raise RuntimeError(f"PID {pid} is not the Cold War executable")
    finally:
        kernel.CloseHandle(handle)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--slot", type=int)
    parser.add_argument("--click", nargs=2, type=int, metavar=("X", "Y"))
    parser.add_argument("--key", type=lambda value: int(value, 0))
    parser.add_argument("--wait", type=float, default=3)
    parser.add_argument("--close", action="store_true")
    args = parser.parse_args()
    if not (1 <= args.pid <= 0x7FFFFFFF) or not (0 <= args.wait <= 120):
        raise ValueError("Invalid PID or delay")
    if args.slot is not None and not (1 <= args.slot <= 16):
        raise ValueError("Capture slot outside the test build's range")
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("Cold War lock is not owned")
    require_game_process(args.pid)
    user.SetProcessDPIAware()
    hwnd = find_window(args.pid)
    if args.key is not None:
        if user.GetForegroundWindow() != hwnd:
            raise RuntimeError("Cold War is not foreground; key refused")
        send_key(args.key)
        print(f"sent_key_to_game_pid={args.pid} vk={args.key:#x}", flush=True)
    if args.click:
        if user.GetForegroundWindow() != hwnd:
            raise RuntimeError("Cold War is not foreground; click refused")
        x, y = args.click
        rect = wt.RECT()
        if not user.GetClientRect(hwnd, ct.byref(rect)):
            raise ct.WinError(ct.get_last_error())
        if not (0 <= x < rect.right - rect.left and 0 <= y < rect.bottom - rect.top):
            raise ValueError("Click is outside the game client area")
        point = wt.POINT(x, y)
        if not user.ClientToScreen(hwnd, ct.byref(point)):
            raise ct.WinError(ct.get_last_error())
        absolute_mouse_move(point.x, point.y)
        time.sleep(.25)
        if user.GetForegroundWindow() != hwnd:
            raise RuntimeError("Cold War lost foreground; button event refused")
        mouse_button(True)
        try:
            time.sleep(.12)
        finally:
            mouse_button(False)
        print(f"clicked_game_pid={args.pid} client={x},{y}", flush=True)
    if args.close:
        if not user.PostMessageW(hwnd, 0x10, 0, 0):
            raise ct.WinError(ct.get_last_error())
        print(f"close_requested_for_game_pid={args.pid}", flush=True)
        return 0
    time.sleep(args.wait)
    if args.slot is not None:
        capture(hwnd, args.pid, args.slot)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
