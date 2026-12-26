"""Runs inside the inactive desktop harness, after exact-file load."""
import math
import os
import re
import time

from PIL import Image, ImageChops, ImageStat
from theater_virtual_hover_probe import GAME, LOG, theater_playhead, playback_button_y


# Workspace at the harness's verified 1858x1057 client size.
DEMOS, CAMERA, VISUALS = 1436, 1556, 1675
FULL, HIDDEN, KILLFEED, POINTS = 1443, 1558, 1673, 1788
RESTART, BACK, PLAY, FORWARD = 30, 79, 134, 188
TRACK_LEFT, TRACK_RIGHT = 297, 1647
PREVIEW = (0, 104, 1373, 885)


def editor_position(path):
    with Image.open(path) as frame:
        pixels = frame.convert("RGB")
        needle = [x for x in range(TRACK_LEFT - 2, TRACK_RIGHT + 2)
                  if pixels.getpixel((x, 930)) == (79, 144, 255)]
    if not 3 <= len(needle) <= 5:
        raise RuntimeError(f"No unique editor playhead in {path.name}")
    return ((needle[0] + needle[-1] + 1) / 2 - TRACK_LEFT) / (TRACK_RIGHT - TRACK_LEFT)


def verify_preview(workspace, fullscreen, box=PREVIEW, *, native_controls=True):
    """The preview should match the same paused scene minus the duplicate controls."""
    with Image.open(workspace) as source:
        view = source.convert("RGB").crop(box)
    expected = fullscreen.resize(view.size, Image.Resampling.BILINEAR)
    difference = ImageChops.difference(view, expected)
    if native_controls:
        def scaled(rect):
            return tuple(round(v * new / old) for v, new, old in zip(rect, view.size * 2, fullscreen.size * 2))
        buttons = difference.crop(scaled((700, 790, 1158, 920)))
        if sum(ImageStat.Stat(buttons).mean) / 3 < 6:
            raise RuntimeError("The native transport is still covering the preview")
        # The native transport, player selector and key hints are all here.
        difference.paste((0, 0, 0), scaled((650, 645, 1208, 991)))
    error = sum(ImageStat.Stat(difference).mean) / 3
    print(f"preview={box} mean RGB error={error:.2f}", flush=True)
    if error > 6 or max(ImageStat.Stat(view).stddev) < 10:
        raise RuntimeError("The live preview does not match the full game frame")


def test_playback(suite, check, capture, tap, click, post, pid):
    def log():
        return LOG.read_text(encoding="utf-8", errors="replace")

    def wait_for(pattern, timeout=8, start=0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            check()
            found = re.search(pattern, log()[start:])
            if found:
                print(found[0], flush=True)
                return found
            time.sleep(.08)
        raise RuntimeError(f"No {pattern!r} in {timeout}s: {log()[-700:]}")

    def clock(*, last_capture=False):
        events = log()
        if last_capture:
            # The physical BMP slot may differ from the logical test slot
            # when a recycled process ID has captures from an earlier run.
            events, marker, _ = events.rpartition(f"GPU capture saved: <game>\\cw_gpu_{pid}_")
            if not marker:
                raise RuntimeError("Missing timestamp for the GPU capture")
        times = re.findall(r"\[theater\] time=(\d+) duration=(\d+)", events)
        return tuple(map(int, times[-1]))

    def reach(ms):
        # A previous pass through this time (before a rewind) does not count.
        elapsed, duration = clock()
        if duration <= ms:
            raise RuntimeError(f"Recording too short for the requested check at {ms} ms")
        deadline = time.monotonic() + (ms - elapsed) * .001 + 12
        while elapsed < ms:
            check()
            if time.monotonic() > deadline:
                raise RuntimeError(f"Clock stalled at {elapsed} ms before reaching {ms} ms")
            time.sleep(.1)
            elapsed, _ = clock()

    def measure(slot):
        pos = theater_playhead(capture(slot))
        value, duration = clock(last_capture=True)
        print(f"slot={slot} timeline={pos:.4f} clock={value}/{duration}", flush=True)
        if abs(pos * duration - value) > 1600:
            raise RuntimeError("Rendered playhead disagrees with the demo clock")
        return pos * duration

    def panel():
        start = len(log())
        tap(0x2D)
        time.sleep(.08)
        if "panel opened" in log()[start:]:
            post(0x0200, 0, (25 << 16) | 1550)
        time.sleep(.35)

    def pause(paused, *, close=True):
        start = len(log())
        click(PLAY, button_y)
        wait_for(r"\[theater\] time=\d+ .*paused=" + str(int(paused)) + r".*", 6, start)
        if close:
            panel()

    def drag(x, y, dx):
        point = (y << 16) | x
        post(0x0200, 0, point)
        time.sleep(.2)
        post(0x0201, 1, point)
        try:
            time.sleep(.15)
            post(0x0200, 1, point + dx)
            time.sleep(.2)
        finally:
            post(0x0202, 0, point + dx)
        time.sleep(.12)

    def check_spinner(frames):
        # Both first-person reference scenes have smooth sky at the left
        # edge. Loading dots continue animating here even when paused.
        for frame in frames:
            crop = frame.crop((0, 54, 12, 65)).convert("L")
            px = crop.load()
            peak = max(abs(px[x, y] - (px[x, y - 3] + px[x, y + 3]) / 2)
                       for x in range(12) for y in range(3, 8))
            if peak > 25:
                raise RuntimeError(f"Possible loading dots on the left edge: peak={peak}")

    zm = os.environ["CWHOOK_OFFSCREEN_MATCH"] == "zm"
    first_tick = int(wait_for(r"\[theater\] time=(\d+) duration=\d+.*", 110)[1])
    # Mauer starts midway through a scripted insertion.
    reach(26000 if zm else 3000)
    first = measure(10)
    time.sleep(2)
    if measure(11) < first + 900:
        raise RuntimeError("Playback did not advance")
    panel()
    workspace = capture(17)
    button_y = playback_button_y(workspace, transport=True)
    elapsed, duration = clock(last_capture=True)
    initial_ms = editor_position(workspace) * duration
    if abs(initial_ms - elapsed) > 1000:
        raise RuntimeError("The editor needle disagrees with the recording clock")
    print(f"transport row={button_y}", flush=True)
    if suite == "replay" and duration - initial_ms > 2500:
        time.sleep(1.5)
        later = capture(18)
        now = editor_position(later) * duration
        if now < initial_ms + 900 or abs(now - clock(last_capture=True)[0]) > 1000:
            raise RuntimeError("The editor playhead did not advance with the demo")
        # Exclude the FPS counter and UI. A changing clock alone doesn't
        # prove that the image shown by the editor is live.
        with Image.open(workspace) as a, Image.open(later) as b:
            region = (130, 180, 1250, 815)
            diff = ImageChops.difference(a.crop(region).convert("L"), b.crop(region).convert("L"))
            changed = sum(diff.histogram()[12:])
        print(f"live preview: {initial_ms:.0f} -> {now:.0f} ms, changed pixels={changed}", flush=True)
        if changed < 100:
            raise RuntimeError("No motion detected inside the game preview")

    def jump(x, slot, *, absolute=None):
        start = len(log())
        if x == "space":
            tap(0x20)
        elif absolute is None:
            click(x, button_y)
        elif x == "click":
            click(TRACK_LEFT + round((TRACK_RIGHT - TRACK_LEFT) * absolute / duration), button_y)
        elif x == "scrub":
            drag(TRACK_LEFT + 25, button_y, round((TRACK_RIGHT - TRACK_LEFT) * absolute / duration) - 25)
        else:
            click(1710, 1024)
            for char in str(absolute):
                post(0x0102, ord(char), 1)
            time.sleep(.25)
            click(1803, 1024)
        req = wait_for(r"seek from=(\d+) target=(\d+) jumps=(\d+)", 3, start)
        if absolute is None:
            panel()
        landed = wait_for(r"landed target=(\d+) actual=(\d+) jumps=(\d+) paused=(\d)", 25, start)
        target = int(req[2])
        # Native playback consumes the opening snapshot history before its
        # first rendered tick. Compare restart against a fresh file load.
        actual = int(landed[2])
        if not target:
            if not re.search(r"jump frame=\d+ t=0\b", log()[start:]) or actual > first_tick + 100:
                raise RuntimeError("Did not return to the opening snapshot")
        elif abs(actual - target) > 350:
            raise RuntimeError("Missed seek target")
        if target != int(landed[1]):
            raise RuntimeError("Wrong seek completed")
        if absolute is not None:
            tolerance = 0 if x == "milliseconds" else duration / (TRACK_RIGHT - TRACK_LEFT)
            if abs(target - absolute) > tolerance:
                raise RuntimeError(f"Incorrect {x} target: {target} instead of {absolute}")
            if landed[4] != "1":
                raise RuntimeError(f"Playback did not pause after {x}")
            still = 76 if x == "scrub" else 78
            a = editor_position(capture(still))
            time.sleep(1)
            b = editor_position(capture(still + 1))
            if a != b or abs(a * duration - actual) > duration / (TRACK_RIGHT - TRACK_LEFT):
                raise RuntimeError("The editor needle did not stop at the seek target")
            panel()
        else:
            expected = 0 if x in (RESTART, "space") else int(req[1]) + (5000 if x == FORWARD else -5000)
            if abs(target - expected) > 250:
                raise RuntimeError("Wrong restart / five second button target")
        pos = measure(slot)
        if absolute is not None:
            start = len(log())
            tap(0x20)
            wait_for(r"\[theater\] time=\d+ .*paused=0 .*", 6, start)
        time.sleep(1.2)
        resumed = measure(slot + 1)
        if abs(pos - actual) > 1500 or resumed < pos + 700:
            raise RuntimeError(f"Seek to {target} did not land and advance: {pos}, {resumed}")
        panel()

    def select_keyframe(x, y, ms, point_id, slot):
        start = len(log())
        click(x, y)
        post(0x0200, 0, (25 << 16) | 1550)
        landed = wait_for(rf"landed target={ms} actual=(\d+) jumps=\d+ paused=1 point={point_id}\b", 25, start)
        time.sleep(.25)
        edited = capture(slot)
        if abs(int(landed[1]) - ms) > 100 or abs(editor_position(edited) * duration - ms) > 120:
            raise RuntimeError("Selecting a keyframe did not seek to its timestamp")
        return edited

    if suite == "shortcuts":
        def hotkey(key, expected):
            start = len(log())
            tap(key)
            wait_for(expected, 5, start)
            return start

        def wheel(key, ticks):
            alt = key == 0x12
            post(0x104 if alt else 0x100, key, 1)
            post(0x20A, ((120 * ticks & 0xFFFF) << 16) | (0 if alt else 4))
            post(0x105 if alt else 0x101, key, (3 << 30) | 1)
            time.sleep(.3)

        def hold(key, seconds=.22):
            vk = ord(key)
            detail = ({"W": 0x11, "A": 0x1E, "S": 0x1F, "D": 0x20}[key] << 16) | 1
            post(0x100, vk, detail)
            try:
                time.sleep(seconds)
            finally:
                post(0x101, vk, detail | (3 << 30))
            time.sleep(.15)

        def place(*, held=False, capture_only=False):
            start = len(log())
            if capture_only:
                click(1499, 139)
            elif held:
                # Typematic WM_KEYDOWNs must not add points on successive frames.
                detail = (0x12 << 16) | 1
                post(0x100, ord("E"), detail)
                try:
                    for _ in range(3):
                        time.sleep(.1)
                        post(0x100, ord("E"), detail | (1 << 30))
                finally:
                    post(0x101, ord("E"), detail | (3 << 30))
                time.sleep(.2)
                if log()[start:].count("captured Theater free-camera pose") != 1:
                    raise RuntimeError("Held E did not capture exactly once")
            else:
                tap(ord("E"))
            match = wait_for(r"captured Theater free-camera pose: position=\((.*?)\) angles=\((.*?)\) fov=(\S+) time=(\S+)", 5, start)
            return [float(match[4]), *map(float, match[1].split(",")), *map(float, match[2].split(",")), float(match[3])]

        def check_cursor(x, y, *, editor=False, looking=False):
            # Ask after several rendered frames so a warp back to center fails.
            time.sleep(.2)
            start = len(log())
            post(0x8000 + 0x414)
            mode = "editor freecam" if editor else "freecam"
            reported = wait_for(rf"\[demo-ui\] {mode} cursor=(-?\d+),(-?\d+) looking=(\d)", 3, start)
            if tuple(map(int, reported.groups())) != (x, y, int(looking)):
                raise RuntimeError(f"Expected {mode} cursor at {x},{y} looking={looking}, got {reported[0]}")

        def check_arrow(frame, x, y, *, visible):
            # Inspect the rendered ImGui pointer, independent of the look flag.
            with Image.open(frame) as shot:
                bins = shot.crop((x, y, x + 14, y + 21)).convert("L").histogram()
            print(f"{frame.name}: cursor black={bins[0]} white={bins[255]}", flush=True)
            if (bins[0] >= 40 and bins[255] >= 65) != visible:
                raise RuntimeError(f"Unexpected rendered cursor at {x},{y}: expected visible={visible}")

        def relative(dx, dy):
            post(0x8000 + 0x417, 2, ((dy & 0xFFFF) << 16) | (dx & 0xFFFF))
            time.sleep(.09)

        def look(dy, steps):
            # Keep sending relative motion even after the pointer hits an edge.
            for _ in range(steps):
                relative(30, dy)
            time.sleep(.3)

        def difference(a, b):
            area = (180, 95, 1678, 962)
            return sum(ImageStat.Stat(ImageChops.difference(a.crop(area), b.crop(area))).mean) / 3

        def editor_flight(original):
            # The restored first pose looks along +X and has 180 degrees
            # of roll, so the camera's right axis is +Y.
            previous = original
            before = capture(82)
            for key, axis, sign in (("W", 1, 1), ("S", 1, -1), ("A", 2, -1), ("D", 2, 1)):
                hold(key)
                current = place(capture_only=True)
                distance = math.dist(current[1:4], previous[1:4])
                along = sign * (current[axis] - previous[axis])
                print(f"Editor {key}: {distance:.2f} units, {along:.2f} along expected axis", flush=True)
                if (not 20 < distance < 100 or along < .99 * distance
                        or math.dist(current[4:], original[4:]) > .05 or current[0] != original[0]):
                    raise RuntimeError(f"Editor {key} did not fly correctly while paused: {current}")
                if key == "W":
                    forward = capture(83)
                previous = current

            # Neither ordinary nor raw motion across the preview should
            # turn the camera before a right-button press.
            start = len(log())
            post(0x0200, 0, (400 << 16) | 500)
            check_cursor(500, 400, editor=True)
            relative(35, 40)
            relative(-35, -40)
            check_cursor(500, 400, editor=True)
            if "[theater] free time=" in log()[start:]:
                raise RuntimeError("Idle editor pointer moved the camera")
            upright = capture(84)
            check_arrow(upright, 500, 400, visible=True)
            post(0x0204, 2, (400 << 16) | 500)
            try:
                check_cursor(500, 400, editor=True, looking=True)
                check_arrow(capture(86), 500, 400, visible=False)
                post(0x0200, 2, (500 << 16) | 650)
                check_cursor(650, 500, editor=True, looking=True)
                relative(80, 60)
                check_cursor(730, 560, editor=True, looking=True)
                turned = capture(85)
                check_arrow(turned, 730, 560, visible=False)
            finally:
                post(0x0205, 0, (560 << 16) | 730)
            check_cursor(730, 560, editor=True)
            check_arrow(capture(87), 730, 560, visible=True)
            relative(-200, -100)
            sensitivity = .0967 * original[7] / 105.6
            view = place(capture_only=True)
            if math.dist(view[4:6], (160 * sensitivity, -230 * sensitivity)) > .1:
                raise RuntimeError(f"Wrong preview mouse-look: {view}")
            for name, a, b in (("W", before, forward), ("mouse", upright, turned)):
                with Image.open(a) as old, Image.open(b) as new:
                    scene = (100, 160, 1280, 830)
                    diff = ImageChops.difference(old.crop(scene), new.crop(scene)).convert("L")
                    changed = sum(diff.histogram()[12:])
                    print(f"Paused editor {name}: {changed} changed preview pixels", flush=True)
                    if changed < 3000:
                        raise RuntimeError(f"Editor {name} did not change the rendered scene")

            # Continue a right-drag across the inspector and past the
            # game edge. After release, ordinary UI movement must be inert.
            post(0x0200, 0, (560 << 16) | 730)
            time.sleep(.2)
            post(0x0204, 2, (560 << 16) | 730)
            try:
                relative(1230, -100)
                relative(100, 0)
                check_cursor(1857, 460, editor=True, looking=True)
            finally:
                post(0x0205, 0, (460 << 16) | 1857)
            relative(-220, -160)
            drag(1371, 420, -171)
            post(0x0200, 0, (450 << 16) | 1250)
            time.sleep(.2)
            relative(50, 30)  # Inspector after resizing the preview.
            drag(1197, 420, 177)
            final = place(capture_only=True)
            if (math.dist(final[4:6], (60 * sensitivity, -1560 * sensitivity)) > .1
                    or math.dist(final[1:4], previous[1:4]) > .05 or final[0] != original[0]):
                raise RuntimeError(f"Editor drag, clipping or UI motion leaked into the shot: {final}")

        click(1490, 110)  # Demos search must own keystrokes while active.
        start = len(log())
        for key in "Q E":
            tap(ord(key))
            post(0x102, ord(key), 1)
        time.sleep(.35)
        if "queued console event" in log()[start:]:
            raise RuntimeError("A shortcut fired while typing")
        click(VISUALS, 55)
        click(HIDDEN, 141)
        hotkey(ord("Q"), "camera=1/0")
        panel()
        post(0x0200, 0, (425 << 16) | 1550)
        start = hotkey(ord("Q"), "camera=2/0")
        wait_for("freecam mouse locked", 5, start)
        hotkey(0x20, "paused=1")
        check_cursor(1550, 425)
        upright = capture(24)
        wheel(0x12, 90)
        rolled = capture(25)
        with Image.open(upright) as a, Image.open(rolled) as b:
            straight = difference(a, b)
            rotated = difference(a.transpose(Image.Transpose.ROTATE_180), b)
            print(f"Alt+wheel rotation: straight={straight:.2f} rotated={rotated:.2f}", flush=True)
            if rotated >= straight * .8:
                raise RuntimeError("Alt+wheel did not roll the rendered frame")
        wheel(0x10, 12)  # Up zooms in.
        first = place()
        first_image = capture(26)
        if abs(first[6] - 180) > .01 or abs(first[7] - 81.6) > .2:
            raise RuntimeError(f"Incorrect roll or FOV in captured point: {first}")
        with Image.open(rolled) as wide, Image.open(first_image) as narrow:
            scale = math.tan(math.radians(first[7] / 2)) / math.tan(math.radians((first[7] + 24) / 2))
            w, h = wide.size
            box = (w * (1-scale)/2, h * (1-scale)/2, w * (1+scale)/2, h * (1+scale)/2)
            zoom = wide.resize(wide.size, Image.Resampling.BILINEAR, box=box)
            raw, corrected = difference(wide, narrow), difference(zoom, narrow)
            print(f"Shift+wheel FOV: unscaled={raw:.2f} zoomed={corrected:.2f}", flush=True)
            if corrected >= raw * .8:
                raise RuntimeError("Shift+wheel did not change the rendered zoom")
        hotkey(0x20, "paused=0")
        time.sleep(1.5)
        hotkey(0x20, "paused=1")
        start = len(log())
        post(0x0200, 0, (525 << 16) | 1450)
        check_cursor(1450, 525)
        relative(100, -100)
        check_cursor(1550, 425)
        if "[theater] free time=" in log()[start:]:
            raise RuntimeError("Idle full-screen pointer moved the camera")
        # A held legacy move turns once. Relative motion then continues
        # past the clipped edges until the button comes up.
        post(0x0204, 2, (425 << 16) | 1550)
        try:
            post(0x0200, 2, (525 << 16) | 1450)
            check_cursor(1450, 525, looking=True)
            post(0x0200, 2, (425 << 16) | 1550)
            check_cursor(1550, 425, looking=True)
            moves = [tuple(map(float, pair)) for pair in re.findall(
                r"\[theater\] free time=\d+ pos=\S+ angles=([^,]+),([^,]+),", log()[start:])]
            if (len(moves) != 2 or min(moves[0]) < 5
                    or math.dist(moves[-1], first[4:6]) > .05):
                raise RuntimeError(f"Off-center mouse drift or missing cursor movement: {moves}")
            look(300, 5)
            check_cursor(1700, 1056, looking=True)
            capture(27)
            look(-300, 10)
            check_cursor(1857, 0, looking=True)
            capture(28)
        finally:
            post(0x0205, 0, 1857)
        relative(120, -100)  # Motion at a clipped corner after release.
        check_cursor(1857, 0)
        # Fly past vertical while paused. Recalling the first keyframe
        # must subsequently undo this translation as well as the rotation.
        hold("W", .3)
        angles = [float(p) for p in re.findall(r"\[theater\] free time=\d+ pos=\S+ angles=([^,]+),", log())]
        print(f"Pitch range {min(angles):.3f} to {max(angles):.3f}", flush=True)
        if not (-200 < min(angles) < -100 and 100 < max(angles) < 200):
            raise RuntimeError("Free-camera pitch stopped at a pole or drifted")
        start = hotkey(0x2D, "panel opened")
        check_cursor(1857, 0, editor=True)
        if "freecam mouse released" in log()[start:]:
            raise RuntimeError("Opening the editor released freecam confinement")
        click(CAMERA, 55)
        wheel(0x12, -30)
        wheel(0x10, -5)  # Down zooms out.
        second = place()
        if (second[0] <= first[0] or second[4] > -100 or abs(second[5] - first[5] + 33.62) > .2
                or abs(second[6] - 120) > .01 or abs(second[7] - 91.6) > .2):
            raise RuntimeError(f"Incorrect second point {second}")
        pitch, yaw = map(math.radians, second[4:6])
        axis = math.cos(pitch) * math.cos(yaw), math.cos(pitch) * math.sin(yaw), -math.sin(pitch)
        delta = [b - a for a, b in zip(first[1:4], second[1:4])]
        distance = math.hypot(*delta)
        along = sum(step * v for step, v in zip(delta, axis))
        print(f"Paused flight: {distance:.2f} units, {along:.2f} along the lens", flush=True)
        if not 35 < distance < 125 or along < .99 * distance:
            raise RuntimeError("W did not follow the free camera past vertical")
        click(1682, 170)
        name = f"hotkeys_{pid}_{int(time.time())}we"
        path = GAME.parent / "demos" / (name + ".cwcam")
        if path.exists():
            raise RuntimeError("Refusing to overwrite an existing camera path")
        for char in name[:-2]:
            post(0x102, ord(char), 1)
        start = len(log())
        hold("W")
        tap(ord("E"))
        time.sleep(.3)
        if "captured Theater free-camera pose" in log()[start:]:
            raise RuntimeError("E captured a pose while typing a path name")
        click(1499, 201)
        saved = path.read_text(encoding="ascii").splitlines()[1:]
        for row, point in zip(saved, (first, second), strict=True):
            if any(abs(float(v) - ref) > .002 for v, ref in zip(row.split(), [*point, 3], strict=True)):
                raise RuntimeError("E did not save the full pose with default Catmull-Rom")
        if math.dist(place(capture_only=True), second) > .05:
            raise RuntimeError("Typing a path name moved the camera")
        hotkey(ord("Q"), "camera=0/0")
        ms = round(first[0] * 1000)
        marker = TRACK_LEFT + round((TRACK_RIGHT - TRACK_LEFT) * ms / duration)
        select_keyframe(marker, 1024, ms, 1, 29)
        panel()
        check_cursor(1550, 25)
        with Image.open(first_image) as before, Image.open(capture(30)) as after:
            error = difference(before, after)
            print(f"Restored camera mean error={error:.2f}", flush=True)
            if error > 10:
                raise RuntimeError("Keyframe did not restore the rendered camera")
        panel()
        editor_flight(place(capture_only=True))
        select_keyframe(1500, 292, round(second[0] * 1000), 2, 31)
        restored = place()
        if any(abs(a - b) > .05 for a, b in zip(restored[1:], second[1:], strict=True)):
            raise RuntimeError(f"List selection did not restore pose: {restored} vs {second}")
        hotkey(0x20, "paused=0")
        # Confinement now stays active with the editor open.
        post(0x0200, 0, (200 << 16) | (-40 & 0xFFFF))
        check_cursor(0, 200, editor=True)
        panel()
        check_cursor(0, 200)
        moving = place(held=True)
        if not restored[0] < moving[0] <= clock()[0] * .001 + .5:
            raise RuntimeError("Live E did not capture the advancing clock")
        if any(abs(a - b) > .05 for a, b in zip(moving[1:], second[1:])):
            raise RuntimeError("Camera drifted after keyframe selection")
        post(0x0204, 2, 200 << 16)
        check_cursor(0, 200, looking=True)
        start = len(log())
        post(0x0008)  # WM_KILLFOCUS on the private window only
        wait_for("freecam mouse released", 5, start)
        tap(ord("Q"))
        time.sleep(.25)
        if re.search("freecam mouse locked|queued console event for demo_switchcamera", log()[start:]):
            raise RuntimeError("Free camera took input without focus")
        post(0x0200, 0, (86 << 16) | 91)
        post(0x0007)  # WM_SETFOCUS
        wait_for("freecam mouse locked", 5, start)
        check_cursor(91, 86)
        start = hotkey(ord("Q"), "camera=0/0")
        wait_for("freecam mouse released", 5, start)
        return 0

    if suite == "finish":
        # A local recording can finish while the player is downed. Keep a
        # paired capture of late interaction prompts before running to EOF.
        _, duration = clock()
        reach(duration - 3500)
        pause(True)
        frozen = clock()
        frames = [capture(56)]
        panel()
        click(VISUALS, 55)
        for mode_x, slot in ((HIDDEN, 57), (KILLFEED, 67), (POINTS, 68)):
            click(mode_x, 141)
            panel()
            frames.append(capture(slot))
            if clock() != frozen:
                raise RuntimeError("Late HUD comparison did not remain paused")
            panel()
        if zm:
            # Compare the same tick: wet pavement behind the white prompt
            # also reflects light. Isolate the red meter and Bleeding Out
            # from that reflection using red minus green.
            def revive_regions(path):
                def red(crop):
                    return ImageChops.subtract(crop.getchannel("R"), crop.getchannel("G"))

                with Image.open(path) as frame:
                    return (frame.crop((831, 542, 1027, 569)).convert("L"),
                            red(frame.crop((687, 595, 1172, 617))),
                            red(frame.crop((869, 704, 989, 723))))

            full, *filtered = map(revive_regions, frames)
            for mode, regions in zip(("hidden", "feed", "points"), filtered, strict=True):
                removed = [sum(ImageChops.subtract(a, b).histogram()[70:])
                           for a, b in zip(full, regions, strict=True)]
                print(f"Revive prompt/bar/label pixels removed in {mode}: {removed}", flush=True)
                if removed[0] < 400 or removed[1] < 1000 or removed[2] < 150:
                    raise RuntimeError(f"Revive overlay was not suppressed in {mode}; use footage ending downed")
        click(FULL, 141)
        click(DEMOS, 55)
        pause(False)
        start = len(log())
        try:
            wait_for(r"\[theater\] time=\d+ .*done=1 .*", 12, start)
        finally:
            capture(58)
        if clock() != (duration, duration):
            raise RuntimeError("Completed demo did not report its full duration")
        panel()
        playback_button_y(capture(59), transport=True)
        jump("space", 18)
        pause(True, close=False)
        jump("click", 80, absolute=round(duration * .5))
    if suite in ("transport", "timeline", "all"):
        jump(RESTART, 18)
        # A request from a paused frame must release pause and advance too.
        pause(True, close=False)
        jump(FORWARD, 20)
        jump(BACK, 22)
        jump("scrub", 60, absolute=round(duration * .44))
        jump("milliseconds", 12, absolute=round(duration * .5))
    if suite == "killfeed":
        click(VISUALS, 55)
        start = len(log())
        click(KILLFEED, 141)
        panel()
        wait_for(r"\[theater\] hud=2 masked=\d+ feed=1 points=0", 5, start)
        deadline = time.monotonic() + clock()[1] / 1000
        checkpoints = iter(range(24, 65, 5))
        checkpoint = next(checkpoints)
        while time.monotonic() < deadline:
            check()
            event = re.search(r"\[theater\] feed labels=[1-9]\d* time=\d+", log()[start:])
            if event:
                print(event[0], flush=True)
                break
            elapsed, duration = clock()
            if elapsed >= duration:
                raise RuntimeError("No visible killfeed event before end of recording")
            if elapsed >= checkpoint * 1000:
                capture(30 + (checkpoint - 24) // 5)
                checkpoint = next(checkpoints, math.inf)
            time.sleep(.08)
        else:
            raise RuntimeError("No visible killfeed event within the playback window")
        panel()
        pause(True)
        frozen = clock()
        images = []
        for slot, x in [(52, None), (53, POINTS), (54, HIDDEN), (55, FULL)]:
            if x:
                panel()
                click(x, 141)
                panel()
            with Image.open(capture(slot)) as frame:
                images.append(frame.convert("RGB"))
            if clock() != frozen:
                raise RuntimeError("Killfeed comparison did not remain paused")

        def changed(a, b, region):
            diff = ImageChops.difference(images[a].crop(region), images[b].crop(region))
            return sum(diff.convert("L").histogram()[32:])

        feed = (39, 680, 600, 911)
        score = (50, 309, 238, 364)
        check_spinner(images[:3])
        for region, selected in ((feed, 0), (score, 1)):
            active = changed(selected, 2, region)
            inactive = changed(1 - selected, 2, region)
            print(f"region={region} isolated pixels={active} other mode={inactive}", flush=True)
            if active < 150 or inactive > active * .15:
                raise RuntimeError("Killfeed and points are not independent")
        if any(changed(i, 2, (45, 70, 265, 300)) > 200 for i in (0, 1)):
            raise RuntimeError("Unrelated HUD rendered in selective mode")
        if changed(3, 2, (45, 70, 265, 300)) < 1000:
            raise RuntimeError("The full HUD did not return")
        panel()
        pause(False)
        return 0
    if suite in ("visuals", "hud", "all"):
        # Wait for the countdown / helicopter intro to finish, then compare
        # the same frozen scene with the panel closed for every measurement.
        reach(32000)
        pause(True)
        time.sleep(.5)
        baseline = capture(30)
        before = clock()
        panel()
        click(VISUALS, 55)
        time.sleep(.25)
        workspace = capture(31)

        def image(path):
            with Image.open(path) as source:
                return source.convert("RGB")

        frames = {30: image(baseline)}
        verify_preview(workspace, frames[30])
        drag(1371, 420, -171)
        verify_preview(capture(16), frames[30], (0, 153, 1199, 835))
        drag(1197, 420, 177)
        problems = []

        def delta(a, b, region):
            diff = ImageChops.difference(frames[a].crop(region), frames[b].crop(region))
            return sum(ImageStat.Stat(diff).mean) / 3

        def compare(slot, name, *buttons):
            if slot == 50:
                capture(57)  # State after reopening the editor with the last adjustment.
            for x, y, *motion in ((1800, 110), *buttons):
                start = len(log())
                if motion:
                    drag(x, y, motion[0])
                else:
                    click(x, y)
                # First-use shader compilation can stall a Present. Require
                # the individual widget to commit before closing the panel.
                deadline = time.monotonic() + 6
                while "[theater] visuals " not in log()[start:]:
                    check()
                    if time.monotonic() > deadline:
                        failed = capture(70)
                        raise RuntimeError(f"{name}: control did not commit at {x},{y}; see {failed.name}")
                    time.sleep(.05)
            preview_slots = {37: 56, 40: 54, 50: 58}
            preview = capture(preview_slots[slot]) if slot in preview_slots else None
            panel()
            time.sleep(.65)
            frames[slot] = image(capture(slot))
            if preview:
                verify_preview(preview, frames[slot], native_controls=slot != 37)
            diffs = [delta(30, slot, box) for box in (world, gun, minimap, score, transport)]
            print(f"{slot}: {name} world/gun/map/score/transport " + " ".join(f"{d:.2f}" for d in diffs), flush=True)
            if before != clock():
                raise RuntimeError("Demo clock moved while paused")
            panel()

        world = (345, 120, 1100, 686)
        gun = (1130, 558, 1760, 934)
        minimap = (45, 70, 265, 300)
        score = (42, 948, 120, 980) if zm else (51, 316, 205, 402)
        transport = (705, 793, 1135, 887)
        compare(37, "hide HUD", (HIDDEN, 141))
        compare(38, "killfeed", (KILLFEED, 141))
        compare(39, "points", (POINTS, 141))
        check_spinner(frames[n] for n in (37, 38, 39))
        if suite != "hud":
            compare(32, "hide model", (1400, 232))
            compare(33, "FOV", (1400, 201), (1740, 201))
            compare(34, "right", (1723, 294))
            compare(35, "forward", (1723, 263))
            compare(36, "up", (1696, 325))
            compare(40, "brightness", (1400, 385), (1723, 416))
            compare(41, "contrast", (1400, 385), (1612, 447), (1721, 447), (1830, 447))
            compare(42, "saturation", (1400, 385), (1524, 478), (1634, 478), (1743, 478))
            compare(43, "fog off", (1682, 538))
            compare(44, "fog manual", (1791, 538), (1835, 569))
            compare(45, "DoF manual", (1791, 600), (1625, 631), (1713, 662), (1584, 693))
            compare(46, "DoF off", (1682, 600))
            compare(47, "sun", (1400, 753))
            compare(48, "sun position", (1400, 753), (1616, 784), (1768, 815))
            compare(49, "sun exposure", (1400, 753), (1659, 846))
            compare(51, "sun tint", (1400, 753), (1567, 877, -220))
        compare(50, "reset")
        for region in (minimap, transport):
            if any(delta(30, n, region) < 6 for n in (37, 38, 39)):
                problems.append(f"HUD remained in {region}")
        if delta(37, 39, score) < 3 or delta(37, 38, score) > 4:
            problems.append("Points were not isolated from killfeed")
        reticle = (922, 520, 936, 536)
        if any(delta(30, n, reticle) < 3 for n in (37, 38, 39)):
            problems.append("Native reticle still visible")
        if zm:
            for region in [(64, 345, 268, 381), (47, 985, 281, 1025)]:
                if any(delta(30, n, region) < 6 for n in (37, 38, 39)):
                    problems.append(f"Objective or player card remained in {region}")
        else:
            for region in [(1735, 650, 1828, 875), (246, 319, 316, 359)]:
                if any(delta(30, n, region) < 1 for n in (37, 38, 39)):
                    problems.append(f"Streak tray or clock remained in {region}")
        if delta(30, 50, world) > 5 or delta(30, 50, gun) > 8:
            problems.append("Reset did not restore the recorded look")
        if suite != "hud":
            for n in (32, 34, 35, 36):
                if delta(30, n, gun) < 6:
                    problems.append(f"No weapon change: {n}")
            noise = delta(30, 50, world)
            for n in (33, 40, 41, 42, 44, 45, 47, 48, 49):
                if delta(30, n, world) <= noise + .5:
                    problems.append(f"No world change: {n}")
            for a, b in [(43, 44), (45, 46), (47, 48), (47, 49), (47, 51)]:
                if delta(a, b, world) <= noise + .3:
                    problems.append(f"No independent effect: {a} vs {b}")
        click(DEMOS, 55)
        pause(False, close=False)
        if problems:
            raise RuntimeError("; ".join(problems))
    if suite in ("camera", "timeline", "all"):
        if suite != "camera":
            jump(RESTART, 62)
            if zm:
                reach(26000)
        for i in range(2):
            start = len(log())
            click(59, 55)
            wait_for(r"camera=" + str(i + 1) + r"/0.*", 6, start)
        pause(True, close=False)
        click(CAMERA, 55)
        time.sleep(.25)
        capture(24)
        click(1499, 139)
        pose = wait_for(r"captured Theater free-camera pose: position=\((.*?)\) angles=\((.*?)\)")
        position = [float(v) for v in pose[1].split(",")]
        pitch, yaw, _ = [float(v) for v in pose[2].split(",")]
        t = clock()[0] * .001
        name = f"probe_{pid}_{int(time.time())}"
        path = GAME.parent / "demos" / (name + ".cwcam")
        with path.open("x", encoding="ascii") as output:
            print("CWHookCameraPath 1", file=output)
            points = [(0, 90, 1), (180, 90, 0), (360, 90, 2), (350, 60, 3), (390, 100, 0)]
            for i, (roll, fov, mode) in enumerate(points):
                offset = max(i - 2, 0)
                print(t + i * 2, position[0] + offset * 8, position[1], position[2] + offset * 4,
                      pitch + (360 if i >= 2 else 0), yaw - (720 if i >= 2 else 0), roll, fov, mode, file=output)

        def enter(text, x=1682, y=170):
            click(x, y)
            for char in text:
                post(0x0102, ord(char), 1)
            time.sleep(.25)

        def lines(file, size):
            header, *points = file.read_text(encoding="ascii").splitlines()
            if header != "CWHookCameraPath 1" or len(points) != size:
                raise RuntimeError("Wrong saved path format or keyframe count")
            return [[float(v) for v in point.split()] for point in points]

        def save_new(suffix):
            saved = path.with_stem(name + suffix)
            if saved.exists():
                raise RuntimeError("Camera test output already exists")
            enter(saved.stem)
            click(1499, 201)
            time.sleep(.25)
            return saved

        # Author from the captured pose, including a rejected duplicate time,
        # an update, and removal of a different (later) keyframe.
        click(1461, 560)
        click(1461, 560)
        enter("-450", 1572, 467)
        enter("720", 1681, 467)
        enter("510", 1791, 467)
        enter("77", 1652, 498)
        click(1616, 560)
        enter(str(t + 1), 1652, 405)
        click(1461, 560)
        authored = save_new("_edit")
        first, second = lines(authored, 2)
        if (abs(first[0] - t) > .001 or abs(second[0] - t - 1) > .001
                or first[4:8] != [-450, 720, 510, 77]
                or any(abs(a - b) > .001 for a, b in zip(position, first[1:4], strict=True))):
            raise RuntimeError("Edited keyframes did not preserve the pose and entered values")
        click(1771, 560)
        click(1499, 201)
        if lines(authored, 2) != [first, second]:
            raise RuntimeError("Reusing a camera path name overwrote a saved file")
        if lines(save_new("_trim"), 1) != [first]:
            raise RuntimeError("Delete selected did not preserve the first point")
        print("Camera editor: pose, add, duplicate check, update, delete and no-overwrite passed", flush=True)

        enter(name)
        click(1732, 201)
        time.sleep(.25)
        capture(25)
        saved = save_new("_copy")
        for original, copy in zip(lines(path, 5), lines(saved, 5), strict=True):
            if any(not math.isclose(a, b, rel_tol=1e-6, abs_tol=.0001) for a, b in zip(original, copy, strict=True)):
                raise RuntimeError("Camera file did not round-trip through the editor")
        click(VISUALS, 55)
        marker = TRACK_LEFT + round((TRACK_RIGHT - TRACK_LEFT) * (t + 2) * 1000 / duration)
        with Image.open(select_keyframe(marker, 1024, round((t + 2) * 1000), 2, 55)) as edited:
            if (edited.convert("RGB").getpixel((marker, 1024)) != (79, 144, 255)
                    or edited.convert("RGB").getpixel((1420, 292)) != (42, 75, 120)):
                raise RuntimeError("Selecting a timeline diamond did not highlight the keyframe")
        select_keyframe(1500, 270, round(t * 1000), 1, 59)
        frozen = clock()
        click(1732, 139)
        wait_for(r"\[theater\] view=.*")
        panel()
        full = capture(66)
        panel()
        click(VISUALS, 55)
        click(HIDDEN, 141)
        panel()
        initial = capture(26)
        with Image.open(full) as a, Image.open(initial) as b:
            for box in ((710, 790, 1140, 900), (756, 675, 1100, 715)):
                diff = ImageChops.difference(a.crop(box), b.crop(box))
                if sum(ImageStat.Stat(diff).mean) / 3 < 5:
                    raise RuntimeError(f"Free-camera controls still rendered in {box}")
        if zm and 27 <= t < 30:
            # At insertion the tutorial is behind the free-camera controls.
            # Hiding only the transport used to uncover the white text.
            def hint_pixels(path):
                with Image.open(path) as frame:
                    return sum(frame.crop((810, 725, 1070, 750)).convert("L").histogram()[190:])

            hints = [hint_pixels(full), hint_pixels(initial)]
            for mode_x, slot in ((KILLFEED, 67), (POINTS, 68), (HIDDEN, 69)):
                panel()
                click(mode_x, 141)
                panel()
                hints.append(hint_pixels(capture(slot)))
            print(f"Flashlight hint pixels full/hidden/feed/points/hidden: {hints}", flush=True)
            if max(hints[1:]) > 120:
                raise RuntimeError("Tutorial prompt remained in a selective HUD mode")
        if clock() != frozen:
            raise RuntimeError("Clock advanced while paused on the path")
        panel()
        click(CAMERA, 55)
        pause(False)
        start = len(log())
        for slot, step in [(27, 2), (28, 5), (29, 8)]:
            bucket = math.ceil((t + step) * 2) * 500
            wait_for(r"\[theater\] view=" + str(bucket // 100) + r"\d{2} .*", 10, start)
            path_frame = capture(slot)
            if slot == 27:
                with Image.open(initial) as a, Image.open(path_frame) as b:
                    box = (360, 185, 1498, 740)
                    def difference(image):
                        return sum(ImageStat.Stat(ImageChops.difference(image.crop(box), b.crop(box))).mean) / 3
                    straight = difference(a)
                    rotated = difference(a.transpose(Image.Transpose.ROTATE_180))
                    print(f"180 degree roll: straight={straight:.2f}, rotated={rotated:.2f}", flush=True)
                    if rotated >= straight * .8:
                        raise RuntimeError("Rendered roll was not 180 degrees")
        def verify_path(events):
            samples = re.findall(r"\[theater\] view=(\d+) pos=(\S+) angles=(\S+) fov=([\d.]+) up=(\S+)", events)
            segments = set()
            for ms, origin, angles, fov, up in samples:
                phase = (int(ms) - round(t * 1000)) / 1000
                p, y, roll = map(float, angles.split(","))
                expected_up = math.cos(math.radians(p)) * math.cos(math.radians(roll))
                if abs(float(up.split(",")[2]) - expected_up) > .005:
                    raise RuntimeError("Camera orientation does not match the sampled angles")
                if phase < 2:
                    expected = max(phase, 0) * 90, 90, 0
                elif phase < 4:
                    expected = 180, 90, 0
                elif phase < 6:
                    u = (phase - 4) / 2
                    ease = u * u * (3 - 2 * u)
                    expected = 360 - 10 * ease, 90 - 30 * ease, ease
                else:
                    # Hermite form of the final spline, with the endpoint repeated.
                    u = min(1, (phase - 6) / 2)
                    h = u * u * (3 - 2 * u)
                    m, n = u * (1 - u)**2, u * u * (u - 1)
                    expected = (350 + 40*h + 15*m + 20*n, 60 + 40*h + 5*m + 20*n, 1 + h + m + .5*n)
                expected_roll, expected_fov, offset = expected
                if abs(roll - expected_roll) > .05 or abs(float(fov) - expected_fov) > .05:
                    raise RuntimeError(f"Roll or FOV did not follow the path at {ms} ms")
                if abs(p - pitch - (360 if phase >= 4 else 0)) > .05 or abs(y - yaw + (720 if phase >= 4 else 0)) > .05:
                    raise RuntimeError("Pitch or yaw was wrapped")
                x0, y0, z0 = position
                wanted = x0 + 8 * offset, y0, z0 + 4 * offset
                if any(abs(a - b) > .05 for a, b in zip(map(float, origin.split(",")), wanted, strict=True)):
                    raise RuntimeError(f"Position did not follow the path at {ms} ms")
                segments.add(math.floor(phase / 2))
            return segments

        if not set(range(5)).issubset(verify_path(log())):
            raise RuntimeError("Did not observe all four transitions and the final pose")
        panel()
        click(VISUALS, 55)
        click(FULL, 141)
        click(DEMOS, 55)
        pause(True, close=False)
        start = len(log())
        jump(BACK, 64)
        after_seek = log()[start:].split("[theater] landed", 1)[1]
        if not verify_path(after_seek).intersection({2, 3}):
            raise RuntimeError("Path did not resume on the expected segment after rewind")
        click(CAMERA, 55)
        start = len(log())
        click(1732, 139)
        wait_for(r"camera=2/0 .*drive=0 .*", 5, start)
        panel()
    else:
        panel()
    return 0
