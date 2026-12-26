"""Capture an honest four-frame DX12 time-lapse of a private-desktop click.

Run only via run_private_desktop_test.ps1. The red target marker and captions
are annotations added AFTER capture, not a cursor or evidence of raw input.
"""
import ctypes as ct
from ctypes import wintypes as wt
from pathlib import Path
import subprocess
import sys
import time

from PIL import Image, ImageDraw, ImageFont

from theater_dismiss_probe import GAME, LOG, OUTPUT, GameWindow, screenshot, user


def make_video(pid, stages, x, y, suffix=""):
    destination = OUTPUT / f"cw_dismiss_click_{pid}{suffix}.mp4"
    if destination.exists():
        raise RuntimeError(f"Refusing to overwrite {destination}")
    with Image.open(OUTPUT / f"cw_gpu_{pid}_1.png") as first:
        width, height = first.size
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "rawvideo",
           "-pixel_format", "rgb24", "-video_size", f"{width}x{height}",
           "-framerate", "2", "-i", "-", "-an", "-c:v", "libx264",
           "-crf", "23", "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2",
           "-pix_fmt", "yuv420p", "-movflags", "+faststart",
           str(destination)]
    encoder = subprocess.Popen(cmd, stdin=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        for slot, caption in enumerate(stages, 1):
            with Image.open(OUTPUT / f"cw_gpu_{pid}_{slot}.png") as original:
                frame = original.convert("RGB")
            draw = ImageDraw.Draw(frame)
            draw.rectangle((0, 0, width, 105), fill=(0, 0, 0))
            draw.text((22, 16), f"Actual game DX12 frame {slot}/4: {caption}",
                      fill="white", font=ImageFont.load_default(size=24))
            draw.text((22, 57),
                      "Red ring = annotated target, NOT an OS cursor or raw-input event",
                      fill=(255, 215, 120), font=ImageFont.load_default(size=17))
            draw.ellipse((x - 17, y - 17, x + 17, y + 17),
                         outline=(255, 40, 40), width=4)
            for _ in range(4):  # Two seconds per real capture, explicitly a time-lapse.
                encoder.stdin.write(frame.tobytes())
        encoder.stdin.close()
        errors = encoder.stderr.read().decode("utf-8", errors="replace")
        if encoder.wait() != 0:
            raise RuntimeError(f"ffmpeg failed: {errors}")
    finally:
        if encoder.poll() is None:
            encoder.kill()
            encoder.wait()
    print(f"annotated_dx12_timelapse={destination} ({destination.stat().st_size} bytes)",
          flush=True)


def main():
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("Cold War lock is not owned by this test")
    started_ns = time.time_ns()
    game = subprocess.Popen([str(GAME)], cwd=str(GAME.parent))
    print(f"private_desktop_game_pid={game.pid}", flush=True)
    try:
        deadline = time.monotonic() + 180
        while time.monotonic() < deadline:
            if game.poll() is not None:
                raise RuntimeError(f"Game exited during startup: {game.returncode}")
            try:
                if (LOG.stat().st_mtime_ns >= started_ns
                        and "DX12 ImGui ready" in LOG.read_text(encoding="utf-8", errors="replace")):
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError("DX12 capture hook was not ready")
        window = GameWindow(game.pid)
        time.sleep(170)  # Earlier captures show the error modal after startup.
        if game.poll() is not None:
            raise RuntimeError("Game exited before the click")
        rect = wt.RECT()
        if not user.GetClientRect(window.hwnd, ct.byref(rect)):
            raise ct.WinError(ct.get_last_error())
        x = round((rect.right - rect.left) * .26)
        y = round((rect.bottom - rect.top) * .60)
        detail = x | (y << 16)
        print(f"button_target_client={x},{y}", flush=True)
        if not screenshot(window, 1):
            raise RuntimeError("Before-click DX12 capture failed")
        window.post(0x200, 0, detail)  # WM_MOUSEMOVE
        time.sleep(.2)
        if not screenshot(window, 2):
            raise RuntimeError("Hover DX12 capture failed")
        window.post(0x201, 1, detail)  # WM_LBUTTONDOWN
        time.sleep(.2)
        if not screenshot(window, 3):
            raise RuntimeError("Button-down DX12 capture failed")
        window.post(0x202, 0, detail)  # WM_LBUTTONUP
        time.sleep(5)
        if not screenshot(window, 4):
            raise RuntimeError("After-click DX12 capture failed")
        make_video(game.pid, ["before Python input", "after posted WM_MOUSEMOVE",
                              "after posted WM_LBUTTONDOWN",
                              "5 seconds after posted WM_LBUTTONUP"], x, y)
        return 0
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
