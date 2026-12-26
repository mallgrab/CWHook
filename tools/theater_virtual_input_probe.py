"""VISIBLE desktop switch with a bounded SendInput test; not off-screen.

Unlike posted messages to an inactive CreateDesktop desktop, SendInput targets
the current input desktop. SwitchDesktop displays the game's private desktop
on the user's monitor. Refuse to run unless --allow-visible-switch is explicit.
A watchdog and finally restore the original desktop if explicitly authorized.
"""
import ctypes as ct
from ctypes import wintypes as wt
import os
from pathlib import Path
import subprocess
import sys
import time

from theater_foreground_dismiss_probe import (
    GAME, LOG, capture, find_window, mouse_button, require_expected_modal, user,
)
from theater_foreground_input_diagnostic import (
    absolute_mouse_move, report_counts, unchanged,
)
from theater_foreground_menu_probe import require_coldwar_menu

sys.path.insert(0, r"E:\Projects\CSRM\Multiplayer\tests")
from window_input import ProcessInfo, StartupInfo, kernel  # noqa: E402

DESKTOP_SWITCHDESKTOP = 0x100
DESKTOP_READOBJECTS = 0x001
user.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, wt.LPVOID, wt.DWORD, wt.DWORD, wt.LPVOID]
user.CreateDesktopW.restype = wt.HANDLE
user.OpenInputDesktop.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
user.OpenInputDesktop.restype = wt.HANDLE
user.GetThreadDesktop.argtypes = [wt.DWORD]
user.GetThreadDesktop.restype = wt.HANDLE
user.SetThreadDesktop.argtypes = [wt.HANDLE]
user.SetThreadDesktop.restype = wt.BOOL
user.ClientToScreen.argtypes = [wt.HWND, ct.POINTER(wt.POINT)]
user.SwitchDesktop.argtypes = [wt.HANDLE]
user.SwitchDesktop.restype = wt.BOOL
user.CloseDesktop.argtypes = [wt.HANDLE]
user.GetUserObjectInformationW.argtypes = [wt.HANDLE, ct.c_int, wt.LPVOID, wt.DWORD, ct.POINTER(wt.DWORD)]
user.GetUserObjectInformationW.restype = wt.BOOL
kernel.GetCurrentThreadId.restype = wt.DWORD
kernel.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
kernel.TerminateProcess.argtypes = [wt.HANDLE, wt.UINT]
kernel.CloseHandle.argtypes = [wt.HANDLE]
kernel.CreateProcessW.argtypes = [wt.LPCWSTR, wt.LPWSTR, wt.LPVOID, wt.LPVOID, wt.BOOL,
                                  wt.DWORD, wt.LPVOID, wt.LPCWSTR,
                                  ct.POINTER(StartupInfo), ct.POINTER(ProcessInfo)]


def desktop_name(handle):
    buffer = ct.create_unicode_buffer(256)
    needed = wt.DWORD()
    if not user.GetUserObjectInformationW(handle, 2, buffer, ct.sizeof(buffer), ct.byref(needed)):
        raise ct.WinError(ct.get_last_error())
    return buffer.value


def ensure_game_alive(process):
    if kernel.WaitForSingleObject(process, 0) != 0x102:
        raise RuntimeError("The private-desktop game exited")


def click_client(hwnd, x, y):
    if user.GetForegroundWindow() != hwnd:
        raise RuntimeError("Private-desktop game is not foreground; click refused")
    point = wt.POINT(x, y)
    if not user.ClientToScreen(hwnd, ct.byref(point)):
        raise ct.WinError(ct.get_last_error())
    absolute_mouse_move(point.x, point.y)  # a real move, not SetCursorPos
    time.sleep(.25)
    if user.GetForegroundWindow() != hwnd:
        raise RuntimeError("Private-desktop game lost foreground; button refused")
    report_counts(hwnd)
    mouse_button(True)
    try:
        time.sleep(.12)
    finally:
        mouse_button(False)
    print(f"virtual_sendinput_click_client={x},{y} screen={point.x},{point.y}", flush=True)


def main():
    if "--allow-visible-switch" not in sys.argv[1:]:
        raise RuntimeError(
            "Refusing visible SwitchDesktop: private-desktop SendInput is not "
            "off-screen. Pass --allow-visible-switch only with explicit user approval.")
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("Cold War lock not owned")
    if not GAME.is_file():
        raise RuntimeError(f"Game missing: {GAME}")
    original = user.OpenInputDesktop(0, False, DESKTOP_SWITCHDESKTOP | DESKTOP_READOBJECTS)
    if not original:
        raise ct.WinError(ct.get_last_error())
    prior_thread = user.GetThreadDesktop(kernel.GetCurrentThreadId())
    name = f"ColdWar-Input-Test-{os.getpid()}"
    private = None
    process = None
    switched = False
    try:
        original_name = desktop_name(original)
        if original_name == name:
            raise RuntimeError("Original and test desktops unexpectedly match")
        private = user.CreateDesktopW(name, None, None, 0, 0x1FF, None)
        if not private:
            raise ct.WinError(ct.get_last_error())
        if not user.SetThreadDesktop(private):
            raise ct.WinError(ct.get_last_error())
        user.SetProcessDPIAware()
        si, pi = StartupInfo(), ProcessInfo()
        si.cb, si.desktop = ct.sizeof(si), name
        cmd = ct.create_unicode_buffer(subprocess.list2cmdline([str(GAME)]))
        started = time.time_ns()
        if not kernel.CreateProcessW(str(GAME), cmd, None, None, False, 0, None,
                                     str(GAME.parent), ct.byref(si), ct.byref(pi)):
            raise ct.WinError(ct.get_last_error())
        kernel.CloseHandle(pi.thread)
        process = pi.process
        pid = pi.pid
        print(f"virtual_game_pid={pid} desktop={name} original={original_name}", flush=True)
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            ensure_game_alive(process)
            try:
                if (LOG.stat().st_mtime_ns >= started
                        and "DX12 ImGui ready" in LOG.read_text(encoding="utf-8", errors="replace")):
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError("Private-desktop DX12 overlay did not initialize")
        hwnd = find_window(pid)
        time.sleep(170)
        ensure_game_alive(process)
        capture(hwnd, pid, 1)
        require_expected_modal(pid)

        # A separate process restores the original if this process crashes or
        # remains on the private input desktop for more than 45 seconds.
        watchdog = Path(__file__).with_name("theater_virtual_restore_watchdog.py")
        subprocess.Popen([sys.executable, str(watchdog), str(os.getpid()), original_name, name],
                         creationflags=0x08000000)  # CREATE_NO_WINDOW
        if not user.SwitchDesktop(private):
            raise ct.WinError(ct.get_last_error())
        switched = True
        print(f"private_desktop_switched_to_input={name}", flush=True)
        try:
            current = user.OpenInputDesktop(0, False, DESKTOP_READOBJECTS)
            if not current:
                raise ct.WinError(ct.get_last_error())
            try:
                if desktop_name(current) != name:
                    raise RuntimeError("Input desktop is not our private desktop; no SendInput")
            finally:
                user.CloseDesktop(current)
            if user.GetForegroundWindow() != hwnd:
                user.SetForegroundWindow(hwnd)
                time.sleep(.5)
            if user.GetForegroundWindow() != hwnd:
                raise RuntimeError("Private-desktop game did not become foreground; no SendInput")
            click_client(hwnd, 483, 634)
            time.sleep(8)
            capture(hwnd, pid, 2)
            still_modal = unchanged(pid, 2)
            print(f"virtual_modal_unchanged={still_modal}", flush=True)
            if "--navigate" in sys.argv[1:]:
                if still_modal:
                    raise RuntimeError("Modal unchanged; refusing further virtual-desktop clicks")
                click_client(hwnd, 1480, 350)  # Cold War tile on measured LOCAL screen
                time.sleep(6)
                capture(hwnd, pid, 3)
                require_coldwar_menu(pid)
                click_client(hwnd, 1180, 744)  # guarded ZOMBIES option
                time.sleep(8)
                capture(hwnd, pid, 4)
                print("inspect virtual Zombies menu before selecting a match", flush=True)
            report_counts(hwnd)
        finally:
            if not user.SwitchDesktop(original):
                raise ct.WinError(ct.get_last_error())
            switched = False
            print(f"original_input_desktop_restored={original_name}", flush=True)
        return 0
    finally:
        if switched:
            if not user.SwitchDesktop(original):
                print("CRITICAL: direct restore failed; watchdog must restore original desktop", flush=True)
            else:
                print("original_input_desktop_restored_in_cleanup", flush=True)
        if process:
            if kernel.WaitForSingleObject(process, 0) == 0x102:
                try:
                    hwnd = find_window(pid)
                    user.PostMessageW(hwnd, 0x10, 0, 0)
                except RuntimeError:
                    pass
                if kernel.WaitForSingleObject(process, 20000) == 0x102:
                    kernel.TerminateProcess(process, 1)  # only this game's handle
                    kernel.WaitForSingleObject(process, 20000)
            print(f"virtual_test_game_exited={kernel.WaitForSingleObject(process, 0) == 0}", flush=True)
            kernel.CloseHandle(process)
        if private:
            if not user.SetThreadDesktop(prior_thread):
                print("warning: test thread remains attached to private desktop", flush=True)
            user.CloseDesktop(private)
        user.CloseDesktop(original)


if __name__ == "__main__":
    raise SystemExit(main())
