"""Foreground-only: dismiss the startup modal and select the Cold War tile."""
import ctypes as ct
from ctypes import wintypes as wt
from pathlib import Path
import subprocess
import sys
import time

from PIL import Image, ImageChops, ImageStat

from theater_foreground_dismiss_probe import (
    GAME, LOG, capture, find_window, mouse_button, require_expected_modal, user,
)
from theater_foreground_input_diagnostic import absolute_mouse_move, unchanged


def click_client(hwnd, x, y):
    if user.GetForegroundWindow() != hwnd:
        raise RuntimeError("Game lost foreground; no click sent")
    point = wt.POINT(x, y)
    if not user.ClientToScreen(hwnd, ct.byref(point)):
        raise ct.WinError(ct.get_last_error())
    absolute_mouse_move(point.x, point.y)
    time.sleep(.25)
    if user.GetForegroundWindow() != hwnd:
        raise RuntimeError("Game lost foreground after mouse move")
    print(f"click_client={x},{y} screen={point.x},{point.y}", flush=True)
    mouse_button(True)
    try:
        time.sleep(.12)
    finally:
        mouse_button(False)


def require_coldwar_menu(pid):
    area = (1090, 722, 1295, 770)  # includes the ZOMBIES option
    with Image.open(r"F:\OpenCode\cw_foreground_12872_3.png") as reference:
        with Image.open(rf"F:\OpenCode\cw_foreground_{pid}_3.png") as actual:
            if reference.size != actual.size:
                raise RuntimeError("Cold War menu display size changed")
            delta = ImageChops.difference(
                reference.convert("RGB").crop(area), actual.convert("RGB").crop(area))
            if max(ImageStat.Stat(delta).mean) > 25:
                raise RuntimeError("Expected Cold War ZOMBIES option not visible")


def require_zombies_find_games(pid):
    area = (1215, 895, 1455, 980)  # CREATE YOUR MATCH
    with Image.open(r"F:\OpenCode\cw_foreground_18952_4.png") as reference:
        with Image.open(rf"F:\OpenCode\cw_foreground_{pid}_4.png") as actual:
            if reference.size != actual.size:
                raise RuntimeError("Zombies menu display size changed")
            delta = ImageChops.difference(
                reference.convert("RGB").crop(area), actual.convert("RGB").crop(area))
            if max(ImageStat.Stat(delta).mean) > 35:
                raise RuntimeError("Expected CREATE YOUR MATCH button not visible")


def require_multiplayer_find_games(pid):
    area = (1240, 907, 1400, 952)  # CREATE YOUR MATCH label, avoid animated edges
    with Image.open(r"F:\OpenCode\cw_foreground_7224_4.png") as reference:
        with Image.open(rf"F:\OpenCode\cw_foreground_{pid}_4.png") as actual:
            if reference.size != actual.size:
                raise RuntimeError("Multiplayer menu display size changed")
            delta = ImageChops.difference(
                reference.convert("RGB").crop(area), actual.convert("RGB").crop(area))
            if max(ImageStat.Stat(delta).mean) > 50:
                raise RuntimeError("Expected multiplayer CREATE YOUR MATCH button not visible")


def require_zombies_lobby(pid):
    area = (90, 210, 465, 280)  # left-side PLAY selection
    with Image.open(r"F:\OpenCode\cw_foreground_1780_5.png") as reference:
        with Image.open(rf"F:\OpenCode\cw_foreground_{pid}_5.png") as actual:
            if reference.size != actual.size:
                raise RuntimeError("Zombies lobby display size changed")
            delta = ImageChops.difference(
                reference.convert("RGB").crop(area), actual.convert("RGB").crop(area))
            if max(ImageStat.Stat(delta).mean) > 30:
                raise RuntimeError("Expected Zombies PLAY selection not visible")


def require_multiplayer_lobby(pid):
    area = (90, 210, 465, 280)  # left-side PLAY selection
    with Image.open(r"F:\OpenCode\cw_foreground_17604_5.png") as reference:
        with Image.open(rf"F:\OpenCode\cw_foreground_{pid}_5.png") as actual:
            if reference.size != actual.size:
                raise RuntimeError("Multiplayer lobby display size changed")
            delta = ImageChops.difference(
                reference.convert("RGB").crop(area), actual.convert("RGB").crop(area))
            if max(ImageStat.Stat(delta).mean) > 30:
                raise RuntimeError("Expected multiplayer PLAY selection not visible")


def require_multiplayer_choose_class(pid):
    area = (90, 365, 340, 415)  # highlighted Custom 5 class
    with Image.open(r"F:\OpenCode\cw_foreground_10448_6.png") as reference:
        with Image.open(rf"F:\OpenCode\cw_foreground_{pid}_6.png") as actual:
            if reference.size != actual.size:
                raise RuntimeError("Multiplayer class menu display size changed")
            delta = ImageChops.difference(
                reference.convert("RGB").crop(area), actual.convert("RGB").crop(area))
            if max(ImageStat.Stat(delta).mean) > 30:
                raise RuntimeError("Expected multiplayer CHOOSE CLASS option not visible")


def main():
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("Cold War lock not owned")
    user.SetProcessDPIAware()
    start = time.time_ns()
    game = subprocess.Popen([str(GAME)], cwd=str(GAME.parent))
    print(f"foreground_game_pid={game.pid}", flush=True)
    try:
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            if game.poll() is not None:
                raise RuntimeError(f"Game exited during startup: {game.returncode}")
            try:
                if (LOG.stat().st_mtime_ns >= start
                        and "DX12 ImGui ready" in LOG.read_text(encoding="utf-8", errors="replace")):
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError("DX12 overlay did not initialize")
        hwnd = find_window(game.pid)
        time.sleep(170)
        capture(hwnd, game.pid, 1)
        require_expected_modal(game.pid)
        if user.GetForegroundWindow() != hwnd:
            user.SetForegroundWindow(hwnd)
            time.sleep(.5)
        if user.GetForegroundWindow() != hwnd:
            raise RuntimeError("Game window did not become foreground")
        click_client(hwnd, 483, 634)
        time.sleep(10)
        capture(hwnd, game.pid, 2)
        if unchanged(game.pid, 2):
            raise RuntimeError("Dismiss did not work; refusing to navigate")
        click_client(hwnd, 1480, 350)  # Cold War tile on observed 1858x1057 LOCAL screen.
        time.sleep(8)
        capture(hwnd, game.pid, 3)
        if "--multiplayer" in sys.argv[1:]:
            require_coldwar_menu(game.pid)
            click_client(hwnd, 1180, 687)
            time.sleep(12)
            capture(hwnd, game.pid, 4)
            if "--create" in sys.argv[1:]:
                require_multiplayer_find_games(game.pid)
                click_client(hwnd, 1330, 930)
                time.sleep(12)
                capture(hwnd, game.pid, 5)
                if "--play" in sys.argv[1:]:
                    require_multiplayer_lobby(game.pid)
                    click_client(hwnd, 210, 245)
                    if "--spawn" in sys.argv[1:]:
                        print("multiplayer_play_clicked; waiting for class selection", flush=True)
                        deadline = time.monotonic() + 100
                        while time.monotonic() < deadline:
                            if game.poll() is not None:
                                raise RuntimeError(f"Game exited during match load: {game.returncode}")
                            time.sleep(2)
                        capture(hwnd, game.pid, 6)
                        require_multiplayer_choose_class(game.pid)
                        click_client(hwnd, 210, 390)
                        time.sleep(35)
                        if game.poll() is not None:
                            raise RuntimeError(f"Game exited after class selection: {game.returncode}")
                        capture(hwnd, game.pid, 7)
                        if user.GetForegroundWindow() == hwnd:
                            from theater_foreground_action import send_key
                            send_key(0x2D)
                            time.sleep(2)
                            capture(hwnd, game.pid, 8)
                        print("inspect gameplay capture; recording still needs evaluation", flush=True)
                    else:
                        print("multiplayer_play_clicked; awaiting first recording stream write", flush=True)
                        deadline = time.monotonic() + 180
                        while time.monotonic() < deadline:
                            if game.poll() is not None:
                                raise RuntimeError(f"Game exited during match load: {game.returncode}")
                            if "received first" in LOG.read_text(encoding="utf-8", errors="replace"):
                                print("first_stream_write_observed", flush=True)
                                break
                            time.sleep(2)
                        else:
                            print("no_first_stream_write_within_180_seconds", flush=True)
                        capture(hwnd, game.pid, 6)
                        time.sleep(45)
                        if game.poll() is not None:
                            raise RuntimeError(f"Game exited during hosted MP: {game.returncode}")
                        capture(hwnd, game.pid, 7)
                        if user.GetForegroundWindow() == hwnd:
                            from theater_foreground_action import send_key
                            send_key(0x2D)  # panel counters before game close
                            time.sleep(2)
                            capture(hwnd, game.pid, 8)
                        print("hosted multiplayer captured; close game to flush", flush=True)
                else:
                    print("inspect fifth capture before starting hosted MP", flush=True)
            else:
                print("inspect fourth capture before selecting a multiplayer match", flush=True)
        if "--zombies" in sys.argv[1:]:
            require_coldwar_menu(game.pid)
            click_client(hwnd, 1180, 744)
            time.sleep(12)
            capture(hwnd, game.pid, 4)
            if "--create" in sys.argv[1:]:
                require_zombies_find_games(game.pid)
                click_client(hwnd, 1330, 930)
                time.sleep(12)
                capture(hwnd, game.pid, 5)
                if "--play" in sys.argv[1:]:
                    require_zombies_lobby(game.pid)
                    click_client(hwnd, 210, 245)
                    print("zombies_play_clicked; awaiting first recording stream write", flush=True)
                    deadline = time.monotonic() + 180
                    while time.monotonic() < deadline:
                        if game.poll() is not None:
                            raise RuntimeError(f"Game exited during match load: {game.returncode}")
                        if "received first" in LOG.read_text(encoding="utf-8", errors="replace"):
                            print("first_stream_write_observed", flush=True)
                            break
                        time.sleep(2)
                    else:
                        print("no_first_stream_write_within_180_seconds", flush=True)
                    capture(hwnd, game.pid, 6)
                    time.sleep(75)
                    if game.poll() is not None:
                        raise RuntimeError(f"Game exited during recording: {game.returncode}")
                    capture(hwnd, game.pid, 7)
                    if "--gate-snapshot" in sys.argv[1:] and user.GetForegroundWindow() == hwnd:
                        from theater_foreground_action import send_key
                        send_key(0x2D)
                        time.sleep(2)
                        capture(hwnd, game.pid, 8)
                    print("recording gameplay captured; close game to flush", flush=True)
                else:
                    print("inspect fifth capture before pressing PLAY", flush=True)
                if "--hold" in sys.argv[1:]:
                    marker = Path(r"F:\OpenCode") / f"cw_foreground_lobby_ready_{game.pid}.txt"
                    with marker.open("x", encoding="utf-8") as ready:
                        ready.write(f"pid={game.pid}\ncapture=F:\\OpenCode\\cw_foreground_{game.pid}_5.png\n")
                    print(f"foreground_lobby_hold_pid={game.pid} ready={marker}", flush=True)
                    try:
                        game.wait(timeout=900)  # External PID-checked actions may close it sooner.
                    except subprocess.TimeoutExpired:
                        print("lobby_hold_timeout; closing started game", flush=True)
            else:
                print("inspect fourth capture before selecting a Zombies match", flush=True)
        elif "--multiplayer" not in sys.argv[1:]:
            print("inspect third capture before choosing Zombies menu coordinates", flush=True)
        return 0
    finally:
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
