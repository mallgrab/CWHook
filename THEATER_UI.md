# Local Theater

Press **Insert** to switch between the full game view and the Theater editor.
The editor shows the live game frame on the left, **Demos**, **Camera**,
**Visuals** and **Record** on the right, and the timeline across the bottom.
Drag the right edge of the preview to resize it. **View → Reset layout**
restores the split. The image always fits the available space without cropping.
The editor hides the game's playback strip so it doesn't cover the shot.
In **Full** HUD mode, the native strip returns when you close the editor.

## Controls

These shortcuts work in the editor and full-screen view during local playback.
Text and numeric fields take keyboard input while you're editing them. The
**Controls** menu also lists the shortcuts.

| Input | Action |
| --- | --- |
| **Insert** | Switch between the editor and the full game view. |
| **Q** | Cycle cameras, including while paused. |
| **Space** | Pause or resume. At the end, restart playback. |
| **W A S D** | Fly forward, left, back and right relative to the lens in either view. |
| **Hold right mouse button** | Hide the cursor and look around. Start on the preview in the editor, or anywhere in full-screen view. |
| **E** | In manual free camera, capture the current time, position, pitch, yaw, roll and FOV and add a keyframe. |
| **Alt + wheel** | Roll the manual free camera by 2° per notch. |
| **Shift + wheel** | Scroll up to zoom in (lower FOV), down to zoom out (higher FOV). Each notch changes horizontal FOV by 2°, from 1° to 179°. |

Press **Q** until the toolbar reads **Free camera**. Move the pointer across
the image or use the inspector and timeline without turning the camera.
To aim, hold right-click on the game image and move the mouse. The cursor
disappears until you release the button. You can keep turning past the
preview edges and, with a relative mouse, at the edge of the window.

WASD and the wheel shortcuts work independently of right-click. You can
fly while paused and pitch through either pole. The cursor stays inside
the game window without recentering, including when you toggle the editor
with **Insert**. Switch out of free camera or **Alt+Tab** to release it.

## Running this build

Launch **`F:\OpenCode\ColdWarTheater\BlackOpsColdWar.exe`**. Enter the local
Multiplayer or Zombies custom lobby, then press **Insert**. The ready-to-play
copy includes the recordings and sample camera paths listed below.

The installed game's app-local
`msvcp140.dll` (14.24) crashed when `discord_game_sdk.dll` shut down after
playback. The copy uses the system x64 Visual C++ runtime (tested with
14.52.37025.0). `Data` and `BlizzardBrowser` are directory junctions to the
installed assets. The executable, other DLLs, logs and `demos` are local to
the copy. New recordings and camera paths stay in that copy.

To make a new playable copy from a Release x64 build, run from the project
directory, specifying a **new** destination:

```powershell
.\tools\new_theater_test_copy.ps1 -Source D:\Games\coldwar `
    -Destination F:\OpenCode\theater-copy -TheaterDll F:\OpenCode\theater19\b39\powrprof.dll
```

Launch `BlackOpsColdWar.exe` from that directory. The native integration is
for the tested Cold War executable (SHA-256
`1A49AE51A5155753E76C99C802A90811D3B95E984D543F43F27D1B3DC1B40275`).
The Release x64 `powrprof.dll` in the playable copy matches build b39
(`C1FE24BD83B84D6D92E511BB218F732D6B47CB3643E7AB4FE1BDF9A494E80AD1`).
The previous playable DLL is backed up as
`F:\OpenCode\theater19\b39\playable_b38.backup`.

## Record and replay

1. Select the local **Zombies** or **Multiplayer** lobby. In **Record**,
   leave **Automatically record matches** checked, or turn it off and use
   **Force record next match**. The one-shot request stays armed until the
   recorder receives at least 128 bytes.
2. Start a local match, select a class and spawn. Finish the match before
   choosing the recording. Files go in `demos` beside the game executable.
   Name collisions get a numbered suffix. Header-only files under 128 bytes
   are preserved but omitted from the list.
3. Return to the corresponding local lobby. Open **Demos**, refresh the
   list if needed, select the exact filename, and click **Play selected in
   Theater**. Starting a recording closes the editor. Press **Insert** to
   bring it back. Search or scroll to reach older recordings. The list is newest first,
   with equal timestamps sorted by name. Refreshing or reopening the panel
   keeps the selected filename if it still exists. Return to the lobby to
   play a different file. **Record → Recording diagnostics** shows recorder checks,
   file opens, and stream writes.

## Timeline and preview

- The bottom controls work from every tab: **Restart replay**, **−5 s**,
  **Pause / resume** and **+5 s**. Restart targets the opening snapshot,
  which can be later than zero on recordings with pre-roll.
- Click or drag the upper track to seek on release. For an exact time, enter
  milliseconds at the bottom right and press **Enter** or **Seek (ms)**.
  Both actions **pause on arrival**. Press **Space** to continue. Restart and
  the ±5 s buttons still play from their destination. Rewind restores a
  cached snapshot and runs up to the target. If the snapshot has expired or
  the clock stalls, the editor reports **Seek failed**.
- Click a diamond on the lower track or a row in **Camera → Keyframes** to
  seek, pause and restore that keyframe's camera and FOV. This stops path
  playback and switches to manual free camera if needed. Clicking a diamond
  also opens **Camera**. **Camera path** opens the tab without seeking.
- **Cycle camera** above the preview, pause and path playback keep the editor
  open. At **End**, press play or restart to watch the recording again.

## Visuals

- **Full**, **Hidden**, **Killfeed only**, and **Points only** control the
  game HUD separately from the weapon. Points includes team scores in
  Multiplayer and the essence counter in Zombies. Killfeed only shows
  native elimination events and is empty between them. The three selective
  modes also hide Theater controls, the reticle, loading dots and gameplay
  prompts. Damage tint and other effects in the scene can still be visible.
- Enable **Override FOV** to set horizontal field of view. **Show viewmodel**
  controls weapon visibility. **Forward**, **Right**, and **Up** offset the
  weapon relative to the camera.
- **Film color → Enable film** applies brightness and separate shadow, midtone
  and highlight contrast and saturation to the DX12 frame. The preview and full-screen
  view use the same pass, before drawing the controls. Ctrl-click a slider
  to type a value.
- **Fog** can use the recording's settings, disable volumetric fog, or scale
  the current volume's density. **Depth of field** can be recorded, off, or
  manual. Focus distance is in inches, focal length in millimeters, aperture
  in f-stops.
- **Override sun** controls yaw, pitch, exposure in stops, and RGB tint.
  The map supplies the starting light color and intensity.

**Reset visuals** restores recorded settings and the full HUD. A newly
loaded demo starts with default settings.

The visual overrides use Cold War's per-view data. BO4's `R_SetFrameFog`,
`GfxCoreLitFog` and `R_SetDepthOfField` helped identify which settings to
look for. On this Cold War build the external `r_fog 0` request read back
as `1`. The panel therefore scales the native volumetric coefficients after
the current fog volume is evaluated. It edits the temporary sun configuration
consumed by the renderer and the lens fields copied to the view each frame.
This keeps reset independent of saved dvar values. HUD filtering temporarily
hides sibling widgets during the LUI draw and restores their opacity on return.

## Dollycam

1. Press **Q** until the toolbar reads **Free camera**. Press **E** once per
   keyframe, or use **Camera → Capture pose**, edit the values and click
   **Add point**. Both use the same camera pose and demo clock. Use distinct
   times. Select an existing point to **Update** or **Delete** it.
2. Each point controls its outgoing segment. The default is **Catmull-Rom**.
   **Cut** holds until the next point. **Linear**, **Ease in/out**, and **Catmull-Rom** blend position,
   pitch, yaw, roll, and FOV. Angles are unwrapped: for a full turn, enter
   `0` and `360`. **Preview at** uses the same sampler as playback.
3. Use **Save new path** with a name containing letters, digits, `_` or `-`.
   **Load path** reads `demos/<name>.cwcam`. Saving never overwrites an
   existing path. A rejected file leaves the current points intact.
4. **Play path** follows the current demo time, holding the first or last
   pose outside the authored interval. The path owns the camera and FOV
   while active. Use **Stop path** to return to manual control. Editing the path or switching
   out of standard free camera also releases it.

The text format starts with `CWHookCameraPath 1`. Each following line is
`seconds x y z pitch yaw roll horizontalFov transition`, where transition
is `0` (cut), `1` (linear), `2` (ease in/out) or `3` (Catmull-Rom). Up to
128 points are accepted. Times must be nonnegative and FOV strictly
between 0 and 180 degrees. Coordinates are map-specific.

### Try the included paths

Select the exact recording in its local lobby. Switch to standard free
camera, enter the path name **without** `.cwcam`, then click **Load path**.
Click the first point, click **Play path**, and press **Space** to play from
the start of the shot. Use **Visuals → Hidden** for a clean view.

| Lobby | Recording in `F:\OpenCode\ColdWarTheater\demos` | Path name | Demo interval |
| --- | --- | --- | --- |
| Multiplayer | `tdm_mp_hijacked_rm_12_18_2026_20_34.demo` | `hijacked_roll` | 11.393–19.393 s |
| Zombies | `zclassic_zm_platinum_12_19_2026_3_13.demo` | `mauer_roll` | 28.205–36.205 s |

For a real killfeed event, play `tdm_mp_hijacked_rm_12_19_2026_3_9.demo`
in Multiplayer and watch **Killfeed only** around 23 s.

## IDA annotations

Open a copy of the x64 `BlackOpsColdWar_dump2.exe` database in IDA Pro 9.3.
Press **Alt+F7** and select [tools/ida_theater.py](tools/ida_theater.py).
Review the Output window for preserved names or skipped addresses. **Shift+F1**
opens Local Types; filter for `CW_`. Press **F5** in `Demo_JumpToFrame`,
`R_Atmosphere` or `CG_WeaponPlacement` to see the typed arguments and locals.
Save the database in IDA to keep the annotations.

The script checks the bytes of all 13 native functions relative to the current
image base before making changes. It can define missing functions and correct
the known merged boundaries at `Demo_JumpToFrame` and `R_SceneView`. The names
describe observed behavior. Partial structures end at the last known field;
use the verified `0x4C` stride for the 250 entries in `CW_DemoPlayback.keyframes`.
Hex-Rays enables local variable naming by definition address and register or
stack slot. The script preserves existing manual names and types and can be
rerun.

## Verification

Build Release x64 with isolated output directories; the project's default
output points at an installed game. Example in a VS 2022 x64 developer shell:

```powershell
msbuild defaulthook.vcxproj /t:Build /p:Configuration=Release /p:Platform=x64 `
    '/p:OutDir=F:\OpenCode\theater-build\bin\' '/p:IntDir=F:\OpenCode\theater-build\obj\'
cl /nologo /std:c++20 /EHsc /D_CRT_SECURE_NO_WARNINGS `
    /FoF:\OpenCode\theater-build\camera.obj /FeF:\OpenCode\theater-build\camera.exe tools\camera_path_test.cpp
& F:\OpenCode\theater-build\camera.exe
```

For an in-game test, prepare a separate test root **without** `-TheaterDll`.
Use `-GameDirectory` on every test invocation and a new backup name per run:

```powershell
.\tools\new_theater_test_copy.ps1 -Destination F:\OpenCode\theater-test
$dll = 'F:\OpenCode\theater-build\bin\powrprof.dll'
.\tools\run_private_desktop_test.ps1 -GameDirectory F:\OpenCode\theater-test `
    -DesktopHelper 'E:\Projects\CSRM - Copy\Multiplayer\tests\window_input.py' `
    -TestScript tools\theater_virtual_hover_probe.py -Dll $dll `
    -ExpectedHash (Get-FileHash $dll).Hash -BackupName "powrprof.dll.before_$(Get-Date -Format yyyyMMdd_HHmmss)" `
    -Mode mp -Demo tdm_mp_hijacked_rm_12_18_2026_20_34.demo -Suite all
```

Omit `-Demo` to record. Use `-Suite oneshot` for the one-shot test or
`-Mode mp -Suite roster` to record a local match with bots. For replay,
pass the exact filename with extension. `-Suite replay` checks search, playback
and motion in the live editor. `-Suite all` combines transport, visuals,
HUD and camera. Individual suites are `replay`, `transport`,
`camera`, `timeline` (transport and camera), `hud` and `visuals`. Run
`-Suite shortcuts` separately to exercise right-button camera motion, cursor
visibility and confinement, zoom direction, focus changes and keyframe restoration. Use
the `3_9.demo` or `3_13.demo` recording above.
Two additional suites need specific footage:

- `-Mode mp -Suite killfeed` compares an actual elimination and score at the
  same paused time. Use the `3_9.demo` recording above.
- `-Mode zm -Suite finish` checks the revive prompt, bar and Bleeding Out
  label in all selective modes, restarts with Space at the end, and clicks
  the timeline while paused. Use the `3_13.demo` recording above, which ends
  with the player downed.

Copy the chosen recording into the test root's `demos` directory first if
needed. The visual comparisons use the Hijacked and Mauer der Toten scenes
above. The harness uses the CSRM inactive desktop helper, 1858×1057 menu
references and GPU captures in `F:\OpenCode`. It targets the game window and
requires an unchanged input desktop and game exit code zero. Run one game
at a time. The wrapper claims `E:\LOCK.md` as `COLDWAR`, verifies the backup
and installation, then restores and verifies the original DLL after exit
before releasing the lock.

### Playback evidence

The test directory is `F:\OpenCode\theater19`. `testNN.log` contains game
events; `testNN.txt` contains the checks and the exact `capture_<slot>` paths.
These are swap-chain captures from the inactive desktop. The harness keeps
older images if Windows reuses a process ID.

#### Hold right-click to look (build b39)

Trials 78 (Hijacked) and 79 (Mauer der Toten) verified that ordinary and
relative pointer movement left the camera still until right-click in both
views. `b39\checks\RightClick.png` compares the rendered ImGui arrow before
pressing, while held, after turning and after release (slots 84, 86, 85 and
87). Both runs also checked that losing focus during a drag ended mouse-look.
The inactive desktop used virtual input. `b39\checks\mouse_check.ps1`
checked the native cursor calls, capture loss and mouse routing with
simulated Win32 input.

Twelve upward Shift+wheel notches reduced FOV from 105.597° to 81.597°.
Five downward notches increased it to 91.597°. Both runs verified the
rendered zoom and 180° roll, then exited cleanly on the original input
desktop with verified DLL restoration and lock release.

#### Flying with the editor open (build b38)

Trials 75 (Hijacked) and 76 (Mauer der Toten) held each of W, A, S and D
for 220 ms in the open editor. Each moved the camera 52.9–54.7 units along
the expected axis. The replay clock stayed at 13.249 s and 32.482 s,
respectively. `b38\checks\EditorFlight.jpg` compares each paused scene
before and after W (slots 82–83) and mouse-look (84–85). Both shots start
with a deliberate 180° roll.

Mouse movement in the preview produced 11.955° pitch and −17.186° yaw.
Right-dragging past the inspector to the window edge continued the turn to
−116.563° yaw. Pointer movement over the inspector after release, resizing
the preview and typing W and E into the path name left the pose intact.
The virtual cursor remained confined across Insert toggles. The separate
`b38\checks\mouse_check.ps1` check covered focus loss and camera exit with
the editor open using simulated Win32 calls. Both game runs exited cleanly,
kept the input desktop unchanged, restored the test DLL and released the lock.

#### Freecam cursor confinement (build b37)

Trials 73 (Hijacked) and 74 (Mauer der Toten) passed the shortcuts suite.
The cursor moved from (1550, 425) to (1450, 525) and back without drift.
Pitch reached +112.08° and −112.08° even as the cursor stopped at the
bottom and top edges. Opening the editor kept it at (1857, 0). Closing
the editor with the cursor at (−40, 200) brought it to (0, 200) without
changing the pose. Both runs released the cursor on focus loss and camera
exit, left the input desktop unchanged, exited cleanly and restored the
test DLL by hash. `b37\checks\edges73.jpg` shows the rendered views.

The inactive desktop uses a virtual cursor and simulated mouse deltas. It
doesn't move or clip the physical desktop cursor. A separate C++ check
(`b37\checks\mouse_check.ps1`) used simulated Win32 calls to exercise the
normal clip and raw-input paths.
It verified that the editor and freecam can trade control without briefly
restoring a one-pixel game clip. It also checked a window on a monitor left
of the primary display, moves and resizes, minimization, and delivery of
buffered and window-message mouse input without counting movement twice.

#### Free camera and paused seeks (build b35)

`b35\screenshots\FreeCamera.jpg` compares the original view, roll, zoom,
unrestricted pitch and restored shot. `Diamond.png`, `List.png`, `Zombies.png`
and `Paused.png` in that directory show the full editor at 1858×1057.

| Trial | Recording | Scrub (ms) | Seek (ms) | Diamond (ms) | List (ms) |
| --- | --- | --- | --- | --- | --- |
| 67 · Full | Hijacked | 16566 → 16566 | 18825 → 18826 | 12336 → 12339 | 10336 → 10340 |
| 68 · Shortcuts | Mauer der Toten | — | — | 32706 → 32714 | 34282 → 34288 |
| 69 · Shortcuts | Hijacked | — | — | 13260 → 13262 | 14834 → 14837 |
| 70 · Full | Mauer der Toten | 30822 → 30827 | 35025 → 35025 | 29317 → 29324 | 27317 → 27320 |

Times are requested → landed. The harness reads the rendered editor
playhead twice after a scrub or millisecond seek, then presses Space and
checks for motion on the native transport. Keyframe checks compare the
playhead with the stored point time and verify the restored pose. The
full suite also tests ±5 s, restart, visuals, HUD and all four path
transitions across a rewind. `look67.jpg` and `look70.jpg` compare visual
overrides on the same paused scene. `path67.jpg` and `path70.jpg` show
the camera paths and rewinds.

Trials 68 and 69 exercised Q, Space, E and the wheel modifiers in both
views. The tests compared a 180° roll and FOV change against rotated and
zoomed captures of the same paused scene. Both reached ±112.08° pitch.
With the clock stopped at −112.08°, W moved 71.26 and 72.83 units along
the lens. E saved both poses with transition 3. Holding E while playing
captured one advancing timestamp. Text fields retained their keystrokes.
After Q left free camera, clicking the first diamond switched back, rewound
and restored the shot. Mean image errors were 0.05 and 2.40 RGB levels out
of 255. Selecting the second row recalled its position, angles and FOV.

These b35 tests used a virtual cursor and the former center-based camera
controls. They checked focus changes and release on opening the editor or
cycling away.

Trial 71 ran b35 in `F:\OpenCode\ColdWarTheater`. All three selective HUD
modes hid the revive overlay. Space restarted playback at End (70.050 s).
A click on the upper track while paused at 21.780 s landed at exactly
35.025 s and stayed paused (slots 78–79). Space resumed playback; the
native playhead moved from 49.87% to 51.46% (slots 80–81).

Trials 67–71 exited with code zero, kept the input desktop unchanged,
restored the backed-up DLL by hash and released the lock. All 26 playable
recordings and paths matched their pre-test hashes. After verification,
the playable copy was updated from b30 to b35.

#### Editor (build b30)

`b30\screenshots\Workspace.jpg` shows all four tabs. The same folder contains
the original 1858×1057 frames as `Demos.png`, `Camera.png`, `Visuals.png`,
`Record.png`, `Zombies.png` and `Resized.png`.

| Trial | In-game checks |
| --- | --- |
| 49 · Multiplayer | Selected row 266 of 272, reopened Demos, loaded the selected Hijacked match. Full transport, preview, visuals, HUD and camera suite passed. |
| 51 · Zombies | Full suite passed on Mauer der Toten. The harness captured the editor before and after Reset visuals following a missed click in trial 50. |
| 52 · Multiplayer | At 23.224 s the elimination changed 528 pixels in Killfeed only; the score changed 3,191 in Points only. Each region had zero changed pixels in the opposite mode. |
| 53 · Zombies | All three selective modes hid the revive prompt, meter and label. Restart at End (70.050 s) reached 16.012 s and continued through insertion. |
| 54 → 55 · Zombies | Record armed one match with auto-record off. The harness searched for and replayed `zclassic_zm_platinum_12_20_2026_18_40.demo` (1,506,827 bytes). The editor playhead advanced from 29.898 to 31.919 s while 94,684 pixels in the preview changed by at least 12 luma levels. |

Trials 49 and 51 compared the paused image with full-screen gameplay at
1373×781 and 1199×682, with the HUD hidden, and with film grading. Mean
absolute RGB error was below one level out of 255. The comparison checked the
removal of the native controls separately. Slots 31, 16, 56 and 54 show
these variants; slot 55 shows the keyframe selected from the timeline.

| Trial | +5 s | −5 s | Scrub | Seek (ms) | Camera rewind |
| --- | --- | --- | --- | --- | --- |
| 49 | 13368 → 13375 | 11815 → 11815 | 16566 → 16569 | 18825 → 18828 | 16104 → 16107 |
| 51 | 26743 → 26744 | 25302 → 25306 | 30822 → 30831 | 35025 → 35030 | 33244 → 33246 |

Times are requested → landed in milliseconds. Each check also measured
the rendered native playhead on arrival and during subsequent playback.
Both camera runs verified file round-trip, all four transitions, rendered
roll, unwrapped angles, position and FOV across a rewind.

All six passing runs exited with code zero, kept the input desktop unchanged,
restored the original DLL by hash and released the lock.

#### Earlier recordings and regression evidence

**Recording to playback:** Trials 36–37 saved the recordings with b25.
Trials 44–47 used b27, which adds filtering for the downed-player overlay.
All six runs exited with code zero, kept the input desktop unchanged,
restored the backed-up DLL by hash and released the lock.

| Trials | Recorded file in `game\demos` | Verified in Theater |
| --- | --- | --- |
| 36 → 47 | `tdm_mp_hijacked_rm_12_19_2026_3_9.demo` (1,428,523 bytes, 85.950 s) | Hosted Hijacked with nine bots. At 23.228 s Killfeed only showed T. O'Brien eliminating D. Lazarov. Points only showed 1–0. Compared with Hidden, 530 feed pixels and 3,191 score pixels changed; each region had zero changed pixels in the other mode. |
| 37 → 44, 45 | `zclassic_zm_platinum_12_19_2026_3_13.demo` (1,511,579 bytes, 70.050 s) | Auto-record off, one arm consumed. At 67.393 s all three selective modes hid the revive overlay. Restored Full, reached End, restarted from the opening snapshot at 16.010 s and advanced through insertion. |

See `proof36.jpg`, `proof37.jpg`, `isolated47.jpg` and `finish44.jpg`.
Trial 47 ran in `F:\OpenCode\ColdWarTheater` with a byte-identical copy of
trial 36's file. Trial 46 scrolled to row 266 of 272, closed and reopened
the panel, then loaded the selected filename (`library46.jpg`). The extra
entries were confined to the library test copy.

**Full suites (build b27):**

| Trial | Recording | Restart vs. fresh load (ms) | Forward, backward, absolute: requested → landed (ms) |
| --- | --- | --- | --- |
| 45 | `zclassic_zm_platinum_12_19_2026_3_13.demo` | 16010 vs. 16000 | 26798 → 26801, 25104 → 25104, 30719 → 30723 |
| 46 | `tdm_mp_hijacked_rm_12_18_2026_20_34.demo` | 906 vs. 900 | 13194 → 13197, 11318 → 11318, 16510 → 16513 |

- `seeks45.jpg` and `seeks46.jpg`: rendered playhead on arrival and again
  during continued playback after each operation, including a paused seek.
- `look45.jpg` and `look46.jpg`: the same paused scene for each visual
  setting. On Apartment Rooftop at 33.963 s, mean absolute RGB changes out
  of 255 were 12.13 for manual fog, 14.46 for manual DoF, 5.68 for tinted
  sunlight and 0.18 after reset. `visuals_b27.jpg` compares both maps.
- `isolated45.jpg` shows 500 essence without the player card, minimap or
  objective. The harness also checks the reticle, loading dots, streak tray,
  match clock and free-camera controls. At 28.205 s the flashlight tutorial
  region had 426 bright pixels with Full HUD and zero in each selective mode.
- `path45.jpg` and `path46.jpg`: camera editor add, update, delete, duplicate
  time rejection, no-overwrite and five-point file round-trip checks accompany
  these captures. Both paths rolled the scene 180°, exercised all four
  transitions, reached pitch +360°, yaw −720° relative to the captured pose,
  roll 390° and FOV 100°. The paused camera rewinds landed at 34.185 s
  (target 34.180 s) and 17.105 s (target 17.105 s). The harness checked
  position, orientation and FOV against the demo clock after each rewind.
