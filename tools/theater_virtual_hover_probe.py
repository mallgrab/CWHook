"""Exercise Cold War's menus, local recorder and Theater on an inactive desktop."""
import ctypes as ct
from ctypes import wintypes as wt
from hashlib import file_digest
from pathlib import Path
import os
import re
import subprocess
import sys
import time

from PIL import Image, ImageChops, ImageStat
from theater_foreground_dismiss_probe import (
    GAME as INSTALLED_GAME, OUTPUT, capture, find_window, require_expected_modal, user,
)
from theater_foreground_input_diagnostic import report_counts
from theater_virtual_offscreen_probe import desktop_name, kernel, private_desktop

SIZE = (1858, 1057)
GAME = Path(os.environ.get("CWHOOK_OFFSCREEN_GAME_DIR", INSTALLED_GAME.parent)) / INSTALLED_GAME.name
LOG = GAME.parent / "log.txt"
BUTTON = (300, 611, 670, 652)
HEADER = (820, 300, 1030, 350)
TESTED_GAME_SHA256 = "1a49ae51a5155753e76c99c802a90811d3b95e984d543f43f27d1b3dc1b40275"
MIN_RECORDING_BYTES = 128

user.GetDpiForWindow.argtypes = [wt.HWND]
user.GetDpiForWindow.restype = wt.UINT
user.ScreenToClient.argtypes = [wt.HWND, ct.POINTER(wt.POINT)]


def input_desktop():
    handle = user.OpenInputDesktop(0, False, 1)
    if not handle:
        raise ct.WinError(ct.get_last_error())
    try:
        return desktop_name(handle)
    finally:
        user.CloseDesktop(handle)


def classify(path):
    with Image.open(path) as frame, \
            Image.open(OUTPUT / "cw_foreground_2148_1.png") as idle, \
            Image.open(OUTPUT / "cw_foreground_2148_2.png") as hot:
        def distance(reference, box):
            diff = ImageChops.difference(
                frame.convert("RGB").crop(box), reference.convert("RGB").crop(box))
            return sum(ImageStat.Stat(diff).mean) / 3

        if frame.size != SIZE:
            raise RuntimeError(f"Unexpected frame size: {frame.size}")
        header, idle_score, hot_score = (
            distance(idle, HEADER), distance(idle, BUTTON), distance(hot, BUTTON))
    state = "ambiguous"
    if header <= 15:
        if idle_score <= 15 and hot_score >= 60:
            state = "idle"
        elif hot_score <= 15 and idle_score >= 60:
            state = "highlighted"
    print(f"frame={path.name} state={state} header={header:.2f} "
          f"idle={idle_score:.2f} highlighted={hot_score:.2f}", flush=True)
    return state


def matches_menu(path, reference, regions):
    with Image.open(path) as frame, Image.open(OUTPUT / reference) as template:
        if frame.size != SIZE or template.size != SIZE:
            return False
        frame, template = frame.convert("RGB"), template.convert("RGB")
        for box, limit in regions:
            diff = ImageChops.difference(frame.crop(box), template.crop(box))
            if sum(ImageStat.Stat(diff).mean) / 3 > limit:
                return False
        return True


def theater_playhead(path):
    """Measure the yellow playhead on Cold War's rendered timeline at SIZE."""
    # Match the icons on their opaque buttons. The control labels sit over
    # the scene and vary substantially between dark Zombies and daylight MP.
    # Fast-forward changes its icon at the end of the demo and with speed.
    transport = (((795, 876, 820, 903), 16), ((844, 876, 868, 903), 16))
    if not matches_menu(path, "cw_foreground_18764_8.png", transport):
        raise RuntimeError(f"Theater transport not identified in {path.name}")
    with Image.open(path) as frame:
        # Restrict the search to the timeline track, excluding the time labels.
        track = frame.convert("RGB").crop((741, 805, 1119, 821))
        pixels = track.load()
        columns = []
        for x in range(track.width):
            yellow = 0
            for y in range(track.height):
                red, green, blue = pixels[x, y]
                yellow += red >= 170 and green >= 130 and blue < 85
            if yellow >= 6:
                columns.append(x)
    if not columns or columns[-1] - columns[0] > 4:
        raise RuntimeError(f"No single Theater playhead identified in {path.name}")
    return (columns[0] + columns[-1]) / (2 * (track.width - 1))


def playback_button_y(path, *, transport=False):
    # Inspect the Demos action or the permanent transport button. Sample the
    # solid left inset so the label, mouse and current play/pause icon can vary.
    x, start, end = (119, 905, 980) if transport else (1398, 765, 850)
    with Image.open(path) as frame:
        frame = frame.convert("RGB")
        if frame.size != SIZE or frame.getpixel((500, 10)) != (36, 37, 40):
            raise RuntimeError(f"Theater workspace not identified in {path.name}")
        rows = [y for y in range(start, end) if frame.getpixel((x, y)) == (42, 75, 120)]
        if not 27 <= len(rows) <= 35:
            raise RuntimeError(f"Playback action not identified in {path.name}: {rows}")
        return (rows[0] + rows[-1]) // 2


def run_child():
    if Path(r"E:\LOCK.md").read_text(encoding="utf-8").strip() != "COLDWAR":
        raise RuntimeError("Cold War lock not owned")
    user.SetProcessDPIAware()
    private = desktop_name(user.GetThreadDesktop(kernel.GetCurrentThreadId()))
    original = input_desktop()
    if private != os.environ["CWHOOK_TEST_DESKTOP"] or private == original:
        raise RuntimeError(f"Unexpected desktop: private={private}, input={original}")
    environment = dict(os.environ, CWHOOK_OFFSCREEN_INPUT_TEST="1")
    delta_test = environment.get("CWHOOK_OFFSCREEN_DELTAS") == "1"
    match_mode = environment.get("CWHOOK_OFFSCREEN_MATCH")
    if match_mode not in (None, "zm", "mp") or (match_mode and not delta_test):
        raise RuntimeError("The off-screen match probe requires delta input and mode zm or mp")
    replay_demo = environment.get("CWHOOK_OFFSCREEN_DEMO")
    if replay_demo:
        environment["CWHOOK_OFFSCREEN_NATIVE_PLAY"] = "1"
        if not match_mode or not re.fullmatch(r"[a-zA-Z0-9_.-]+\.demo", replay_demo):
            raise RuntimeError("Replay requires a local lobby mode and a simple .demo filename")
        replay_path = GAME.parent / "demos" / replay_demo
        replay_size = replay_path.stat().st_size
        if replay_size < MIN_RECORDING_BYTES:
            raise RuntimeError("Replay input is below the panel's recording size threshold")
    if delta_test:
        with GAME.open("rb") as binary:
            if file_digest(binary, "sha256").hexdigest() != TESTED_GAME_SHA256:
                raise RuntimeError("Game binary does not match the reviewed mouse input build")
        environment["CWHOOK_OFFSCREEN_TRACE"] = "1"
    previous_log = LOG.read_bytes() if LOG.exists() else None
    game = subprocess.Popen([str(GAME)], cwd=str(GAME.parent), env=environment)
    recording_path = None
    verify_recording_on_exit = False
    print(f"game_pid={game.pid} desktop={private} input={original}", flush=True)
    try:
        # Windows can recycle a PID from an earlier run. Preserve both the
        # PNG reference set and any BMPs already in the game's directory.
        output = OUTPUT
        if any(OUTPUT.glob(f"cw_foreground_{game.pid}_*.png")):
            output = OUTPUT / f"cw_run_{game.pid}_{time.time_ns()}"
            output.mkdir()
        deadline = time.monotonic() + 300
        while time.monotonic() < deadline:
            if game.poll() is not None:
                raise RuntimeError(f"Game exited during startup: {game.returncode}")
            if LOG.exists():
                # Windows can defer the last-write timestamp until close.
                log = LOG.read_bytes()
                if log != previous_log and b"DX12 ImGui ready" in log:
                    break
                if log != previous_log:
                    previous_log = None
            time.sleep(1)
        else:
            raise RuntimeError("DX12 overlay did not initialize")
        hwnd = find_window(game.pid)
        owner = wt.DWORD()
        tid = user.GetWindowThreadProcessId(hwnd, ct.byref(owner))

        def check_target():
            if game.poll() is not None or input_desktop() != original:
                raise RuntimeError("Game exited or the original input desktop changed")
            current_owner = wt.DWORD()
            current_tid = user.GetWindowThreadProcessId(hwnd, ct.byref(current_owner))
            if (not tid or current_tid != tid or current_owner.value != game.pid
                    or desktop_name(user.GetThreadDesktop(tid)) != private):
                raise RuntimeError("Game GUI thread no longer belongs to the private desktop")
            bounds = wt.RECT()
            if not user.GetClientRect(hwnd, ct.byref(bounds)) or (bounds.right, bounds.bottom) != SIZE:
                raise RuntimeError("Unexpected client size; recalibrate from a fresh capture")

        def post(message, wparam=0, lparam=0):
            check_target()
            if not user.PostMessageW(hwnd, message, wparam, lparam):
                raise ct.WinError(ct.get_last_error())

        def capture_frame(slot):
            check_target()
            source_slot = slot
            if (GAME.parent / f"cw_gpu_{game.pid}_{slot}.bmp").exists():
                source_slot = next((i for i in range(128, 0, -1)
                                    if not (GAME.parent / f"cw_gpu_{game.pid}_{i}.bmp").exists()), None)
                if not source_slot:
                    raise RuntimeError("No unused GPU capture slots for this PID")
            path = capture(hwnd, game.pid, slot, GAME.parent, output=output, source_slot=source_slot)
            check_target()
            return path

        retry_slots = iter(range(120, 129))

        def frame(slot):
            state = classify(capture_frame(slot))
            # The modal header can briefly fade out while the button stays
            # idle. Observe again without sending input or reusing a capture.
            if match_mode and 2 <= slot <= 4:
                for _ in range(3):
                    if state != "ambiguous":
                        break
                    time.sleep(.5)
                    state = classify(capture_frame(next(retry_slots)))
            return state

        def wait_menu(slot, reference, regions):
            # Match the actual menu as soon as the transition is over. Keep
            # every observation in its own slot for diagnosing a failed run.
            for attempt in range(5):
                time.sleep(2.4)
                path = capture_frame(slot if not attempt else 70 + 5 * (slot - 5) + attempt)
                if matches_menu(path, reference, regions):
                    return True
            return False

        def move(x, y, with_delta=False):
            point = wt.POINT(x, y)
            if not user.ClientToScreen(hwnd, ct.byref(point)):
                raise ct.WinError(ct.get_last_error())
            screen = (point.x, point.y)
            if not user.ScreenToClient(hwnd, ct.byref(point)) or (point.x, point.y) != (x, y):
                raise RuntimeError("Client/screen coordinates do not round-trip")
            # The custom path uses identical delivery for both test arms.
            post(0x8000 + 0x417 if delta_test else 0x0200, int(with_delta), (y << 16) | x)
            print(f"move_ns={time.monotonic_ns()} client={x},{y} screen={screen} "
                  f"with_delta={with_delta}", flush=True)

        def click(x, y):
            point = (y << 16) | x
            post(0x0201, 1, point)
            try:
                time.sleep(.15)
            finally:
                post(0x0202, 0, point)

        def tap(vk):
            detail = 1 | (user.MapVirtualKeyW(vk, 0) << 16)
            post(0x0100, vk, detail)  # WM_KEYDOWN
            post(0x0101, vk, detail | (3 << 30))

        def panel_click(x, y):
            post(0x0200, 0, (y << 16) | x)
            time.sleep(.2)
            click(x, y)
            # ImGui commits the command on a frame following WM_LBUTTONUP.
            time.sleep(.10)

        # Wait for the measured button, not a hard-coded startup duration.
        if match_mode:
            for slot in range(100, 120):
                time.sleep(10)
                try:
                    if frame(slot) == "idle":
                        break
                except RuntimeError:
                    check_target()
            else:
                raise RuntimeError("Local mode prompt never arrived")
        else:
            time.sleep(170)
        check_target()
        print(f"hwnd={hwnd:#x} gui_tid={tid} dpi={user.GetDpiForWindow(hwnd)} "
              f"client={SIZE}", flush=True)
        frame(1)
        require_expected_modal(game.pid, output)
        post(0x8000 + 0x413)  # Reproduce the earlier private-window focus control.
        time.sleep(.6)
        check_target()
        report_counts(hwnd)
        if frame(2) != "idle":
            raise RuntimeError("No-input control is not the idle modal")

        if delta_test:
            if "inactive-desktop mouse delta comparison enabled" not in LOG.read_text(
                    encoding="utf-8", errors="replace"):
                raise RuntimeError("Game did not enable the isolated delta comparison")
            paths = ((780, 634), (483, 634), (780, 634), (483, 634))
            baseline, stimulus = [], []
            motion = paths * 2 if not match_mode else paths[:2]
            for slot, (x, y) in enumerate(motion, start=3):
                with_delta = bool(match_mode) or slot >= 7
                move(x, y, with_delta)
                time.sleep(.6)
                post(0x8000 + 0x414)
                (stimulus if with_delta else baseline).append(frame(slot))
            print(f"delta_comparison baseline={baseline} stimulus={stimulus}", flush=True)
            applied = re.findall(r"\bapplied_delta=(\d+)", LOG.read_text(encoding="utf-8", errors="replace"))
            expected_deltas = 1 if match_mode else len(paths)
            if not applied or int(applied[-1]) != expected_deltas:
                print("delta_comparison inconclusive: not all test deltas reached the accumulator", flush=True)
                return 3
            expected_hover = ["idle", "highlighted"] if match_mode else ["idle", "highlighted"] * 2
            if (not match_mode and baseline != ["idle"] * 4) or stimulus != expected_hover:
                return 2
            click(483, 634)
            time.sleep(4)
            post(0x8000 + 0x414)
            selector_slot = 5 if match_mode else 11
            selector = capture_frame(selector_slot)
            options = (((1090, 722, 1295, 770), 25),)
            if not matches_menu(selector, "cw_foreground_10272_2.png", options):
                local = (((1467, 28, 1526, 49), 15), ((1290, 260, 1640, 395), 25))
                if not matches_menu(selector, "cw_foreground_2148_3.png", local):
                    print("LOCAL selector not identified after Dismiss click", flush=True)
                    return 3
                move(1480, 350, True)
                time.sleep(.6)
                click(1480, 350)
                if not wait_menu(selector_slot + 1, "cw_foreground_10272_2.png", options):
                    print("Cold War options not identified", flush=True)
                    return 3
            multiplayer = match_mode == "mp"
            move(1180, 687 if multiplayer else 744, True)
            time.sleep(.6)
            click(1180, 687 if multiplayer else 744)
            post(0x8000 + 0x414)
            regions = (((91, 30, 351, 78), 20), ((350, 84, 537, 114), 20))
            if multiplayer:
                regions = (((90, 30, 465, 80), 24), ((1240, 907, 1400, 952), 50))
            menu_ref = "cw_foreground_7224_4.png" if multiplayer else "cw_foreground_10272_4.png"
            if not wait_menu(selector_slot + 2, menu_ref, regions):
                print("Local FIND GAMES screen not identified", flush=True)
                return 3
            print("offscreen_find_games=True", flush=True)
            if not match_mode:
                return 0

            move(1330, 930, True)
            time.sleep(.6)
            click(1330, 930)
            lobby_ref = "cw_foreground_17604_5.png" if multiplayer else "cw_foreground_1780_5.png"
            if not wait_menu(8, lobby_ref, (((90, 210, 465, 280), 25),)):
                print("Custom lobby PLAY option not identified", flush=True)
                return 3
            if replay_demo:
                demo_files = [(file.stat(), file.name) for file in replay_path.parent.glob("*.demo")
                              if file.is_file()]
                entries = sorted(((-stat.st_mtime_ns, name.casefold()) for stat, name in demo_files
                                  if stat.st_size >= MIN_RECORDING_BYTES))
                row = next(idx for idx, (_, name) in enumerate(entries) if name == replay_demo.casefold())
                tap(0x2D)  # Insert: open the overlay
                time.sleep(.6)
                button_y = playback_button_y(capture_frame(9))
                # Exercise the search field on simple replays. The other
                # suites cover direct selection and scrolling large libraries.
                search = (environment.get("CWHOOK_OFFSCREEN_SUITE") == "replay"
                          and not replay_demo.startswith("-")
                          and sum(replay_demo.casefold() in name for _, name in entries) == 1)
                row_y = 176 + 31 * row
                if search:
                    panel_click(1500, 110)
                    for char in replay_demo:
                        post(0x0102, ord(char), 1)
                    time.sleep(.25)
                    row_y = 176
                    with Image.open(capture_frame(14)) as filtered:
                        second = filtered.crop((1400, 194, 1800, 220)).convert("L")
                        if second.getextrema()[1] > 100:
                            raise RuntimeError("Search did not narrow the list to a single recording")
                    print(f"recording_search={replay_demo}", flush=True)
                elif row >= 20:
                    # The sidebar scrolls five font heights per wheel notch.
                    remaining = len(entries) - row - 1
                    if remaining <= 10:
                        notches = (31 * len(entries) + 89) // 90
                        row_y = button_y - 46 - 31 * remaining
                    else:
                        notches = (31 * row - 320) // 90
                        row_y -= notches * 90
                    post(0x0200, 0, (500 << 16) | 1550)
                    time.sleep(.2)
                    while notches:
                        steps = min(250, notches)
                        post(0x020A, (-120 * steps & 0xFFFF) << 16)  # WM_MOUSEWHEEL
                        notches -= steps
                        time.sleep(.25)
                    capture_frame(14)
                print(f"recording_row={row + 1}/{len(entries)} selection_y={row_y}", flush=True)
                panel_click(1550, row_y)
                if row >= 20 and not search:
                    # Reopening refreshes the list. The chosen name must
                    # survive that refresh, not reset to an off-screen row.
                    tap(0x2D)
                    time.sleep(.4)
                    tap(0x2D)
                    time.sleep(.6)
                capture_frame(15)
                panel_click(1580, button_y)
                expected_load = f"[demo] loaded {replay_path} ({replay_size} bytes)".casefold()
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline:
                    check_target()
                    loaded = LOG.read_text(encoding="utf-8", errors="replace")
                    if any(line.casefold() == expected_load for line in loaded.splitlines()):
                        break
                    time.sleep(1)
                else:
                    raise RuntimeError("Native player did not load the requested demo")
                from theater_playback_test import test_playback
                return test_playback(environment.get("CWHOOK_OFFSCREEN_SUITE", "replay"), check_target,
                                     capture_frame, tap, panel_click, post, game.pid)

            one_shot = environment.get("CWHOOK_OFFSCREEN_SUITE") == "oneshot"
            if one_shot:
                tap(0x2D)
                time.sleep(.6)
                playback_button_y(capture_frame(52))
                panel_click(1795, 55)  # Record
                panel_click(1400, 139)
                panel_click(1520, 170)
                capture_frame(53)
                state = LOG.read_text(encoding="utf-8", errors="replace")
                if "[demo] auto-record disabled" not in state or "[demo] armed next match" not in state:
                    raise RuntimeError("One-shot arm failed")
                tap(0x2D)
                time.sleep(.6)
            bots = multiplayer and environment.get("CWHOOK_OFFSCREEN_SUITE") == "roster"
            if bots:
                move(210, 440, True)
                time.sleep(.5)
                click(210, 440)
                time.sleep(2)
                roster = "cw_foreground_9440_51.png"
                header = (((95, 31, 559, 75), 33),)
                if not matches_menu(capture_frame(51), roster, header):
                    raise RuntimeError("Bots and Players screen not identified")
                # Use Add Bot on the local lobby screen. Leave the game to
                # balance the teams, and confirm the screen after one click.
                for i in range(9):
                    move(210 + (i % 2) * 20, 269, True)
                    time.sleep(.4)
                    click(210 + (i % 2) * 20, 269)
                    time.sleep(.6)
                    if i in (0, 8) and not matches_menu(capture_frame(52 + i), roster, header):
                        raise RuntimeError("Unexpected menu after Add Bot")
                move(147, 1033, True)
                time.sleep(.6)
                click(147, 1033)
                time.sleep(1.5)
                move(210, 245, True)
                if not wait_menu(10, lobby_ref, (((90, 210, 465, 280), 25),)):
                    raise RuntimeError("Lobby did not return after adding bots")
            move(190, 245, True)
            time.sleep(.2)
            move(210, 245, True)
            time.sleep(.6)
            click(210, 245)
            post(0x8000 + 0x414)
            time.sleep(8)
            after_play = capture_frame(16)
            if matches_menu(after_play, lobby_ref, (((90, 210, 465, 280), 25),)):
                # Retry only on affirmative evidence that PLAY did not leave
                # this lobby. On a loading frame do not send another click.
                move(190, 245, True)
                time.sleep(.2)
                move(210, 245, True)
                time.sleep(.6)
                click(210, 245)
                post(0x8000 + 0x414)
            deadline = time.monotonic() + 75
            while time.monotonic() < deadline:
                check_target()
                opened = re.search(r"^\[demo\] recording .* -> (.+\.demo)$",
                                   LOG.read_text(encoding="utf-8", errors="replace"), re.MULTILINE)
                if opened:
                    path = Path(opened[1])
                    if path.parent != GAME.parent / "demos":
                        raise RuntimeError(f"Unexpected recording location: {path}")
                    recording_path = path
                    break
                time.sleep(1)
            else:
                raise RuntimeError("Recording did not open after starting the local match")
            if multiplayer:
                class_heading = (((80, 21, 513, 66), 24),)
                for slot in range(17, 23):
                    time.sleep(10)
                    initial = capture_frame(slot)
                    if matches_menu(initial, "cw_foreground_10448_6.png", class_heading):
                        break
                else:
                    print("MP class selection not identified", flush=True)
                    return 3
                move(210, 390, True)
                time.sleep(.6)
                click(210, 390)
                time.sleep(35)
                capture_frame(slot + 1)
                if bots:
                    for event_slot in range(30, 35):
                        time.sleep(8)
                        capture_frame(event_slot)
            else:
                time.sleep(45)
                class_heading = (((0, 23, 469, 69), 24),)
                rooftop_hud = (((300, 65, 454, 106), 24), ((65, 349, 273, 377), 26))
                selected_class = False
                for slot in range(9, 13):
                    if slot != 9:
                        time.sleep(12)
                    gameplay = capture_frame(slot)
                    if matches_menu(gameplay, "cw_foreground_18764_8.png", rooftop_hud):
                        if one_shot:
                            # Leave time after the insertion cinematic for
                            # exercising all four seeks and a live camera path.
                            time.sleep(35)
                            capture_frame(26)
                        break
                    if not selected_class and matches_menu(
                            gameplay, "cw_foreground_9536_13.png", class_heading):
                        move(180, 183, True)
                        time.sleep(.2)
                        move(210, 183, True)
                        time.sleep(.6)
                        click(210, 183)
                        selected_class = True
                else:
                    raise RuntimeError("The live Mauer der Toten rooftop HUD was not identified")
            # The save is checked after the game closes and flushes the file.
            verify_recording_on_exit = True
            return 0

        move(482, 633)
        time.sleep(.12)
        move(483, 634)
        time.sleep(.6)
        check_target()
        report_counts(hwnd)
        old_path = frame(3)

        crossing = []
        for slot, x in enumerate((780, 483, 780, 483), start=4):
            move(x, 634)
            time.sleep(.6)
            check_target()
            report_counts(hwnd)
            crossing.append(frame(slot))

        # A previous trace found that the queued screen position equalled the
        # posted client coordinates. Try points inside under each interpretation.
        center = wt.POINT(483, 634)
        if not user.ClientToScreen(hwnd, ct.byref(center)):
            raise ct.WinError(ct.get_last_error())
        offset_x, offset_y = center.x - 483, center.y - 634
        variants = [
            ("away", 780, 634),
            ("queue_inside", center.x, center.y),
            ("away", 780, 634),
            ("both_inside", 483 + offset_x // 2, 634 + offset_y // 2),
            ("away", 780, 634),
            ("queue_inside_again", center.x, center.y),
        ]
        queue_test = {}
        for slot, (label, x, y) in enumerate(variants, start=8):
            if not (0 <= x < SIZE[0] and 0 <= y < SIZE[1]):
                raise RuntimeError(f"Coordinate comparison {label} is outside the client")
            move(x, y)
            time.sleep(.6)
            check_target()
            report_counts(hwnd)
            state = frame(slot)
            print(f"coordinate_case={label} state={state}", flush=True)
            queue_test[slot] = state
        print(f"hover_result old={old_path} crossing={crossing} input={input_desktop()}", flush=True)
        crossed = crossing == ["idle", "highlighted", "idle", "highlighted"]
        queued = [queue_test[slot] for slot in (8, 9, 12, 13)] == [
            "idle", "highlighted", "idle", "highlighted"]
        return 0 if crossed or queued else 2
    finally:
        failed = sys.exc_info()[0] is not None
        if game.poll() is None:
            try:
                close_hwnd = find_window(game.pid)
                close_owner = wt.DWORD()
                close_tid = user.GetWindowThreadProcessId(close_hwnd, ct.byref(close_owner))
                if (close_owner.value == game.pid
                        and desktop_name(user.GetThreadDesktop(close_tid)) == private):
                    user.PostMessageW(close_hwnd, 0x10, 0, 0)  # WM_CLOSE
                game.wait(timeout=20)
            except (OSError, RuntimeError, subprocess.TimeoutExpired):
                game.terminate()
                game.wait(timeout=20)
        final_desktop = input_desktop()
        print(f"game_exited={game.poll() is not None} code={game.returncode:#x} input={final_desktop}", flush=True)
        saved_size = 0
        if recording_path and recording_path.exists():
            saved_size = recording_path.stat().st_size
            print(f"recorded_demo={recording_path} bytes={saved_size}", flush=True)
        if verify_recording_on_exit:
            log = LOG.read_text(encoding="utf-8", errors="replace")
            save_message = f"[demo] saved {recording_path} ({saved_size} bytes)"
            if saved_size < MIN_RECORDING_BYTES or save_message not in log.splitlines():
                raise RuntimeError("The recorder did not report a completed save of the captured match")
            if one_shot and log.count("[demo] one-shot arm consumed") != 1:
                raise RuntimeError("One-shot arm was not consumed once by the local recording")
        if not failed and (game.returncode or final_desktop != original):
            raise RuntimeError(f"Unclean game exit ({game.returncode:#x}) or input desktop changed")


if __name__ == "__main__":
    current = desktop_name(user.GetThreadDesktop(kernel.GetCurrentThreadId()))
    if current.startswith("CSRM-Test-") and current != input_desktop():
        os.environ["CWHOOK_TEST_DESKTOP"] = current
        raise SystemExit(run_child())
    if sys.argv[1:] == ["--child"]:
        raise SystemExit(run_child())
    os.environ["CWHOOK_TEST_DESKTOP"] = f"CSRM-Test-{os.getpid()}"
    raise SystemExit(private_desktop(Path(__file__), ["--child"]))
