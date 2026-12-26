"""Foreground-only Zombies recording/gameplay probe."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.extend(("--zombies", "--create", "--play"))
    raise SystemExit(main())
