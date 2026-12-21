# sound-tools

Tools for recording, naming and tagging sounds with the **Universal Category System (UCS)**, using REAPER and Soundminer.

## Contents

| Folder | File | Purpose |
|---|---|---|
| `reaper/` | `UCS_CSV_to_Regions_and_Render.lua` | Reads a UCS CSV and writes UCS tags into the REAPER region names (`Category=…;CatID=…;Explanations=…;`). Does not render. |
| `reaper/` | `UCS_Setup_Render_Metadata_Wildcards.lua` | Sets the project render metadata (iXML USER, BWF, INFO) to `$region(Tag)[;]` wildcards, so a normal render writes each region's own UCS metadata. |
| `reaper/` | `UCS_AutoTag_Claude.lua` | ReaImGui window: reads each region's track names (your sound description), asks Claude Code (`claude -p`, Claude subscription, no API key) for CatID, FX Name, Description and Keywords, lets you review/edit, then writes the region tags. Ships with `UCS_v8.2.1_CatIDs.tsv`. |
| `reaper/` | `SoundRef_Import_Reference_Video.lua` | Puts a reference video on the `VIDEO` track at 0 s (creates the track if missing) and saves the project. Driven by `sound_ref_capture.py`, or run by hand (asks for the file). |
| `reaper/` | `Batch_Clean_Unused_Audio.lua` | Batch version of *Clean current project directory* + *Remove selected files*: finds every `.rpp` under a folder and removes the audio files no project uses (Recycle Bin, move to `_Unused_Audio`, or delete). See [Batch clean unused audio](#batch-clean-unused-audio). |
| `reaper/` | `AudioSuite.lua` | Pro Tools AudioSuite-style window: preview, bypass and render a plugin on the selected items, or only on the time selection inside them, without splitting. See [AudioSuite](#audiosuite). |
| `reaper/` | `PitchContour_Transfer.lua` | Transfers the pitch, volume, low-pass, high-pass and 3-band EQ curves of a recorded voice to a robot / synthetic voice as editable envelopes. See [Pitch contour transfer](#pitch-contour-transfer). |
| `reaper/` | `Eclat_Reconstruct_highs_after_pitch_down.lua` | Éclat (work in progress): pitches the selected items down (varispeed) and rebuilds the missing highs with `eclat/eclat.py` (Python: numpy, scipy, soundfile), offline. The render lands on a new track (optionally as two layers: pitched sound + highs); the original is untouched. See [`eclat/README.md`](eclat/README.md). |
| `reaper/` | `Eclat_Bench.lua` | Éclat listening bench: from a 88.2 kHz+ recording with real ultrasound, builds the true reference and the Éclat versions in one item (one take each, blind option), then records ratings and measurements in a CSV. |
| `eclat/` | `eclat.py`, `bench.py`, `tests/` | Éclat engine (Python), listening bench and validation tests (ESC-50, and a 96 kHz recording with real ultrasound as ground truth). |
| `sound-ref-capture/` | `setup_gui.py` | Settings window for `sound_ref_capture.py` (`--setup`): template, projects folder, executables, OBS connection and scene. |
| `sound-ref-capture/` | `capture_ui.py` | Start window (object name, REAPER project path, Unreal window to capture) and always-on-top REC window with a Stop button and a global stop hotkey. |
| `sound-ref-capture/` | `SoundRef_Capture.bat` | Launcher for a Stream Deck **Open** action or a shortcut; the console stays open only on error. |
| `sound-ref-capture/` | `sound_ref_capture.py` | Python: records the Unreal window with OBS (obs-websocket), creates a REAPER project named after the object (from your template, or a new project), then opens it in REAPER with the video imported. See [Reference video capture](#reference-video-capture-obs--reaper). |
| `claude/agents/` | `ucs-librarian.md` | Claude Code agent: a UCS librarian with the house style (FX Name rules, descriptions, keywords, library examples). Used by the Auto-Tag script, and usable in any Claude Code session. |
| `claude/skills/ucs/` | `SKILL.md`, `scripts/` | Claude Code skill `/ucs`: the full UCS librarian (house style, library audit/sort, renaming rules, Soundminer remerge by RecID, REAPER workflow). Copy the folder to `%USERPROFILE%\.claude\skills\ucs`. |
| `ucs/` | `UCS_Tagging_Template.csv` | CSV template to fill in (`;` separator). |
| `ucs/` | `UCS_v8.2.1_Full_List.csv` | Official UCS v8.2.1 list (CatID reference). |

## Installation in REAPER (ReaPack)

1. In REAPER: **Extensions > ReaPack > Import repositories…**
2. Paste this URL:
   ```
   https://github.com/Jannots1/sound-tools/raw/main/index.xml
   ```
3. **Extensions > ReaPack > Browse packages**, search for "UCS", install.

Manual installation: **Actions > Show action list > New action > Load ReaScript…** and pick the `.lua` file.

## Workflow

The UCS data lives in the region names; REAPER's `$region(Tag)[;]` wildcards turn it into file names, folders and embedded metadata at render time.

### One-time setup (per project)

1. Run **UCS: set project render metadata to $region() wildcards**. It fills the iXML USER, BWF and INFO render metadata with wildcards (the Metadata dialog only allows one iXML USER field by hand).
2. Set the project **Author** (File > Project settings > Notes): it becomes the UCS CreatorID through `$author`.
3. In your render presets (e.g. one per sound type: ambiences, mono hits…), use this file name pattern and enable **Embed metadata**:
   ```
   $region(Category)[;]/$region(SubCategory)[;]/$region(CatID)[;]$region(UserCategory)[;]_$region(VendorCategory)[;]$region(Explanations)[;]_$author_$region(SourceID)[;]$region(UserData)[;]
   ```
   Result: `METAL/FRICTION/METLFric_Road Sign Gong Mallet Friction_Author Name.wav`

### Per session

1. Record, import and edit in REAPER; create one region per sound.
2. Fill in the UCS CSV (one row per region, in timeline order). See `ucs/UCS_Tagging_Template.csv`.
3. Run **UCS: CSV -> region name tags**. It writes the tags into the region names. Re-running it later updates the same regions (matched by `CatID_FXName`).
4. Render with your presets, as usual (render dialog or render queue). Re-renders keep their metadata, since it is stored in the project.
5. Import into Soundminer, check the field mapping, then **Embed**.

### Fastest path: Auto-Tag with Claude

Requirements: ReaImGui (ReaPack) and Claude Code installed and logged in with your Claude subscription (`npm install -g @anthropic-ai/claude-code`, then `claude` and `/login`).

1. Describe each sound in its **track name** (e.g. `mallet gong on road sign friction`), edit, create one region per sound.
2. Run **UCS: Auto-tag regions with Claude**, fill in the project defaults once (Location, Microphone, RecMedium, Designer, Library…), click **Analyze**.
3. Review and edit the proposals, click **Apply**: the tags are written into the region names.
4. Render with your `$region()` presets.

Sausages (several short items separated by silence) are detected and described as "Series of N variations".

**Multi-mic recordings** (one polyphonic file per region): tick **Tracks are microphones**. Track names then fill the region's Microphone field (e.g. `Rode NTG3, Lom Geofon, Lom MikroUsi`; child tracks named L/R/M/S use their parent folder name), and the sound description comes from the region name.

**Already named regions**: classic UCS names (`METLImpt_Metal Impact Hollow Deep_SJ_NONE`) or existing tags are sent to Claude as your intent: it keeps a valid CatID and improves the FX Name. Choose the description source (track names, region name, or both) in the options.

### The ucs-librarian agent

Copy `claude/agents/ucs-librarian.md` to `%USERPROFILE%\.claudegents\` (ReaPack cannot install it there). The Auto-Tag script then runs `claude -p --agent ucs-librarian`, so every proposal follows the same house style. Edit the file to change the style or add library examples; clear the "agent" setting in the script to run without it. In an interactive Claude Code session, ask for the `ucs-librarian` agent by name.

### Tags written into region names

| Tag | Used for | Soundminer field |
|---|---|---|
| `Category`, `SubCategory`, `CatID` | Folders, file name | Category, SubCategory, CatID, CategoryFull |
| `Explanations` | FX Name in the file name (Audiokinetic-style) | FXName |
| `UserCategory`, `VendorCategory`, `SourceID`, `UserData` | Optional file name parts; separators are stored in the values | — |
| `Description`, `Keywords`, `Notes` | Metadata | Description, Keywords, Notes |
| `Location`, `Microphone`, `Perspective`, `RecMedium` | Metadata | Location, Microphone, MicPerspective, RecMedium |
| `Library`, `Designer` | Metadata | Library, Designer |

Values cannot contain `;` or `=` (the script replaces them with `,` and `-`).

## Reference video capture (OBS → REAPER)

`sound-ref-capture/sound_ref_capture.py` automates starting the sound of a new Unreal object from its reference video:

1. A start window asks for the object name (prefilled from `--object`, `OBJECT_NAME` or the file written by the Unreal snippet at the end of the script) and shows the REAPER project that will be created. Forbidden Windows file name characters are replaced. Pick what to capture: an Unreal window (the script sets up the OBS scene `SoundRef - Unreal Window` with a Window Capture source, Windows 10 capture method, fitted to the canvas) or a whole OBS scene.
2. Records with OBS through obs-websocket v5. Stop with the always-on-top REC window, the global record/stop hotkey (**Ctrl+Alt+S** by default, works while Unreal has the focus; it also starts the recording from the start window) or in OBS itself. The previous OBS scene is restored afterwards. The global Desktop Audio is recorded.
3. Creates `<PROJECTS_DIR>/<Object>/` (timestamp suffix if the name exists). With a template, copies it (never modified) to `<Object>.RPP`. With no template, REAPER starts a new project (its own default project template applies) and it is saved as `<Object>.RPP`.
4. Opens REAPER with the project and `SoundRef_Import_Reference_Video.lua`, which puts the video on the video track at 0 s and saves. An empty track name means `VIDEO`; the track is created if missing.

### Quick start (for anyone with REAPER and OBS 28+)

No Python and no pip needed.

1. REAPER: **Extensions > ReaPack > Import repositories…**, paste `https://github.com/Jannots1/sound-tools/raw/main/index.xml`.
2. **Extensions > ReaPack > Browse packages**, search "SoundRef", install it. ReaPack puts everything in `%APPDATA%\REAPER\Scripts\sound-tools\Video\` and a sync updates it.
3. Run the action **SoundRef: Start capture** (Actions list; give it a shortcut or a toolbar button).
4. The first time, the settings window opens with what was found on the PC: `reaper.exe`, the REAPER projects folder, `obs64.exe` and the OBS WebSocket settings (read from OBS itself). If OBS says the WebSocket server is off, close OBS and click **Enable WebSocket in OBS**. Pick a template if you want one, then **Save**.

`SoundRef_Capture.exe` is not signed: Windows SmartScreen or the antivirus may ask once before running it (**More info > Run anyway**).

Details:

- OBS: no scene to create; the tool sets up the Unreal window capture itself. Any recording format REAPER reads works (MKV and MP4 tested). With **Read the WebSocket port and password from OBS** unchecked, enter the host, port and password by hand (**Tools > WebSocket Server Settings** in OBS).
- Settings window: **Settings…** in the start window, or `SoundRef_Capture.exe --setup` (it also opens on the first run). Changes made from the start window apply right away. Pick the template (optional), projects folder, `reaper.exe`, the scene used by the "whole OBS scene" choice (**Read OBS scenes** also tests the connection) and the record/stop hotkey. Settings are saved in `%APPDATA%\SoundRefCapture\config.json`, outside the repository, so updates keep them. A manually entered OBS password is stored there in plain text.
- The last run is logged in `%APPDATA%\SoundRefCapture\soundref.log`; the .exe also shows errors in a window.
- Launchers: `SoundRef_Capture.exe` (no Python needed), or `SoundRef_Capture.bat` / `python sound_ref_capture.py` with Python 3.10+ (standard library only). Without any window at start: `--object Door_Metal_Heavy --no-dialog`. Test without OBS: `--object Test --video D:\clip.mp4`. From a clone of this repository, the Python script uses `reaper/SoundRef_Import_Reference_Video.lua`.
- Building the .exe: `sound-ref-capture\build_exe.bat` (needs `py -3 -m pip install pyinstaller`); the result is uploaded as the `SoundRef_Capture.exe` asset of a GitHub release, which the ReaPack index points to.

### Stream Deck

Two buttons, with the built-in Stream Deck actions (no plugin needed):

1. **Launch**: *System > Open*, file `%APPDATA%\REAPER\Scripts\sound-tools\Video\SoundRef_Capture.exe` (installed by ReaPack; `SoundRef_Capture.bat` also works if Python is installed). Opens the start window.
2. **Record / Stop**: *System > Hotkey*, set to the record/stop hotkey (**Ctrl+Alt+S** by default). In the start window it presses **Start recording**; while recording it stops. A second press within 1 s of the start is ignored.

## Batch clean unused audio

`reaper/Batch_Clean_Unused_Audio.lua` (ReaPack: search "Batch") does what **File > Clean current project directory…** then **Remove selected files** do, for every project under a folder. REAPER's dialog cannot be driven by a script, so the script reads the `.rpp` files itself; the projects are not opened.

1. Pick the root folder (folder browser with js_ReaScriptAPI, otherwise type the path), the action (`recycle`, `move` or `delete`) and whether to include subfolders.
2. Every `.rpp` is read (`.rpp-bak` ignored). In each project folder, the script lists the audio files in the `.rpp` folder, its record path folders and the `Audio`, `Media`, `Audio Files` and `Recordings` subfolders.
3. A file is kept if any project references it by path, if its name appears in a `.rpp` of the same folder (several projects can share one folder), or if a project open in REAPER uses it (even unsaved).
4. The list and total size are shown in the ReaScript console; nothing is removed before you confirm. The `.reapeaks` files of removed audio go too.

`recycle` (default, Windows) sends the files to the Recycle Bin; `move` puts them in an `_Unused_Audio` folder in each project folder; `delete` is permanent. Only audio files are touched (no video, MIDI or project files).

## AudioSuite

`reaper/AudioSuite.lua` (ReaPack: search "AudioSuite") processes selected items offline through a plugin. Requires ReaImGui; js_ReaScriptAPI is needed to dock the panel under the plugin window.

1. Run the script and create the `AUDIOSUITE` track (hidden, saved with the project). Add a plugin with **FX chain...**, then **Open** its window: the panel docks under it.
2. Select the items. With **Time selection in item**, only the part inside the time selection is processed, with crossfades at its edges (**Edge fades**); **Entire item** ignores the time selection.
3. **Preview** loops the first selected item through the plugin; **BYPASS** compares with the dry sound. The gain slider only affects the preview.
4. **Render** prints the result on every selected item. All enabled plugins of the `AUDIOSUITE` track are applied, in chain order.

The processed take replaces the original one; tick **Keep original take** to keep both. **HANDLES** feeds the plugin extra source audio around the item. One undo reverts a render. Rendering a time selection also leaves an unused intermediate `render` file in the project media folder.

## Pitch contour transfer

Makes a robot voice follow the rises and falls of your own performance.

`reaper/PitchContour_Transfer.lua` measures pitch, volume, LPF, HPF and 3-band EQ curves on a reference item and writes them as envelopes on the target item(s). Requires ReaImGui, and FabFilter Pro-Q 4 for the filter and EQ curves.

### Installation

1. ReaPack: search "Pitch Contour" and install. Or by hand: **Actions > Show action list > New action > Load ReaScript…** and pick `PitchContour_Transfer.lua`.
2. ReaImGui: **Extensions > ReaPack > Browse packages**, "ReaImGui".

### Usage

1. Select the reference (your voice) and the target item(s) together and click **Transfer selected items**: it analyses them and writes the ticked curves (pitch, volume, low-pass, high-pass, 3-band EQ) on the targets. The reference is the item on the highest track, or the leftmost on the same track; it is never modified. To choose by hand, use **Reference = selected item** and **Target = selected item(s)**, then **Apply**.
2. Choose the **Alignment**: *Project time* (items already lined up; a transfer switches to *Item starts* if they do not overlap), *Item starts*, or *Fit speech start/end* (stretches the curve from the first to the last voiced sound).
3. Adjust the curve; the orange line is what will be written. **Relative** adds the reference intonation to the target's own pitch, **Absolute** gives the target the exact reference pitch.
4. Choose where the pitch goes and click **Apply**. Apply again after any change: the ticked curves are replaced. One undo reverts it.
   - **Take pitch envelope**: no plugin needed. Its range is a REAPER preference (*pitch envelope range*); the script warns when the curve is clipped.
   - **Plugin parameter**: pick the plugin and the parameter. The range is read from the values the plugin displays.

| Plugin | Parameter | Range |
|---|---|---|
| Little AlterBoy (Soundtoys) | `Pitch`, with `ShiftMode` on Transpose | ±12 st |
| SoundShifter Pitch (Waves) | `Pitch` (not `PitchSemitones`, which moves in steps) | ±12 st, displayed as a ratio |
| ReaPitch (Cockos) | `1: Shift (full range)` | ±24 st |
| kHs Pitch Shifter (Kilohearts) | `Pitch` | ±24 st |
| UltraPitch Shift (Waves) | `Pitch`: displays interval names, so use **Unit = Manual range**, -12 / +12 | ±12 st |

Names come from the versions installed in December 2026; other versions may differ.

**Pitch detection**: *Automatic range* finds the range each voice really uses, between *Lowest pitch* and *Highest pitch*, and searches only there; turn it off if an extreme rise or fall is missed. *Smoothing* is the main cost in accuracy: 10 ms keeps vibrato, higher values flatten it.

**Volume** goes to the take volume envelope. *Add to the target's dynamics* keeps the target's own level changes, *Replace them* cancels them first. The target's average level does not follow the reference, only the movement does.

**Low-pass / High-pass** go to a FabFilter Pro-Q 4 named *Contour Filters* (Low Cut and High Cut, 12 dB/oct, zero latency), added at the end of the target track's FX chain. Pro-Q 4 is required for these curves and the EQ only. A *Contour Filters* ReaEQ written by an earlier version is converted at the next transfer. A recording contains no filter curve to read, so the script looks, at each moment, for the 12 dB/oct filters that bring the spectrum of the target closest to the reference. The result follows a muffled, distant or thin sound, but also vowels and consonants: limit it with *Low-pass never below*, *High-pass never above*, *Amount* and *Smoothing*.

**3-band EQ** works like a dynamic EQ driven by the reference: three bells of the same Pro-Q 4 stay at fixed frequencies (250, 1000 and 4000 Hz by default) and only their gain moves, within the *range* set for each band. It corrects what the low-pass and high-pass cannot; it follows the overall tone, not fine details.

**Compare with the target's** (filters and EQ): *same moment* when both say the same line with the same rhythm, *average tone* for different lines or rhythms.

Unticking a curve leaves the envelope already written in place: delete it, or undo.

### Limits

- **One voice at a time**: music, reverb, crowds or overlapping voices give wrong pitches. Analyse the dry recording.
- **The robot needs a pitch**: whispers, noise and heavy ring modulation or distortion cannot be shifted cleanly. Apply the pitch first, the robot effects after.
- **Timing is not matched word by word**: if the robot says the line with another rhythm, line it up with stretch markers first, or split it and work phrase by phrase.
- Little AlterBoy, élastique and ReaPitch do not react at the same speed (about 20 ms early to 20 ms late): correct with **Curve timing**.

## Éclat (beta): rebuild the highs after a pitch-down

`reaper/Eclat_Reconstruct_highs_after_pitch_down.lua` pitches the selected items down (varispeed) and
rebuilds the high end that the pitch-down empties, offline, with `eclat/eclat.py`. The source item
and file are untouched; the render lands on new tracks below. `reaper/Eclat_Bench.lua` is a blind
listening bench against a true reference (needs a 88.2 kHz+ recording with real ultrasound).
Details, method and measurements: [`eclat/README.md`](eclat/README.md).

### Installation
1. ReaPack: search "Eclat" and install. Both actions and the two Python files land in
   `Scripts/sound-tools/Pitch/`.
2. Python 3 must be installed (python.org, or Homebrew on Mac). On first run the main script finds
   it and offers to install `numpy`, `scipy` and `soundfile`.
3. Run "Eclat_Reconstruct_highs_after_pitch_down" once before the bench: it sets up Python for both.

Beta: settings and defaults may still change after listening tests.

## Credits

The UCS list belongs to the [Universal Category System](https://universalcategorysystem.com) project (Tim Nielsen, Justin Drury, Kai Paquin and contributors) and is freely distributed. It is included here for reference.
