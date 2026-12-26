"""Cold War overlay startup smoke test on a private Windows desktop.

Run through E:\Projects\CSRM\Multiplayer\tests\window_input.py, never directly.
The caller must claim E:\LOCK.md and install a backed-up test DLL first.
Only the process started here is closed; the user's interactive desktop is not
activated or used for input.
"""
import os
from pathlib import Path
import subprocess
import sys
import time

sys.path.insert(0, r"E:\Projects\CSRM\Multiplayer\tests")
from window_input import GameWindow, user  # noqa: E402

GAME = Path(r"D:\Games\coldwar\BlackOpsColdWar.exe")
LOG = GAME.parent / "log.txt"


def main():
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("The test desktop does not own the Cold War lock")
    if not GAME.is_file():
        raise RuntimeError(f"Missing game: {GAME}")

    start_ns = time.time_ns()
    game = subprocess.Popen([str(GAME)], cwd=str(GAME.parent))
    print(f"private_desktop_game_pid={game.pid}", flush=True)
    try:
        deadline = time.monotonic() + 180
        ready = False
        while time.monotonic() < deadline:
            if game.poll() is not None:
                print(f"game_exited_early={game.returncode}", flush=True)
                break
            try:
                if LOG.stat().st_mtime_ns >= start_ns:
                    text = LOG.read_text(encoding="utf-8", errors="replace")
                    if "DX12 ImGui ready" in text:
                        print("dx12_imgui_ready", flush=True)
                        print("mouse_hooks_installed=" +
                              str("mouse unlock hooks installed" in text), flush=True)
                        ready = True
                        break
            except (OSError, UnicodeError):
                pass
            time.sleep(1)
        if not ready:
            print("overlay_not_ready_within_timeout", flush=True)
            return 1
        # Window-addressed Insert; do not send keys to the interactive desktop.
        window = GameWindow(game.pid)
        window.key(0x52, True)
        window.key(0x52, False)
        print(f"insert_posted_to={window.hwnd:#x}", flush=True)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if "panel opened" in LOG.read_text(encoding="utf-8", errors="replace"):
                print("panel_opened_by_wndproc", flush=True)
                break
            time.sleep(0.25)
        else:
            print("panel_open_not_observed", flush=True)
            return 1
        window.key(0x52, True)
        window.key(0x52, False)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            if "panel closed" in LOG.read_text(encoding="utf-8", errors="replace"):
                print("panel_closed_by_wndproc", flush=True)
                return 0
            time.sleep(0.25)
        print("panel_close_not_observed", flush=True)
        return 1
    finally:
        if game.poll() is None:
            try:
                window = GameWindow(game.pid)
                user.PostMessageW(window.hwnd, 0x10, 0, 0)  # WM_CLOSE
                game.wait(timeout=20)
            except (RuntimeError, subprocess.TimeoutExpired):
                # This is solely our new off-screen test process; avoid
                # orphaning it on a desktop that is about to be destroyed.
                game.terminate()
                game.wait(timeout=20)
        print(f"test_game_exited={game.poll() is not None}", flush=True)


if __name__ == "__main__":
    sys.exit(main())
