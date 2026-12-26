"""Foreground-only live Zombies recording-gate snapshot and clean save."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.extend(("--zombies", "--create", "--play", "--gate-snapshot"))
    raise SystemExit(main())
