"""Temporarily active private input desktop: modal -> Cold War -> Zombies."""
import sys

from theater_virtual_input_probe import main

if __name__ == "__main__":
    sys.argv.append("--navigate")
    raise SystemExit(main())
