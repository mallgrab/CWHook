"""Foreground-only multiplayer custom lobby probe; no match launched."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.extend(("--multiplayer", "--create"))
    raise SystemExit(main())
