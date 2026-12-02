# VideoEditor project history

## From player to editor

- Started from a local copy of MediaPlayer and renamed the solution and main window to `VideoEditor.slnx` and `VideoEditorWindow`. Kept the Qt Widgets interface and added MLT 7 for timeline preview and export. The preview follows the timeline. Media enters through timeline import or drag-and-drop.
- Adopted a frame-based, multipurpose timeline with gaps, snapping, cuts, seconds-based source trim, draggable trim edges, ripple and sync edits, linked A/V and audio detachment, undo and redo, speed, and crossfades. The project canvas and frame rate are explicit, with Match First Clip, Fit, and Fill options. Still images support on-canvas move, resize, and rotation.
- Added `.veproj` persistence for timeline edits and media references, with recent projects, missing-media relinking, autosave recovery, and unsaved-change prompts. Kept editing and persistence in `TimelineProject`, UI coordination in `TimelineWorkspace`, shared preview and export in `TimelineRender`, and export jobs in `TimelineExport`.
- Added styled titles, SRT import/export, editable captions, motion keyframes and presets, color and filter controls, framing guides, and an Inspector. Audio controls include waveforms, meters, fade and gain handles, mute and solo, pan, dialogue ducking, a limiter, and voiceover recording. Added preview quality controls, paused-frame caching, and on-demand FFmpeg proxies.
- Added configurable MP4, MOV, MKV, and WebM export, marked ranges, presets, caption burn-in, and optional tone mapping from HDR sources to Rec.709 SDR. The Windows x64 portable package bundles Qt, MLT, the MSVC runtime, and compatible FFmpeg tools. `README.md` documents the build, usage, and test commands.

## 2026-12-01 · Group moves and PNG/WAV export

- Added drag-to-move for a multi-selection while preserving time and track spacing. Linked A/V partners participate when enabled. The editor rejects invalid drops atomically and records a successful move as one undo step.
- Added current-frame PNG export from original media at project dimensions, including effects and captions. Added 48 kHz stereo WAV export for the full mix or marked range. The WAV uses 32-bit floating-point samples to match the MLT mix and limiter output. Sample-level verification caught distortion in the initial 16-bit path.
- Reduced timeline redraw and overlap-check work, cached snap targets during a drag, and skipped video decoding for WAV export. No before-and-after performance benchmarks were recorded.

## Verification and release status

- Built x64 Debug and Release. The focused Debug checks exercised group moves, undo/redo, composited PNG, and both WAV ranges. The Release regression suite covered the timeline model, MLT playback, projects and recovery, effects, captions, and the 12 supplied media assets, including mixed-format and UHD exports, invalid input, overwrite protection, and cancellation.
- Verified the PNG and WAV files independently with FFmpeg. The WAV checks confirmed exact sample counts, leading silence, left/right pan, and undistorted test tones. Refreshed `dist/VideoEditor-x64/VideoEditor.exe` from the Release build and ran its bundled-runtime check with only Windows system folders on `PATH`.
- A clean-machine installation and interactive desktop QA remain unverified. Standard video exports are 8-bit. The runtime check covers the portable package on the development machine.

## 2026-12-02 · First public release

- Added project archives that copy referenced source files once and retain relative links after moving the archive. Added startup project opening and a per-user Explorer **Open with** registration for `.veproj` projects.
- Added a CMake build, pinned MLT dependency bootstrap, generated-fixture regression runner, and Inno Setup installer. Packaged with Qt 6.11.3, MLT 7.42.0 and the pinned LGPL shared FFmpeg build. Added the MIT license for the editor and published third-party notices and corresponding source archives separately from the binaries.
- Kept the private media fixtures outside version control and used them for local mixed-media and UHD regression checks. Verified that the Windows installer registers project opening, starts the bundled app, and removes its files and registration on uninstall. The release executables are unsigned. The installer check ran on the development machine.
- The final Debug and Release suites passed with generated fixtures and all 12 local media assets. FFmpeg decoded 19 Release exports without errors. A clean clone of the public v0.1.0 tag built successfully with the rebuilt dependency SDK. The extracted ZIP and per-user installer each passed the bundled-runtime check.
