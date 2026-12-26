"""Foreground-only hosted multiplayer match and recording probe."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.extend(("--multiplayer", "--create", "--play"))
    raise SystemExit(main())
