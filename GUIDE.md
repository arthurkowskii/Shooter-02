# Shooter 02 Guide

**v0.2.0 · Windows x64 · VST3 and standalone**

Shooter 02 is a personal JUCE instrument for building weapon sounds from four independent layers. Start with a full patch, swap individual layers, then trigger the result with MIDI or export it as a mix and stems.

![Shooter 02 standalone interface](Shooter-02.png)

## Install or update

1. Save your session and close REAPER and Shooter 02. Run `Shooter-02-Setup-0.2.0.exe`. The installer is unsigned and installs for the current Windows user.
2. On a new machine, extract the private `Shooter-02-Factory.zip` into `%APPDATA%\SKII\Shooter 02\`. You should see `Samples` and `Presets` directly inside that folder. Skip existing files when merging into a working library.
3. Open the standalone app or rescan `%LOCALAPPDATA%\Programs\Common\VST3` in your host. Select **Protocol - Tesla Revolver** in the top bar and press **FIRE**.

The GitHub setup includes the browser catalog, 64 factory sub-presets, 407 edited Hollywood clips and three bullet passes (Craig Smith / USC, CC0). Factory V2 supplies 6,162 WAVs and 19 full patches separately. The local `-Private.exe` installer also includes 80 acoustic reflections derived from those recordings. Use that installer on an authorized machine to get the full Tail selection. Either setup preserves existing audio and sub-presets and leaves full patches alone.

To move an existing setup, copy the entire `%APPDATA%\SKII\Shooter 02\` folder, including legacy sample folders. Paths inside `Samples` are relative. Audio chosen elsewhere stays linked to its external location. Keep a backup before moving or merging libraries. Neither Soundly nor a `Z:` drive is needed for the portable library.

## Build a patch

**Onset**, **Body**, **Thump** and **Tail** each have four banks with up to five clips per bank. Banks advance in order. **RND** or burst playback shuffles clips. **TRIM** skips leading silence using an 8% peak threshold and 1 ms of pre-roll.

Each layer has mute, solo, level, pan, offset, drive, high-pass and low-pass filters, and a reverb send. Onset, Body and Thump each have a sine/FM synth with pitch sweep and decay. In **Tail**, use **LOAD IR** or drop a WAV, AIFF or FLAC impulse response onto the convolution area. Raise a layer's **REVERB** send to feed it. **DUCK** sets how much Body and Thump can reduce Tail and its reverb, from 0 (off) to 24 dB.

Each bank offers level, speed, pitch and gain variation, attack, fade/release, pitch bend amount and time, start/end percentage, mute, and solo. All of this is exposed through JUCE parameters and saved in host state.

### Two preset bars

| Controls | Scope | Location under `%APPDATA%\SKII\Shooter 02` |
| --- | --- | --- |
| Top bar | Entire instrument, including global settings | `Presets\*.krz` |
| Below the layer tabs | Selected layer only | `Subpresets\<layer>\*.krzl` |

For example, load **Protocol - Tesla Revolver** at the top. Select **Body**, then choose **Field - AK47** in the second bar. Use the arrows to audition alternatives with **FIRE**. **SAVE** in the second bar stores the four playlists, clip edits, bank settings and channel processing, plus synth settings or Tail's IR and ducking. Save inside the proposed layer folder. **INIT** in that bar resets only this layer. Mixer mute/solo stays in place; bank mute/solo follows the sub-preset.

Use the **top SAVE** to keep the combination under a new name. Full patches and host sessions contain their own layer settings and retain the audio references. They still work if you remove a `.krzl` file. **REFRESH** rereads the preset lists. A sub-preset with a missing sample or IR leaves the current layer in place.

### Find and edit sounds

**LIBRARY** scans `Samples`. Select tags and choose **MATCH ALL** for an intersection or **MATCH ANY** for a union. Search words narrow either result. Hover a row for its tags and path. Try `tail rifle`, `thump AK-74`, `retro ricochet` or `far suppressed`.

- **TAIL** combines isolated **ACOUSTIC** decays and **DESIGNED** tails. **IR** is separate. A complete shot with audible reverb belongs with the shots.
- **RETRO** refers to Hollywood gun effects from the 1930s and 1940s. **8-BIT** covers arcade sounds.
- Tags describe possible uses. Any sample can play in any layer. The catalog combines signal measurements with filenames and metadata. Classification is automated and can be imperfect.
- The main library hides duplicate waveforms when the preferred copy is present. Both files remain available to old patches. **FOLDER...** scans a custom folder recursively; uncataloged files use filename matching.

Click to preview, double-click to add to the selected bank, or drag onto a bank. Use **...** to preview, reorder, replace, relink or remove clips. The bank arrows select the clip to edit. Drag the lower waveform handles for boundaries and the upper ones for fades. Hold **Shift** for fine adjustment, double-click a handle to reset it, or double-click **IN / FI / FO / OUT** for sample values. **OUT** is exclusive. Edits leave the WAV untouched.

### Playing it

MIDI notes are fixed:

| Note | Trigger |
| --- | --- |
| 60 | All layers |
| 61 | Onset |
| 62 | Body |
| 63 | Thump |
| 64 | Tail |

Velocity scales the triggered voices. **Charge** delays Body, Thump, and Tail when note 60 triggers the full stack; the Onset layer is not delayed by Charge. Individual layer notes 61–64 use their layer offset but not the global Charge time. **Burst** latches the held note and retriggers it at the fire-rate interval; note-off releases the latch. Jitter is applied per event. The on-screen **FIRE** button triggers note 60 and respects Burst; **BURST** toggles the latch mode, and the RPM, Jitter, and Charge knobs are live.

### Audio outputs

The plug-in exposes a stereo Master and four optional stereo layer buses. The convolution return goes to Tail and Master. The master fader affects the mix only. Monitor either the mix or the routed layers to avoid doubling the signal.

### WAV export

**EXPORT** renders one or five takes as 32-bit stereo WAVs at the host sample rate. Choose the mix alone or the mix plus four stems. Each take triggers note 60 for half a second and lets the tails decay, with a 120-second limit. Check external files and the IR before exporting. Missing bank audio blocks export. A missing IR can leave the mix dry.

## Factory and Protocol presets

Factory V2 contains the following full presets:

- **Field** (7): AK47, M4, Winchester, Dragunov, MP5, Beretta Stairwell, Pump Action.
- **SciFi** (2): Arc Handgun, Charged Sniper.
- **Protocol** (10): Tesla Revolver, Voltaic Rifle, Arc Shotgun, Induction SMG, Coil Cannon, Capacitor Overload, Battery Depletion, Capacitor Reload, Overheat Vent, Electrical Malfunction. These combine Arthur's original `FOLEY_SKII` EMF recordings with Krotos real/sci-fi weapon material and local Soundly exports.

## Personal use and licensing

Keep this repository and its packages private. Do not redistribute the Factory archive, the private installer, Soundly or Krotos recordings, extracted reflections or personal presets. No open-source license has been chosen for this repository.

## Building

Requirements: Windows x64, Visual Studio 2022 with the C++ desktop workload, CMake 3.22 or newer, Git, and internet access on the first configure to let CMake fetch JUCE 8.0.10.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 6
```

Artifacts are written under `build\Shooter02_artefacts\Release\`:

- `Standalone\Shooter 02.exe`
- `VST3\Shooter 02.vst3`

For REAPER or another host, copy the `Shooter 02.vst3` bundle into a folder that the host scans (this working copy is installed under `%LOCALAPPDATA%\Programs\Common\VST3\Shooter 02.vst3`). Only Windows VST3 and Standalone targets are configured; VST2, AU, and AAX are not built.

### Windows installer

Packaging requires Inno Setup 6, Python with NumPy and SoundFile, the installed library, `dist\Shooter-02-Factory.zip` and the curated USC files in `build\RetroFinal` and `build\USC\03_PROJECTILES\Bullet Passbys`. These inputs stay outside Git.

```powershell
python Catalog.py
python Catalog.py --factory
& "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe" Shooter02.iss
```

`Catalog.py` measures WAVs offline, caches results in `build\measurements.json`, writes `build\Catalog.tsv` and extracts new files under `build\Shooter Reflections`. `--factory` stages unique layers from the 19 archived factory patches into `build\Installer\Subpresets`. It does not read the user's patch collection.

The default setup goes to `dist\Shooter-02-Setup-0.2.0.exe`. Add `/DPrivateLibrary` before `Shooter02.iss` for the local `-Private.exe` build. Both install the standalone, guide and screenshot under `%LOCALAPPDATA%\Programs\Shooter 02` and the VST3 under `%LOCALAPPDATA%\Programs\Common\VST3`.

`Bundle.py` and `Presets.py` are separate authoring tools that need the original sources (`SKII_BANKS`, default `Z:\SKII BANKS`). Running `Bundle.py` rebuilds the private ZIP. Running `Presets.py` without `--bundle` writes directly into the installed preset directory. Neither command is needed to update Shooter.
