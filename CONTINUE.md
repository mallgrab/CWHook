# Cold War Theater — verification status

Launch `F:\OpenCode\ColdWarTheater\BlackOpsColdWar.exe` and press **Insert**.
This copy uses the current system VC++ runtime. The installed game's older
app-local runtime crashed during Discord SDK shutdown. The tested Release
x64 DLL is `F:\OpenCode\theater19\b39\powrprof.dll`. The previous playable DLL
is backed up as `F:\OpenCode\theater19\b39\playable_b38.backup`.

See [THEATER_UI.md](THEATER_UI.md) for controls, sample files, test commands
and the capture index. Logs and screenshots are in `F:\OpenCode\theater19`.

- **Editor:** The resizable game preview sits beside Demos, Camera, Visuals
  and Record, above a full-width transport and camera timeline. See
  `F:\OpenCode\theater19\b30\screenshots\Workspace.jpg`. The native playback
  strip is hidden in the editor. Geometry checks covered six resolutions
  from 800×600 to 3840×2160, including 3440×1440.
- **Free camera:** Q cycles cameras. Fly with WASD in either view. Hold
  right-click on the preview or full game view to hide the pointer and aim.
  Release to use the editor without turning the camera. The cursor stays in
  the game window without recentering. Switch cameras or Alt+Tab to release it.
  Space toggles playback. Alt + wheel rolls the camera. Shift + wheel up zooms
  in; down zooms out. E captures and adds a point at the current
  time. Catmull-Rom is the initial transition. Click a diamond or list row
  to seek, pause and recall the point in manual free camera.
  `F:\OpenCode\theater19\b35\screenshots\FreeCamera.jpg` shows trial 69.
- **Shortcut tests:** Trials 78 (Multiplayer) and 79 (Zombies) verified
  right-button-only aiming in both views, the rendered ImGui cursor hiding
  and returning, and the reversed FOV wheel direction. See
  `F:\OpenCode\theater19\b39\checks\RightClick.png`. The tests also covered
  WASD while paused, edge turns, resizing, text entry, focus loss during
  a drag, held E, ±112° pitch, flight past vertical, roll and pose restoration.
- **Recording and replay:** Trial 67 reopened Demos with row 266 of 272
  selected. Trial 54 recorded one Mauer der Toten match with auto-record off.
  Trial 55 searched for and played that exact file, verifying motion in
  both the preview and editor playhead.
- **Transport:** Trials 67 and 70 verified auto-pause after scrubbing and
  millisecond seeks, followed by Space and a moving native playhead.
  Restart and ±5 s still play on arrival. Trial 71 in the playable copy
  restarted with Space at End, then clicked the timeline while paused.
  It landed at exactly 35.025 s, stayed paused and resumed with Space.
- **Visuals and HUD:** Trials 67 and 70 compared resized and graded previews
  with the same paused scene. Mean RGB error was below one level out of 255
  for each. Trial 71 also checked all three selective modes while downed.
  Trial 52 isolated a real elimination from the team score with no overlap
  in the measured regions. Zombies retained only essence in Points only.
  Checks covered the objective, reticle, loading dots, flashlight tutorial
  and revive overlay.
- **Dollycam:** `hijacked_roll` and `mauer_roll` are in the playable copy.
  Tests cover file round-trip, four transitions, multi-turn angles,
  rendered roll, position and FOV before and after rewind.

Trials 67–76 and 78–79 passed with game exit code zero, unchanged input desktop,
verified DLL restoration and lock release. All 17 original recordings in
`preserved_demos.csv` matched their hashes. Trial 71 verified all 26 files
in the playable copy's `demos` directory before b35 was installed.
Trial 77 stopped before game launch because the desktop helper had moved.
Use isolated MSBuild output paths; the project default targets the installed game.
For future tests use `F:\OpenCode\theater19\b35\test` or a fresh copy and pass
`-DesktopHelper 'E:\Projects\CSRM - Copy\Multiplayer\tests\window_input.py'`. The old
`theater19\game` root failed during startup in trials 62–66, including with
the previously working b32. The library and fresh test roots launched b35.

Run in-game tests on an inactive Win32 desktop without switching the visible desktop or sending system-wide input. Preserve the original binaries, IDBs, dumps, DLLs, and recordings. Claim `E:\LOCK.md` as `COLDWAR` before each run, back up the installed DLL before launch, verify its restoration after the game exits, and release the lock.
