"""Foreground-only multiplayer spawn probe, with guarded class selection."""
import sys

from theater_foreground_menu_probe import main

if __name__ == "__main__":
    sys.argv.extend(("--multiplayer", "--create", "--play", "--spawn"))
    raise SystemExit(main())
