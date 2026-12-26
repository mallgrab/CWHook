"""Foreground-only DX12 modal click/Enter with game WndProc input counts."""
import ctypes as ct
from ctypes import wintypes as wt
from pathlib import Path
import subprocess
import time

from PIL import Image, ImageChops

from theater_foreground_dismiss_probe import (
    GAME, LOG, OUTPUT, Input, MouseInput, capture, find_window,
    mouse_button, require_expected_modal, user,
)


class KeyboardInput(ct.Structure):
    _fields_ = [("vk", wt.WORD), ("scan", wt.WORD),
                ("flags", wt.DWORD), ("time", wt.DWORD),
                ("extra", ct.c_size_t)]


# The shared Input union is only used for mouse events in the first script.
class KeyboardUnion(ct.Union):
    _fields_ = [("mouse", MouseInput), ("keyboard", KeyboardInput)]


class AnyInput(ct.Structure):
    _fields_ = [("kind", wt.DWORD), ("data", KeyboardUnion)]


def press_return():
    assert ct.sizeof(AnyInput) == ct.sizeof(Input) == 40
    for flags in (0, 0x0002):  # KEYEVENTF_KEYUP
        event = AnyInput()
        event.kind = 1  # INPUT_KEYBOARD
        event.data.keyboard.vk = 0x0D
        event.data.keyboard.flags = flags
        if user.SendInput(1, ct.byref(event), ct.sizeof(event)) != 1:
            raise ct.WinError(ct.get_last_error())


def absolute_mouse_move(x, y):
    # Earlier Cold War foreground testing (MarathonBypass/RE/
    # NEW_AGENT_coldwar_backup_20261218.md) needed this actual SendInput
    # movement event before button down/up. SetCursorPos alone did not work.
    width = user.GetSystemMetrics(0)
    height = user.GetSystemMetrics(1)
    if not (0 <= x < width and 0 <= y < height):
        raise RuntimeError(f"Button location {x},{y} is outside primary display")
    event = Input()
    event.kind = 0
    event.data.mouse.dx = round(x * 65535 / max(1, width - 1))
    event.data.mouse.dy = round(y * 65535 / max(1, height - 1))
    event.data.mouse.flags = 0x0001 | 0x8000  # MOVE | ABSOLUTE
    if user.SendInput(1, ct.byref(event), ct.sizeof(event)) != 1:
        raise ct.WinError(ct.get_last_error())


def report_counts(hwnd):
    if not user.PostMessageW(hwnd, 0x8000 + 0x414, 0, 0):
        raise ct.WinError(ct.get_last_error())


def unchanged(pid, later_slot):
    with Image.open(OUTPUT / f"cw_foreground_{pid}_1.png") as original:
        with Image.open(OUTPUT / f"cw_foreground_{pid}_{later_slot}.png") as later:
            bounds = (245, 246, 1612, 805)
            return ImageChops.difference(
                original.convert("RGB").crop(bounds),
                later.convert("RGB").crop(bounds)).getbbox() is None


def main():
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("Cold War lock not owned")
    user.SetProcessDPIAware()
    started = time.time_ns()
    game = subprocess.Popen([str(GAME)], cwd=str(GAME.parent))
    print(f"foreground_game_pid={game.pid}", flush=True)
    pressed = False
    try:
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            if game.poll() is not None:
                raise RuntimeError(f"Game exited during startup: {game.returncode}")
            try:
                if (LOG.stat().st_mtime_ns >= started
                        and "DX12 ImGui ready" in LOG.read_text(encoding="utf-8", errors="replace")):
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError("DX12 overlay did not initialize")
        hwnd = find_window(game.pid)
        time.sleep(170)
        if game.poll() is not None:
            raise RuntimeError("Game exited before modal capture")
        capture(hwnd, game.pid, 1)
        require_expected_modal(game.pid)
        report_counts(hwnd)
        rect = wt.RECT()
        if not user.GetClientRect(hwnd, ct.byref(rect)):
            raise ct.WinError(ct.get_last_error())
        x, y = round(rect.right * .26), round(rect.bottom * .60)
        point = wt.POINT(x, y)
        if not user.ClientToScreen(hwnd, ct.byref(point)):
            raise ct.WinError(ct.get_last_error())
        if user.GetForegroundWindow() != hwnd:
            user.SetForegroundWindow(hwnd)
            time.sleep(.5)
        if user.GetForegroundWindow() != hwnd:
            raise RuntimeError("Game is not foreground; no synthetic input sent")
        absolute_mouse_move(point.x, point.y)
        time.sleep(.4)
        if user.GetForegroundWindow() != hwnd:
            raise RuntimeError("Game lost foreground; no click sent")
        print(f"absolute_sendinput_move_client={x},{y} screen={point.x},{point.y}", flush=True)
        report_counts(hwnd)
        capture(hwnd, game.pid, 2)
        mouse_button(True)
        pressed = True
        time.sleep(.15)
        mouse_button(False)
        pressed = False
        time.sleep(10)
        report_counts(hwnd)
        capture(hwnd, game.pid, 3)
        same = unchanged(game.pid, 3)
        print(f"modal_unchanged_after_sendinput_click={same}", flush=True)
        if same:
            if user.GetForegroundWindow() != hwnd:
                raise RuntimeError("Game lost foreground; no Enter sent")
            press_return()
            time.sleep(10)
            report_counts(hwnd)
            capture(hwnd, game.pid, 4)
            print(f"modal_unchanged_after_sendinput_enter={unchanged(game.pid, 4)}", flush=True)
        return 0
    finally:
        if pressed:
            mouse_button(False)
        if game.poll() is None:
            try:
                hwnd = find_window(game.pid)
                user.PostMessageW(hwnd, 0x10, 0, 0)
                game.wait(timeout=20)
            except (RuntimeError, subprocess.TimeoutExpired):
                game.terminate()
                game.wait(timeout=20)
        print(f"test_game_exited={game.poll() is not None}", flush=True)


if __name__ == "__main__":
    raise SystemExit(main())
