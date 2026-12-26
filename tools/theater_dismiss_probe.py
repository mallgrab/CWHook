"""Probe the game's startup ERROR dismissal on the private test desktop.

Run only via E:\Projects\CSRM\Multiplayer\tests\window_input.py after the
caller claims E:\LOCK.md and backs up/installs the chosen DLL. Posts mouse
messages to this game's HWND; never switches the input desktop or uses the
interactive desktop's mouse. Captures only the game window via PrintWindow.
"""
import os
from pathlib import Path
import subprocess
import sys
import time

from PIL import Image

sys.path.insert(0, r"E:\Projects\CSRM\Multiplayer\tests")
from window_input import GameWindow, user  # noqa: E402
from ctypes import wintypes as wt
import ctypes as ct


GAME = Path(r"D:\Games\coldwar\BlackOpsColdWar.exe")
LOG = GAME.parent / "log.txt"
OUTPUT = Path(r"F:\OpenCode")


def screenshot(window, slot):
    dest = GAME.parent / f"cw_gpu_{window.pid}_{slot}.bmp"
    copy = OUTPUT / f"cw_gpu_{window.pid}_{slot}.png"
    if dest.exists():
        raise RuntimeError(f"Capture path already exists: {dest}")
    if copy.exists():
        raise RuntimeError(f"Capture output already exists: {copy}")
    window.post(0x8000 + 0x412, slot - 1, 0)
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        if dest.exists() and dest.stat().st_size > 54:
            try:
                with Image.open(dest) as image:
                    rgb = image.convert("RGB")
                    nonblack = rgb.getbbox() is not None
                    rgb.save(copy)
                    print(f"gpu_capture_{slot}={copy} size={image.size} nonblack={nonblack}", flush=True)
                    return nonblack
            except OSError:
                pass  # The writer may still be finishing the BMP.
        time.sleep(0.25)
    print(f"gpu_capture_{slot}_not_observed", flush=True)
    return False


def main():
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("The test desktop does not own the Cold War lock")
    start_ns = time.time_ns()
    game = subprocess.Popen([str(GAME)], cwd=str(GAME.parent))
    print(f"private_desktop_game_pid={game.pid}", flush=True)
    try:
        start = time.monotonic()
        while time.monotonic() - start < 180:
            if game.poll() is not None:
                raise RuntimeError(f"Game exited early: {game.returncode}")
            try:
                if (LOG.stat().st_mtime_ns >= start_ns
                        and "DX12 ImGui ready" in LOG.read_text(encoding="utf-8", errors="replace")):
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError("DX12 overlay did not initialize")
        window = GameWindow(game.pid)
        # A previous 12-second capture was still shader compilation, not the
        # ERROR modal. Earlier visible-desktop repro reached it near 1m50s.
        print("waiting_for_post_startup_modal", flush=True)
        time.sleep(170)
        if game.poll() is not None:
            raise RuntimeError(f"Game exited before modal test: {game.returncode}")
        first = screenshot(window, 1)
        rect = wt.RECT()
        if not user.GetClientRect(window.hwnd, ct.byref(rect)):
            raise ct.WinError(ct.get_last_error())
        width, height = rect.right - rect.left, rect.bottom - rect.top
        # Captured 1858x1057 frame: Dismiss spans x=307..665, y=616..649.
        x, y = round(width * 0.26), round(height * 0.60)
        print(f"window={window.hwnd:#x} client={width}x{height} click={x},{y}", flush=True)
        detail = x | y << 16
        window.post(0x8000 + 0x413, 0, 0)  # real SetFocus on game's GUI thread
        time.sleep(0.25)
        window.post(0x001C, 1, 0)  # WM_ACTIVATEAPP, private window only
        window.post(0x0006, 1, 0)  # WM_ACTIVATE / WA_ACTIVE
        window.post(0x0007, 0, 0)  # WM_SETFOCUS
        window.post(0x200, 0, detail)  # WM_MOUSEMOVE
        time.sleep(0.1)
        window.post(0x201, 1, detail)
        window.post(0x202, 0, detail)
        time.sleep(10)
        second = screenshot(window, 2)
        # Game menus may consume keyboard messages even when their mouse
        # cursor is driven through RawInput instead of posted WM_MOUSE*.
        window.post(0x001C, 1, 0)  # WM_ACTIVATEAPP
        window.post(0x0007, 0, 0)  # WM_SETFOCUS to the game HWND
        window.key(0x1C, True)     # Return
        window.key(0x1C, False)
        window.post(0x0102, 13, 0)  # WM_CHAR
        time.sleep(10)
        third = screenshot(window, 3)
        print("dismiss_click_and_enter_posted; examine GPU captures before claiming success", flush=True)
        return 0 if first and second and third else 1
    finally:
        if game.poll() is None:
            try:
                window = GameWindow(game.pid)
                user.PostMessageW(window.hwnd, 0x10, 0, 0)
                game.wait(timeout=20)
            except (RuntimeError, subprocess.TimeoutExpired):
                game.terminate()
                game.wait(timeout=20)
        print(f"test_game_exited={game.poll() is not None}", flush=True)


if __name__ == "__main__":
    sys.exit(main())
