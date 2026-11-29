# MIDI++ Custom Build update

This repository-ready update is based on MIDI++ v1.0.4.R5 and the previously tested repeated-note-gap/Humanizer build.

## Added / changed

- Main window title changed to **MIDI++ Custom Build**.
- Added **Humanizer** button under Advanced.
- Added in-app Humanizer settings popup and Help popup.
- Humanizer exposes chord press/release minimum and maximum spreads.
- Chord onset timing is normalized to a chosen target spread so configured minimums are actually visible when the MIDI has room.
- Chord release timing keeps an original-release anchor while other simulated fingers lift early.
- Sequential articulation applies to ordinary notes as well as chord passages.
- All Humanizer millisecond controls and repeated-note gap accept 0-1000 ms; percent controls remain 0-100.
- Out-of-range Humanizer values are clamped and reversed min/max pairs are normalized.
- Config load errors preserve the original config, create a backup/error file, and use defaults only for that launch.
- Existing repeated-note early-release behavior remains enabled (default 15 ms).
- Existing `RuntimeObject.lib` GitHub linker fix is preserved.

## Humanizer skill presets

- **Professional** - tight, polished timing with subtle variation.
- **Intermediate** - controlled hobby-player timing with clearly visible finger separation.
- **Casual** - looser, visible articulation based on the tested Roblox settings.

The shipped **Casual** preset uses:

- Chord detection window: 50 ms
- Chord press spread: 32-78 ms
- Chord release spread: 25-64 ms
- Simultaneous finger chance: 10%
- Sequential trigger: 200 ms
- Sequential gap: 40-100 ms
- Repeated-note gap remains a separate global setting: 15 ms

## QoL update

- Professional / Intermediate / Casual Humanizer presets.
- Up to five saved custom Humanizer presets with rename/update/delete.
- Automatic MIDI rebuild on preset changes and Apply.
- Repeatable Humanizer performance seeds and New Performance.
- F4 is now **Panic / Release All Notes** instead of closing MIDI++.
- Added a seek bar and **Reload Current MIDI**.
- Added drag-and-drop MIDI loading and a five-item Recent MIDI list.
- MIDI++ remembers opacity and the last MIDI folder.
- Added tooltips and expanded MIDI details.
- Relative config paths now resolve beside `MIDI++.exe`.
- Older configs using `EMERGENCY_EXIT_KEY` migrate to `PANIC_KEY`.
- Build output now includes `HUMANIZER.md` and a starter `midi` folder.
- Virtual MIDI integration is intentionally kept separate from the main application.

## QoL round 2

- Added Humanizer preset duplication plus JSON preset export/import.
- F4 Panic now has visible two-second feedback in the Playback panel in addition to the log.
- Added always-visible speed and transpose readouts.
- Added Reset Playback: returns to 0:00, speed 1.00x, transpose +0, and clears track mute/solo without changing Humanizer, Velocity, or Sustain mode.
- Added recursive MIDI browser search across the entire `midi` folder and all subfolders.
- Moved Reload out of an overlapping control position and added a dedicated playback status row.

## Humanizer 2.0 branch

- Better hand inference tracks named bass/treble or left/right piano tracks plus recent hand position.
- Optional Playability Optimizer toggle: max 5 simultaneous physical notes per hand, 10 total; sustain-held sounding notes may exceed 10.
- Optional config-only tempo-aware Humanizer, disabled by default.
- Optional config-only melody-priority timing, disabled by default.
- Optional config-only velocity Humanizer with BALANCED, MELODY_FOCUS, and CHORD_FOCUS modes, disabled by default.
- Humanizer 2.0 remains isolated from `main`; `main` receives only separately validated changes.

## Direct MidiConnect playback (Humanizer 2.0 test branch)

- The existing **MidiConnect** toggle now sends loaded MIDI playback directly to Visual Pianos using its four-key base-12 protocol; no external MidiConnect program or virtual MIDI port is required.
- Direct output happens after Humanizer 2.0, playability filtering, repeated-note handling, track mute/solo, speed and seeking, so those scheduler features are preserved.
- Note velocity is sent through the MidiConnect protocol (note-off uses velocity 0), and sustain is sent with the existing control-143 encoding.
- Panic/stop/reset explicitly sends note-off messages for protocol notes still active plus sustain-off to reduce stuck notes.
- MidiConnect is treated as a playback output mode, not as physical MIDI input, so Play/Pause, Restart, Skip/Rewind, and Speed controls remain available while it is enabled.
- Enabling MidiConnect no longer opens a Windows MIDI input endpoint.

## Startup diagnostics (Humanizer 2.0 test branch)

- MIDI++ shows a small startup window immediately so a slow launch no longer looks like nothing happened.
- The startup window reports graphics, playback/config initialization, resource loading, and interface construction.
- Startup exceptions are caught and shown in a message box instead of terminating silently.
- Startup failures are also written to `startup_error.txt` beside `MIDI++.exe` for easy troubleshooting.
- If the single-instance mutex exists but the previous MIDI++ window cannot be found, MIDI++ explains that another background instance may still be running.

## Standalone startup / physical MIDI isolation

- Windows MIDI device enumeration no longer runs during `WM_CREATE`; MIDI++ can start without touching the Windows MIDI device stack.
- The physical MIDI device list remains optional and is populated only when **Refresh MIDI** is explicitly pressed.
- **Midi2Key** remains the physical-MIDI-input feature.
- **MidiConnect** is the standalone loaded-MIDI output path for Visual Pianos and does not depend on Windows MIDI Services or the virtual MIDI add-on.
- Velocity-curve and physical-device selection changes no longer reopen MidiConnect as a MIDI input device.

## MidiConnect velocity curve consistency

- Loaded-MIDI MidiConnect playback now follows the selected built-in or custom velocity curve when the Velocity toggle is enabled. It uses the same 32-step selection as keyboard playback, converted to MIDI levels 4–124 and 127.
- With Velocity disabled, MidiConnect retains the original MIDI velocities. Releases always send zero.
- Curve selection now clamps to the last valid entry; deleting a selected custom curve safely falls back to Linear Coarse.
- Humanizer, sustain, physical MIDI input, and keyboard AutoVol handling are unchanged. Different games may still interpret keyboard velocity steps and MIDI velocity differently.
