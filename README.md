# VideoEditor

VideoEditor is a Windows timeline editor for assembling video, audio, images, titles, and captions. It works with local files and saves editable `.veproj` projects.

## Download and start editing

Get the **Windows x64 installer** or the **portable ZIP** from [GitHub Releases](https://github.com/arkocode/VideoEditor/releases). The installer runs per user, adds a Start menu entry, and registers VideoEditor under **Open with** for `.veproj`. For the ZIP, extract the entire folder and run `VideoEditor.exe` from it. Both packages contain the runtime dependencies. Compare the download's `Get-FileHash` result with `SHA256SUMS.txt` if you want to verify it. The initial Windows builds are unsigned.

1. Use **File → New Project** for an explicit canvas size or frame rate, or start with the defaults and let the first video set them.
2. Choose **Import Media** or drag files from Explorer onto the timeline. Add another track to layer sound, pictures, or titles. Press **Space** to play.
3. Drag a clip edge to trim, or position the playhead and press **C** to cut. Use **Ctrl+Z** to undo.
4. Save the project with **Ctrl+S** and use **Export** to produce a video or WAV. Use **File → Export Current Frame as PNG** for a still.

## Build from scratch on Windows

Install Git, [Visual Studio 2026](https://visualstudio.microsoft.com/downloads/) with **Desktop development with C++**, the Windows SDK, CMake 3.24 or newer (use the bundled CMake for the Visual Studio 2026 generator), and [Qt 6.11.3](https://www.qt.io/development/download-open-source) for MSVC 2022 x64 with Qt Multimedia and Qt SVG. Open Developer PowerShell for Visual Studio. Use a current Git clone of [vcpkg](https://github.com/microsoft/vcpkg) and run its `bootstrap-vcpkg.bat`. A clone includes the Git history needed to resolve the pinned baseline.

```powershell
git clone https://github.com/arkocode/VideoEditor.git
Set-Location VideoEditor
$qt = 'C:\Qt\6.11.3\msvc2022_64'  # Adjust to your Qt kit.
$vcpkgRoot = 'C:\src\vcpkg'
git clone https://github.com/microsoft/vcpkg.git $vcpkgRoot
git -C $vcpkgRoot checkout --detach 12dcccadfe573d0eaa6c67a968413ded7805d256
& "$vcpkgRoot\bootstrap-vcpkg.bat" -disableMetrics
$vcpkg = "$vcpkgRoot\vcpkg.exe"
.\dependencies\build-mlt.ps1 -Vcpkg $vcpkg
cmake -S . -B .build/app -G 'Visual Studio 18 2026' -A x64 "-DQt6_ROOT=$qt"
cmake --build .build/app --config Release --parallel
$env:PATH = "$qt\bin;$env:PATH"
.\.build\app\Release\VideoEditor.exe
```

The dependency script verifies pinned archives, installs the Windows helper libraries via vcpkg, and compiles MLT 7.42.0 with its core, avformat, and SDL2 modules. It installs the SDK in `.deps/mlt` and prints the matching FFmpeg tools directory. You can point CMake at an existing compatible SDK with `-DMLT_SDK=...`. `VideoEditor.slnx` is also available for Qt VS Tools users. Select your installed Qt kit and set the MSBuild property `MltSdkDir` if the SDK lives elsewhere. If Developer PowerShell blocks the repository's scripts, review them and set `Set-ExecutionPolicy -Scope Process RemoteSigned` for that session.

### Build the ZIP payload and installer

Install [Inno Setup 6](https://jrsoftware.org/isdl.php) for the installer. Run the package scripts from the same Developer PowerShell. Use the FFmpeg tools directory printed by the MLT build.

```powershell
$ffmpeg = (Get-ChildItem .deps/build-mlt/ffmpeg-source -Directory | Select-Object -First 1).FullName + '\bin'
.\package-release.ps1 -QtBin "$qt\bin" -FfmpegBin $ffmpeg
Compress-Archive -Path dist/VideoEditor-x64 -DestinationPath dist/VideoEditor-0.1.0-windows-x64.zip
.\package-installer.ps1 -Version 0.1.0
```

`package-release.ps1` verifies that the application starts with only Windows system folders on `PATH`. `-Executable` selects a different Release binary. See the [third-party notices](THIRD_PARTY_NOTICES.md) for the distributed components and their sources.

## Projects

Use **File → New Project** (Ctrl+N), **Open Project** (Ctrl+O), **Save Project** (Ctrl+S), or **Save Project As** (Ctrl+Shift+S). A `.veproj` file stores the timeline format, tracks, cuts, gaps, audio settings, linked clips, titles, transforms, and in/out markers. It references source media on disk. Keep media alongside the project if you want to move both together. Use **File → Relink Missing Media** after moving individual files. Older projects reopen with the original title defaults and multipurpose tracks.

**File → Archive Project with Media** makes a new folder containing the current edit and a `Media` folder with its source files. Move the entire folder and open the `.veproj` inside it. Windows can pass a `.veproj` to VideoEditor directly from Explorer, or you can run `VideoEditor.exe "C:\path\to\project.veproj"`.

The editor periodically autosaves dirty timelines to its local recovery folder. On startup it offers the latest interrupted session, and **File → Recover Autosave** can reopen other snapshots. Save a recovered project under a filename to keep it. Closing, opening, or starting a new project prompts you about unsaved edits.

## Timeline

The timeline uses an x64 MLT 7 SDK built with MSVC and the `avformat` and `sdl2_audio` plugins. The project looks for it at `.deps/mlt` by default. Set the MSBuild property `MltSdkDir` to use a different SDK location. The SDK needs its import libraries in `lib`, the plugin DLLs in `lib/mlt`, and the runtime DLLs alongside the standard MLT data and headers. The SDK's `include` folder also needs the PThreads4W headers used by MLT's public API.

1. Click the folder icon, use **File → Import Media**, or press **Ctrl+I**. On an empty track, import starts at `0:00`. Later clips append to the selected track. Click a track label to select it without moving the playhead.
2. Drag across the ruler or an empty part of a track to scrub. Use **Left** and **Right** with the timeline focused to step one frame. **Space** plays and pauses the timeline.
3. Click a clip to select it. **Trim** accepts source times in seconds and snaps to the nearest frame. **C** cuts at the playhead. **Delete** removes the selected clip. Right-click a clip for **Detach Audio** or **Clip Volume**. Detached audio starts aligned with the video.
4. Choose a canvas preset, custom dimensions, and frame rate in **New Project**, or use **Match the first video clip**. For mixed frame shapes, **Fit** preserves the whole picture with bars as needed. **Fill** center-crops footage to cover the canvas. Playback defaults to **Full**. Choose **Half** or **Quarter** if playback stutters.
5. Use **Ctrl+Z** and **Ctrl+Shift+Z**, or the toolbar arrows, to undo and redo. Zoom the timeline with **Shift+Plus**, **Shift+Minus**, the **Shift+mouse wheel** over the timeline, or the percentage slider.
6. **Export** offers MP4, MOV, and MKV with H.264/AAC, or WebM with VP9/Opus. Width, height, frame rate, and target audio and video bitrates apply to the exported file. Defaults use the timeline size and rate and an automatic video bitrate.

Use **Add Track** for another multipurpose track. Any track accepts video, audio, images, and titles. Right-click a track header to rename, reorder, lock, remove, or hide its picture. A higher track covers lower tracks wherever it contains opaque picture. Use **M** to mute a track's audio or **S** to solo it. Clip waveforms show source peaks as they are generated. The two master meters show the playback mix. Right-click a sound-bearing clip and choose **Clip Volume** for gain and fade-in/out durations.

Drag a clip horizontally or onto any track with room. Its edges snap to the playhead or other clip edges. Hold **Shift** to bypass snapping. Drag a clip edge to trim within the available source. Enable **Ripple** to shift following clips on the edited track after trimming or deleting. Enable **Sync** with Ripple to shift later clips on other unlocked tracks as well. A clip that starts before the edit boundary stays in place. If the shift would overlap a clip, the entire edit is rejected. **Link A/V** lets detached parts move, split, trim, delete, and change speed together. Turn it off to edit one part independently.

Import PNGs, JPEGs, and other Qt-readable stills onto any track. Put one on a higher track to overlay it on footage. **Title** puts editable text on an upper track at the playhead. Set the font, size, bold, italic, alignment, text color, and background opacity in the title dialog. Right-click a title to reopen that dialog. Right-click an overlay and choose **Image Size & Position** to adjust its duration and box as percentages of the canvas. Stills keep their aspect ratio by default. Enable stretching to fill the box. Transparent pixels show the footage underneath.

Select a still directly in the paused preview or on the timeline to reveal its handles. Drag inside the outline to move it, drag a corner to resize it, or drag the handle on the stem to rotate. Hold **Shift** to snap rotation to 15° or to keep the proportions of a stretched image while resizing. Each drag is one undo step. Press **Esc** during a drag to cancel it.

Press **I** and **O** at the first and last frames of a range. The **Range** menu can clear it or loop it during playback. Enable **Export marked range only** in the export dialog to render just the marked frames.

Right-click a media clip for **Speed**. Choose a constant rate from 0.25× to 4×. Slowing a clip needs enough space before the next clip. The sound follows the rate. Video clips also offer **Crop & Position** for edge crops, scale, and position. For a dissolve, right-click the first of two touching, unlinked video clips on the same track and choose **Crossfade to Next Clip**. The overlap shortens that track by the chosen duration. Removing the crossfade restores the overlap duration to the cut.

## Inspector and presets

Toggle the side inspector with its panel icon or **F4**. With a clip selected, its tabs show the applicable controls. **Motion** sets keyframes at the playhead for position, scale, rotation, and opacity. Timing diamonds appear on the clip. Choose a duration and strength, then apply a fade, slide, pop, zoom, or pan-and-zoom preset. The resulting keys can be edited, moved, or cleared. Interpolation options control the motion between each key and the next.

**Effects** has exposure, contrast, saturation, temperature, tint, blur, sharpen, and vignette. Warm, Cool, and Black & White presets set editable values. Bypass color or filter groups and individual filters without clearing their settings. **Text** has editable lower-thirds, centered titles, and end-card layouts. Use Motion to animate them.

**More → Framing Guides** shows 16:9, 9:16, or 1:1 guides. **Set Canvas to Guide** changes the project canvas while preserving its frame rate and clip timing. Use the clip crop and position controls to refine the framing.

## Editing shortcuts and captions

Ctrl-click clips to build a multi-selection. **Ctrl+C** copies the chosen clips within the editor, **Ctrl+V** pastes at the playhead, and **Ctrl+D** duplicates after the selection. Groups retain their relative positions and track spacing. Right-click a gap to remove it. **Shift+Left/Right** jumps between edits and **M** adds or renames a marker. Find named markers under **More → Jump to Marker**.

Drag any selected clip to move the entire group. The drop preserves time and track spacing and counts as one undo step. With **Link A/V** enabled, linked counterparts move with the selection. The drop is rejected if any member would overlap an unselected clip or land on a locked or unavailable track. Hold **Shift** to bypass snapping.

Drop files from Explorer onto a timeline track or use the folder button. Dropping uses the pointed-at frame. A file that would overlap an existing clip is skipped. **Replace Media** in a clip’s menu preserves its source trim, timeline position, and effects when the replacement has compatible streams and enough frames. **File → Open Recent** reopens projects. **Relink From Folder** searches subfolders and relinks only unique, compatible file names.

Use **More → Add Caption** for an editable caption or **Import SRT** to populate caption tracks. Overlapping cues use separate tracks. **Save SRT** writes their project timestamps and text. The export dialog can include the captions in the picture or leave them out for separate delivery.

## Sound and playback

Select a clip with audio to see the fade and gain handles. Drag the top handles horizontally to change fades, or drag the middle handle vertically to change gain. Right-click a track header for gain, pan, and ducking. Mark a narration track as **Dialogue or voiceover**, then enable **Duck under dialogue** on a music track. The music level follows the dialogue clip boundaries. The master meters indicate clipping and **More → Master Limiter** can cap peaks. Touching audio-only clips also support **Crossfade to Next Clip**.

**More → Record Voiceover** uses the default Windows microphone. Stop recording from the same menu to place a WAV on a voiceover track at the original playhead position. Saved projects keep WAV files in a `Recordings` folder alongside the project. Unsaved projects use the application’s local data folder.

**More → Preview Performance** enables timeline thumbnails and on-demand proxies. The editor keeps a bounded cache of paused frames. Proxies require FFmpeg and FFprobe. Use **Locate FFmpeg** if the executables are outside PATH or the application directory. Proxies affect playback and scrubbing, while exports always start from the original media.

## Delivery

The export dialog has built-in presets and can save custom ones. When compatible FFmpeg tools are available, **Tone-map HDR sources to SDR** converts PQ or HLG source footage to Rec.709 before editing effects and encoding. This can take extra time and temporary disk space. Standard export is 8-bit.

Choose **WAV** under **Export** for the stereo, 48 kHz, 32-bit floating-point timeline mix. Use the marked range checkbox to export just that section. **File → Export Current Frame as PNG** (**Ctrl+Shift+P**) saves the playhead frame at the project dimensions, with effects and captions. It renders from the original media, independent of preview quality, proxies, and editing guides.

## Code layout

- `TimelineProject` owns frame-based editing rules and project persistence. It has no MLT or widget dependencies.
- `TimelineWorkspace` coordinates widgets, selection, undo, playback, and background jobs.
- `TimelineRender` builds the common preview and export graph. It owns source probing, MLT frame callbacks, and compositing.
- `TimelineEffectDialogs` collects effect and title settings. `TimelineExport` collects export settings and owns the export job and output verification.
- `TimelineLook` defines frame-based motion and effects. `TimelineInspector`, `TimelineCaptions`, `TimelineMediaTools`, and `TimelineVoice` handle their respective UI and media tasks.

## Checks

Run the automated checks with `tests/run-checks.ps1 -QtRoot $qt -FfmpegBin $ffmpeg` after building the SDK. It generates short audio/video and HDR fixtures locally and runs the same scenarios in Debug and Release. The optional `-MediaAssets <directory>` suite uses the maintainers' fixture set. Each run keeps its outputs under `.build/checks`.

`tests/timeline-check` is a standalone Qt Core CMake test for frame boundaries and editing operations. `tests/engine-smoke` is a separate CMake check for the MLT runtime. It expects two 320×180, 25 fps clips at least 36 frames long, one solid red with 440 Hz audio and one solid blue with 880 Hz audio. Run its executable beside the SDK's runtime files with the two input paths followed by a new output MP4 path. Set `SDL_AUDIODRIVER=dummy` for an automated test without a sound device.

`tests/workspace-check` exercises the same workflow through Qt widgets. Set `QT_QPA_PLATFORM=offscreen` and `SDL_AUDIODRIVER=dummy`, then run it beside the SDK runtime with two 50-frame fixtures and a new export path. Run it in Debug as well as Release to catch Windows heap ownership errors.

Pass `features` as the fourth argument to exercise styled titles, track locking and picture visibility, speed, crop, crossfade, and marked range playback and export. Use the same red and blue fixtures as the engine check.

Pass `roadmap` as the fourth argument to check inspector changes, opacity compositing, SRT timing, and exports with and without caption burn-in. The check also exercises proxy creation when FFmpeg is available. `VIDEO_EDITOR_TEST_HDR` can point to a short 320×180 PQ or HLG fixture to exercise SDR export.

Pass `group-export` as the fourth argument to check group drag, undo and redo, PNG compositing, and full and marked-range WAV exports.

The same CMake folder builds `VideoEditorAssetCheck`. Run it beside the MLT runtime with `tests/test-assets` and a new writable output directory as its two arguments. It opens the actual main window offscreen, imports and previews the supplied media, checks project shortcuts and the track audio controls, and writes short mixed-format and UHD exports for inspection. It also checks canceled exports and rejection of invalid input. Use a fresh output directory for each run.

## License

VideoEditor source code is available under the [MIT License](LICENSE). The Windows downloads include libraries distributed under their own licenses. See [Third-party notices](THIRD_PARTY_NOTICES.md).
