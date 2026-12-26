"""Foreground-only multiplayer menu probe; no match launched."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.append("--multiplayer")
    raise SystemExit(main())
