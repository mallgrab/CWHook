"""Foreground-only Cold War UI test. Never launches a private desktop."""
import ctypes as ct
from ctypes import wintypes as wt
from pathlib import Path
import subprocess
import time

from PIL import Image, ImageChops, ImageStat

GAME = Path(r"D:\Games\coldwar\BlackOpsColdWar.exe")
LOG = GAME.parent / "log.txt"
OUTPUT = Path(r"F:\OpenCode")
user = ct.WinDLL("user32", use_last_error=True)
callback = ct.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
user.EnumWindows.argtypes = [callback, wt.LPARAM]
user.GetWindowThreadProcessId.argtypes = [wt.HWND, ct.POINTER(wt.DWORD)]
user.GetClientRect.argtypes = [wt.HWND, ct.POINTER(wt.RECT)]
user.ClientToScreen.argtypes = [wt.HWND, ct.POINTER(wt.POINT)]
user.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user.GetForegroundWindow.restype = wt.HWND
user.SetForegroundWindow.argtypes = [wt.HWND]
user.SetCursorPos.argtypes = [ct.c_int, ct.c_int]
user.SendInput.argtypes = [wt.UINT, ct.c_void_p, ct.c_int]
user.SendInput.restype = wt.UINT


class MouseInput(ct.Structure):
    _fields_ = [("dx", wt.LONG), ("dy", wt.LONG), ("data", wt.DWORD),
                ("flags", wt.DWORD), ("time", wt.DWORD), ("extra", ct.c_size_t)]


class InputUnion(ct.Union):
    _fields_ = [("mouse", MouseInput)]


class Input(ct.Structure):
    _fields_ = [("kind", wt.DWORD), ("data", InputUnion)]


def find_window(pid):
    windows = []

    @callback
    def visit(hwnd, _):
        owner, rect = wt.DWORD(), wt.RECT()
        user.GetWindowThreadProcessId(hwnd, ct.byref(owner))
        if owner.value == pid and user.GetClientRect(hwnd, ct.byref(rect)):
            area = (rect.right - rect.left) * (rect.bottom - rect.top)
            if area > 0:
                windows.append((area, hwnd))
        return True

    if not user.EnumWindows(visit, 0) or not windows:
        raise RuntimeError(f"No game window for PID {pid}")
    return max(windows)[1]


def capture(hwnd, pid, slot, directory=GAME.parent, *, output=OUTPUT, source_slot=None):
    if source_slot is None:
        source_slot = slot
    source = directory / f"cw_gpu_{pid}_{source_slot}.bmp"
    destination = output / f"cw_foreground_{pid}_{slot}.png"
    if source.exists() or destination.exists():
        raise RuntimeError("Capture filename already exists; refusing to overwrite")
    if not user.PostMessageW(hwnd, 0x8000 + 0x412, source_slot - 1, 0):
        raise ct.WinError(ct.get_last_error())
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        if source.exists() and source.stat().st_size > 54:
            try:
                with Image.open(source) as image:
                    image.save(destination)
                    print(f"capture_{slot}={destination} size={image.size}", flush=True)
                    return destination
            except OSError:
                pass
        time.sleep(.25)
    raise RuntimeError(f"No DX12 frame captured in slot {slot}")


def require_expected_modal(pid, output=OUTPUT):
    reference = OUTPUT / "cw_gpu_10064_1.png"
    actual = output / f"cw_foreground_{pid}_1.png"
    with Image.open(reference) as before, Image.open(actual) as now:
        if before.size != now.size:
            raise RuntimeError("Display size differs from the measured DISMISS target")
        for area in ((820, 300, 1030, 350), (300, 611, 670, 652)):
            difference = ImageChops.difference(
                before.convert("RGB").crop(area), now.convert("RGB").crop(area))
            if max(ImageStat.Stat(difference).mean) > 15:
                raise RuntimeError("Expected ERROR/DISMISS screen not present; no click sent")


def mouse_button(down):
    event = Input()
    event.kind = 0  # INPUT_MOUSE
    event.data.mouse.flags = 0x0002 if down else 0x0004
    if user.SendInput(1, ct.byref(event), ct.sizeof(event)) != 1:
        raise ct.WinError(ct.get_last_error())


def main():
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("Cold War lock not owned")
    assert ct.sizeof(Input) == 40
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
        print(f"game_hwnd={hwnd:#x}", flush=True)
        time.sleep(170)
        if game.poll() is not None:
            raise RuntimeError("Game exited before modal capture")
        capture(hwnd, game.pid, 1)
        require_expected_modal(game.pid)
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
            raise RuntimeError("Game did not become foreground; refusing to send mouse input")
        if not user.SetCursorPos(point.x, point.y):
            raise ct.WinError(ct.get_last_error())
        time.sleep(.25)
        if user.GetForegroundWindow() != hwnd:
            raise RuntimeError("Game lost foreground; refusing to click")
        print(f"foreground_click_client={x},{y} screen={point.x},{point.y}", flush=True)
        mouse_button(True)
        pressed = True
        time.sleep(.1)
        mouse_button(False)
        pressed = False
        time.sleep(10)
        capture(hwnd, game.pid, 2)
        time.sleep(20)
        capture(hwnd, game.pid, 3)
        print("compare captured frames before claiming modal dismissal", flush=True)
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
