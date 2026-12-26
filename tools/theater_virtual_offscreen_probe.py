"""True off-screen Cold War input probe: never SwitchDesktop or SendInput.

Runs in the existing CSRM-Test-* CreateDesktop harness. A test-only game DLL
supplies game-local foreground and cursor-position reads; input is addressed
solely to the game HWND on that inactive desktop. Captures prove/disprove effect.
"""
import ctypes as ct
from ctypes import wintypes as wt
import os
from pathlib import Path
import subprocess
import sys
import time

from theater_foreground_dismiss_probe import (
    GAME, LOG, capture, find_window, require_expected_modal, user,
)
from theater_foreground_input_diagnostic import unchanged, report_counts

sys.path.insert(0, r"E:\Projects\CSRM\Multiplayer\tests")
from window_input import private_desktop  # noqa: E402

user.GetThreadDesktop.argtypes = [wt.DWORD]
user.GetThreadDesktop.restype = wt.HANDLE
user.OpenInputDesktop.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
user.OpenInputDesktop.restype = wt.HANDLE
user.CloseDesktop.argtypes = [wt.HANDLE]
user.GetUserObjectInformationW.argtypes = [
    wt.HANDLE, ct.c_int, wt.LPVOID, wt.DWORD, ct.POINTER(wt.DWORD)]
user.GetUserObjectInformationW.restype = wt.BOOL
kernel = ct.WinDLL("kernel32", use_last_error=True)
kernel.GetCurrentThreadId.restype = wt.DWORD


def desktop_name(handle):
    buffer = ct.create_unicode_buffer(256)
    needed = wt.DWORD()
    if not user.GetUserObjectInformationW(
            handle, 2, buffer, ct.sizeof(buffer), ct.byref(needed)):
        raise ct.WinError(ct.get_last_error())
    return buffer.value


def require_inactive_private_desktop():
    private = desktop_name(user.GetThreadDesktop(kernel.GetCurrentThreadId()))
    active = user.OpenInputDesktop(0, False, 1)  # DESKTOP_READOBJECTS
    if not active:
        raise ct.WinError(ct.get_last_error())
    try:
        input_name = desktop_name(active)
    finally:
        user.CloseDesktop(active)
    if not private.startswith("CSRM-Test-") or private == input_name:
        raise RuntimeError(f"Refusing input: test={private} active={input_name}")
    print(f"offscreen_test_desktop={private} active_input_desktop={input_name}", flush=True)


def post_click(hwnd, pid, x, y):
    # Window-addressed only. Neither call can move the person's real cursor.
    point = ((y & 0xFFFF) << 16) | (x & 0xFFFF)
    for mx, my in ((x - 1, y - 1), (x, y)):
        lp = ((my & 0xFFFF) << 16) | (mx & 0xFFFF)
        if not user.PostMessageW(hwnd, 0x0200, 0, lp):  # WM_MOUSEMOVE
            raise ct.WinError(ct.get_last_error())
        time.sleep(.08)
    time.sleep(.6)
    capture(hwnd, pid, 2)
    print(f"offscreen_hover_unchanged={unchanged(pid, 2)}", flush=True)
    if not user.PostMessageW(hwnd, 0x0201, 1, point):  # WM_LBUTTONDOWN
        raise ct.WinError(ct.get_last_error())
    time.sleep(.4)
    if not user.PostMessageW(hwnd, 0x0202, 0, point):  # WM_LBUTTONUP
        raise ct.WinError(ct.get_last_error())
    print(f"posted_offscreen_click_client={x},{y}", flush=True)


def direct_wndproc_click(hwnd, pid, x, y):
    # Only the custom WM_APP control message is posted. The game-window
    # subclass invokes the original WndProc from its own GUI thread.
    def phase(stage, mx, my):
        point = ((my & 0xFFFF) << 16) | (mx & 0xFFFF)
        if not user.PostMessageW(hwnd, 0x8000 + 0x415, stage, point):
            raise ct.WinError(ct.get_last_error())

    phase(0, x - 1, y - 1)
    time.sleep(.12)
    phase(0, x, y)
    time.sleep(.6)
    capture(hwnd, pid, 2)
    print(f"offscreen_hover_unchanged={unchanged(pid, 2)}", flush=True)
    phase(1, x, y)
    time.sleep(.4)
    phase(2, x, y)
    print(f"game_thread_wndproc_click_client={x},{y}", flush=True)


def run_child():
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("Cold War lock not owned")
    require_inactive_private_desktop()
    environment = dict(os.environ)
    environment["CWHOOK_OFFSCREEN_INPUT_TEST"] = "1"  # only this game child
    started = time.time_ns()
    game = subprocess.Popen([str(GAME)], cwd=str(GAME.parent), env=environment)
    print(f"offscreen_game_pid={game.pid}", flush=True)
    try:
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            if game.poll() is not None:
                raise RuntimeError(f"Off-screen game exited early: {game.returncode}")
            try:
                if (LOG.stat().st_mtime_ns >= started
                        and "DX12 ImGui ready" in LOG.read_text(encoding="utf-8", errors="replace")):
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError("Off-screen DX12 overlay did not initialize")
        hwnd = find_window(game.pid)
        time.sleep(170)
        if game.poll() is not None:
            raise RuntimeError(f"Off-screen game exited before modal: {game.returncode}")
        capture(hwnd, game.pid, 1)
        require_expected_modal(game.pid)
        require_inactive_private_desktop()
        if "hidden-desktop foreground cursor and button-state test hooks installed" not in LOG.read_text(
                encoding="utf-8", errors="replace"):
            raise RuntimeError("Test-only game foreground hook was not installed")
        if not user.PostMessageW(hwnd, 0x8000 + 0x413, 0, 0):
            raise ct.WinError(ct.get_last_error())  # activate/focus on its own desktop
        time.sleep(.25)
        report_counts(hwnd)
        if "--activate" in sys.argv[2:]:
            if not user.PostMessageW(hwnd, 0x8000 + 0x416, 0, 0):
                raise ct.WinError(ct.get_last_error())
            print("game_thread_activation_messages_requested", flush=True)
            time.sleep(1)
            require_inactive_private_desktop()
            report_counts(hwnd)
        if "--direct-wndproc" in sys.argv[2:]:
            direct_wndproc_click(hwnd, game.pid, 483, 634)
        else:
            post_click(hwnd, game.pid, 483, 634)
        time.sleep(9)
        capture(hwnd, game.pid, 3)
        report_counts(hwnd)
        still_modal = unchanged(game.pid, 3)
        print(f"offscreen_modal_unchanged={still_modal}", flush=True)
        require_inactive_private_desktop()
        # A delivered message or changed frame is NOT proof that the LOCAL
        # selector appeared. Require human verification of a changed capture.
        return 2 if still_modal else 3
    finally:
        if game.poll() is None:
            try:
                hwnd = find_window(game.pid)
                user.PostMessageW(hwnd, 0x10, 0, 0)  # WM_CLOSE, this PID only
                game.wait(timeout=20)
            except (RuntimeError, subprocess.TimeoutExpired):
                game.terminate()
                game.wait(timeout=20)
        print(f"offscreen_game_exited={game.poll() is not None}", flush=True)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--child"]:
        raise SystemExit(run_child())
    # The parent creates an INACTIVE desktop; unlike the earlier visible
    # SwitchDesktop probe, this path never activates it.
    raise SystemExit(private_desktop(Path(__file__), ["--child", *sys.argv[1:]]))
