# SA.AmbientRadio

An independent port of III.AmbientRadio for **GTA San Andreas classic PC 1.0 US**.
Uses the installed game's own radio streams, or user-supplied audio files, on a
shared continuous broadcast clock. Nearby occupied, running civilian vehicles
emit their configured station, and tuning in does not restart the broadcast.

**Integration build:** the archive/config/IMA logic is covered by
regression tests. Actual gameplay, all menu resolutions and compatibility with
other ASIs still require in-game validation on the target executable. This is
not a port for the Definitive Edition, Steam executable or mobile versions.

## Installation

1. Open the [Actions tab](https://github.com/Banemanz/SA.AmbientRadio/actions)
   and download the Win32 artifact of a successful build. Extract it once;
   the ASI and DLL are directly inside the artifact.
2. With the game closed, remove the old `SA.AmbientRadio.asi` (check root,
   scripts and ModLoader). Put **`SAAmbientRadio.asi` and `bass2.dll` together
   next to `gta_sa.exe`** for the initial test. The plain ASI filename and root
   placement avoid loader discovery ambiguity. Keep your existing ASI loader
   and other mods' `bass.dll` untouched. Do not install two AmbientRadio ASIs.
3. Launch the game. The mod creates `scripts/SA.AmbientRadio.ini` if absent;
   it never overwrites an existing INI. Leave the original `audio/CONFIG`
   and `audio/streams` files in place.
4. Check `scripts/SA.AmbientRadio.log`. The v3 PE entry writes a marker before
   C++/Plugin-SDK initialization, even before BASS is located or game hooks
   are installed. Additional bootstrap markers are beside the ASI and at
   `%TEMP%\SA.AmbientRadio.bootstrap.log`.
5. If no fresh markers appear, put the included `SA.RadioProbe.exe` next to
   `gta_sa.exe` and run it **while the game is open**. Its read-only module
   snapshot reports whether the running process loaded AmbientRadio, the
   actual paths and architecture of the files, and the ASI loader modules.
   Share `SA.RadioProbe.log` and any boot/main logs. If the ASI isn't mapped,
   its code cannot execute; investigate loader configuration/discovery rather
   than BASS or radio hooks. The probe never injects or modifies the game.

The mod never writes or extracts game audio, and no Rockstar assets are shipped.
Native radio remains available if BASS initialization or hook validation fails.

## Configuration

The generated INI includes the eleven regular SA radio stations. Each
`SA:<id>` source points to the original archive track table, not a single
GTA III-style WAV. The labels can be changed freely:

```ini
[STATIONS]
Playback FM | SA:1
K Rose | SA:2
Country Road | SA:3
Independent FM | audio/independent.wav
```

The above is an illustrative excerpt, not the full default list. Keep all desired
stock entries and append additional stations. Relative custom file paths are
resolved from the game directory first, then the `scripts` directory. BASS supports common loose formats
including Ogg Vorbis, MP3 and PCM WAV; the inherited IMA ADPCM WAV reader exposes
a seekable PCM stream and ignores demonstrably invalid WAV fact lengths.
The stock archive slots are 1–11. A loose stream replacing a stock line in its
original position takes that slot; an appended custom station uses a safe proxy
native ID, never an out-of-range station index.

| Setting | Default | Behavior |
|---|---:|---|
| AmbientRadio | 1 | External radios in nearby civilian vehicles |
| PlayerRadio | 1 | Player vehicle continuous radio and station cycling |
| PauseMenuRadio | 1 | Audio Setup custom selection, logos and preview |
| RadioIconHud | 0 | Show loaded logo instead of tuning text |
| MenuRadioUniformHighlight | 1 | Full-color selected and unselected logos |
| MenuRadioSelectionSquare | 1 | White square in uniform mode; independent toggle |
| RadioAutoTune | 1 | Prefer the native current station when entering new vehicles |
| ScriptIntegration | 1 | Observe the two verified native SCM retune call sites |
| RadioIconScale | 0.10 | HUD icon height relative to screen |
| RadioIconY | 0.05 | HUD icon top position relative to screen |
| AmbientRadioDistance | 24 | Maximum distance in world units |
| FullVolumeDistance | 5 | Distance at full ambient gain |
| AmbientRadioVolume | 0.8 | Ambient gain multiplier |
| InsideVehicleVolume | 0.45 | Nearby emitter gain from inside a vehicle |
| MaxAmbientCars | 6 | Nearest emitter cap (0–16) |

With uniform highlighting off, all unselected logos (including custom PNGs)
are red-tinted, the selected logo is full color, and there is no square.
With it on, set `MenuRadioSelectionSquare=0` if no square is wanted.
SA uses a single stock row of 12 logos; the expanded menu adds a second row
and pages further entries using the normal left/right radio selection inputs.

### Icons and vehicle assignment

Place PNG files under `scripts/SA.AmbientRadio/icons/`. Default lookups use
the configured station name with punctuation/spaces removed, e.g.
`playbackfm.png`, `krose.png`, `csr1039.png`, `mastersounds983.png`.
Explicit mappings override that:

```ini
[STATIONICONS]
Independent FM | independent_logo

[VEHICLES]
400 | Independent FM

[NORADIO]
401

[STARTOFFSET]
Independent FM | 90
```

Vehicle keys are numeric SA model IDs. Offsets are signed seconds and are
wrapped across the entire station timeline. A renamed native station keeps its
native source and logo fallback; a new station with no PNG displays its name.
These examples are not inserted into the generated INI.

## What is SA-specific?

- Native Ogg streams live in multiple encrypted archives, indexed by
  `STRMPAKS.DAT` and `TRAKLKUP.DAT`. Bounded virtual BASS files decrypt only
  the current requested byte range and preserve seeks.
- Original per-station music IDs and intro/outro ranges are read from the
  1.0 US native radio tables. For continuous broadcasting this build uses a
  deterministic sequence of the original tracks and first available intro/outro
  variants, rather than emulating the native DJ, random ad and mission-dependent
  selection rules. WCTR is included; User Tracks and emergency/special vehicle
  audio remain native. This is a deliberate first-port limitation.
- The classic 1.0 US address layout is validated with multiple CALL anchors,
  even when the executable entry fingerprint has been modified. Audio service
  hooks chain existing executable CALL targets; other integration groups are
  checked separately against expected original targets before patching. A
  pause-menu or HUD conflict does not disable ambient playback. Player/menu
  replacements remain disabled if safe native volume suppression is unavailable. The only native audio volume interception is
  the radio-track manager's own channel update; cutscene and ambience radio
  overrides retain priority. Missing or failed streams do not silence native
  playback. Custom selection is remembered per vehicle reference and transferred from Audio Setup during the session; the native settings file retains
  only valid stock/proxy values.
- Native mouse input can still change stock preferences; custom stations are
  selected through the normal radio cycling input. Custom logo mouse hit-testing
  is not implemented. Test interaction with wide-screen and frontend ASIs.

## Build

Required: VS 2022, Win32, v143, Windows SDK, Plugin-SDK pinned to
`624a6a49265fd7a6fc63bda1611013ceabeacb8a` (October 25, 2025).
Build `plugin_sa` first, set `PLUGIN_SDK_DIR`, then:

```bat
msbuild SAAmbientRadio.vcxproj /m /p:Configuration="Release GTASA" /p:Platform=Win32
```

Output: `bin/GTASA/Release/SAAmbientRadio.asi`. Actions automatically runs
the synthetic archive/timeline/INI tests, IMA decoder and real BASS loop tests,
builds the pinned SDK and plugin, verifies the actual ASI has no BASS DLL import,
checks the exact InitializeASI export, and loads the actual ASI in synthetic
Win32 executables using explicit and legacy loader paths, delayed game-layout
availability, and the private BASS DLL. The artifact ships the ASI, bass2.dll,
read-only probe, example INI and this README directly (not a nested ZIP). No game install is needed to build.

Linux portable regressions:

```sh
g++ -std=c++17 -Wall -Wextra -Werror tests/test_radio.cpp -o /tmp/sa-radio && /tmp/sa-radio
g++ -std=c++17 -Wall -Wextra -Werror tests/test_ima.cpp -o /tmp/sa-ima && /tmp/sa-ima
```

See [the handoff](new%20chat/HANDOFF.md) for symbol verification, design details,
limitations and the in-game smoke-test checklist.
