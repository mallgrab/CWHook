"""Use the inactive-desktop probe's game-thread WndProc delivery path."""
import sys

from theater_virtual_offscreen_probe import private_desktop
from pathlib import Path

if __name__ == "__main__":
    raise SystemExit(private_desktop(
        Path(__file__).with_name("theater_virtual_offscreen_probe.py"),
        ["--child", "--direct-wndproc", "--activate"]))
