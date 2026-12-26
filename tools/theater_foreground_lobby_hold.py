"""Foreground-only Zombies lobby, held for bounded PID-checked actions."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.extend(("--zombies", "--create", "--hold"))
    raise SystemExit(main())
