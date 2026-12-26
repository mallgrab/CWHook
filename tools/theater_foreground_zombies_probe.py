"""Foreground-only Zombies menu probe; no private desktop."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.append("--zombies")
    raise SystemExit(main())
