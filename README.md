# Shooter 02

Shooter 02 is a personal four-layer weapon sound design instrument for Windows, built with JUCE as a VST3 plug-in and standalone application. It follows the layering and performance workflow of Krotos Weaponiser (Onset, Body, Thump, Tail, banks, variants, burst fire, charge) without attempting visual or sonic parity. It is not affiliated with Krotos.

The project is a working v0.1.0 prototype used for Arthur's own sound design work. It is not a production-ready or publicly distributable product.

![Shooter 02 standalone interface](Shooter-02.png)

## What it does

Four layers — **Onset**, **Body**, **Thump**, and **Tail** — play together from one trigger. Each layer has four banks, so the instrument holds 16 banks with up to five samples each. Banks advance through their clips in order, or pick randomly when **RND** is enabled. **TRIM** starts playback at the detected onset instead of the file start (detected at 8% of peak, less 1 ms).

Each layer has mute, solo, level, pan, timing offset, tanh drive, a one-pole low-pass filter, and a reverb send. Onset, Body, and Thump also have a pitched sine/FM synth layer with base frequency, pitch sweep, decay length, FM depth, and FM ratio. The Tail layer adds no synth; it provides a convolution reverb loaded from a user-supplied impulse response in WAV, AIFF, or FLAC. The reverb is fed by the layer sends and is mixed back only into the Tail layer bus and the master.

Each bank offers level, speed, pitch and gain variation, attack, fade/release, pitch bend amount and time, start/end percentage, mute, and solo. All of this is exposed through JUCE parameters and saved in host state.

The master section contains master level, fire rate (RPM), timing jitter, charge time, and Burst.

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

The plug-in exposes a stereo Master output plus four optional stereo auxiliary buses: Onset, Body, Thump, and Tail. The dry master mix always plays; each layer is also sent to its matching bus when that bus is enabled. Convolution reverb returns into the Tail bus and the master. In hosts that only expose the stereo master, the auxiliary buses remain silent and the master mix is unchanged.

### WAV export

**EXPORT** renders the current patch offline at the host sample rate as 32-bit WAV files: either the stereo mix alone or the mix plus four stereo layer files, with one take or five takes. Export triggers note 60, sends note-off after 0.5 seconds, and stops after tails fall silent (with a 120-second safety limit). Output file names are based on the patch title. Export uses the patch's absolute sample and impulse-response paths, so everything must still resolve when the export starts. This is offline bounce, not live recording.

### Presets and sample browser

Patches are XML files with the `.krz` extension, stored in `%APPDATA%\SKII\Shooter 02\Presets` and loaded into the header preset selector. **SAVE** writes the current patch (parameters, sample paths, IR path, title) there, **REFRESH** reloads the list, **INIT** restores default parameters, and `<` / `>` step through patches. **ADD TO BANK** adds the selected browser sample to the selected bank. Missing sample files are kept in the patch as empty clips so they can be relinked with **... → Relink**.

The left browser scans `Z:\SKII BANKS\FOLEY-OUT\PACKS\KROTOS` recursively when **LIBRARY** is pressed; in that case it also adds flat WAV files from `Z:\SKII BANKS\FOLEY-OUT\PACKS\SOUNDLY` and `Z:\SKII BANKS\FOLEY_SKII`. **FOLDER...** scans another directory recursively. Browse supports name search, path-substring tags, click-to-preview, double-click to add, drag-and-drop onto a bank, and dropping files or folders from Explorer onto the window (or onto the Tail convolution area for an IR). These paths are currently hard-coded for Arthur's `Z:` drive.

## Factory and Protocol presets

`Presets.py` generates 19 `.krz` presets into `%APPDATA%\SKII\Shooter 02\Presets` from locally installed recordings:

- **Field** (7): AK47, M4, Winchester, Dragunov, MP5, Beretta Stairwell, Pump Action.
- **SciFi** (2): Arc Handgun, Charged Sniper.
- **Protocol** (10): Tesla Revolver, Voltaic Rifle, Arc Shotgun, Induction SMG, Coil Cannon, Capacitor Overload, Battery Depletion, Capacitor Reload, Overheat Vent, Electrical Malfunction. These combine Arthur's original `FOLEY_SKII` EMF recordings with Krotos real/sci-fi weapon material and local Soundly exports.

## Personal use and licensing

Shooter 02 is a personal tool. It does not bundle audio: presets reference local paths under `Z:\SKII BANKS` and the `Presets.py` script expects those libraries to exist. Do not redistribute the Soundly exports, Krotos source libraries, or preset packages referencing them. Soundly is licensed for production use but not for standalone sample redistribution or repackaging. No open-source license has been chosen for this repository; treat it as private and ask before reusing it.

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

With Inno Setup 6 installed and the Release artifacts built, compile `Shooter02.iss`:

```powershell
& "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe" Shooter02.iss
```

The per-user x64 installer is written to `dist\Shooter-02-Setup-0.1.0.exe`. It installs the standalone app and README under `%LOCALAPPDATA%\Programs\Shooter 02`, the VST3 bundle under `%LOCALAPPDATA%\Programs\Common\VST3\Shooter 02.vst3`, and creates Start Menu and optional desktop shortcuts. It bundles no samples or presets. The installer is unsigned.

Regenerate presets after the sample libraries are mounted:

```powershell
py -3.13 Presets.py
```

The script edits `%APPDATA%\SKII\Shooter 02\Presets` and fails loudly if a sample pattern does not match 1–5 files.

## Verification status and limits

Verified during development:

- Release standalone and VST3 builds compile with JUCE 8.0.10.
- All 19 generated presets load, produce audio, and survive state recall in the standalone harness; render sweeps passed at 44.1, 48, and 96 kHz.
- Standalone GUI launches and was inspected through automation/screenshots.
- Offline export was checked with a mix plus four stereo stems; summed stems matched the mix to within floating-point error.

Known limits:

- The VST3 has not yet been validated inside a real REAPER session.
- There is no automated test suite, CI, installer, or bundled demo content.
- The original Weaponiser effect suite is not implemented. Current processing is limited to per-layer drive, low-pass filtering, synth, timing offsets, and one convolution reverb.
- Sample paths and browser roots are absolute and Windows-specific.
- UI interaction handlers for waveform dragging, timeline dragging, and synth curve handles exist but have not been exhaustively exercised.
