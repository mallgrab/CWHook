"""Foreground-only: reach Zombies custom-match lobby and capture it."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.extend(("--zombies", "--create"))
    raise SystemExit(main())
