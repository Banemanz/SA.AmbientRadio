# SA.AmbientRadio — first port handoff

## Provenance and scope

Independent SA repository; III reference read at
`2c57f0fc6338adb37faf1e7879e802898678cb2b`. Do not change III when working on
this port. Plugin-SDK pinned to `624a6a49265fd7a6fc63bda1611013ceabeacb8a`.
SA symbols from user-provided SA IDB dump and function list, classic 1.0 US
Hoodlum. Compatible Compact is gated by the same actual CALL targets.

## Verified native integration points

| Location | Original target | Meaning |
|---|---|---|
| 4EA258 | 4D8870 | CAEAudioHardware::SetChannelVolume from radio volume calculation only |
| 4EB72A | 5405B0 | CPad::NextStationJustUp |
| 4EB753 | 5405E0 | CPad::LastStationJustUp |
| 53E7BC, 53E98B, 576C22, 576F3D | 507750 | CAudioEngine::Service (game and frontend) |
| 5771AD | 573A00 | CMenuManager::ScrollRadioStations |
| 579538 | 5746F0 | CMenuManager::PrintRadioStationList |
| 579DCC | 507000 | CAudioEngine::GetRadioStationName |
| 53E4FA | 507030 | CAudioEngine::DisplayRadioStationName |
| 47BEDE, 489BA2 | 507E10 | SCM retune call sites, original retained |

Other native addresses: 507040 actual signed station getter (SDK wrapper
incorrectly instantiates a bool return), 507150 cutscene status, 507270
ambience override. Native station preference is +0x52. Screen dimensions
C17044/C17048. Vehicle audio settings radio ID +0x1A and radio type +0x1B.
Civilian type 0, emergency 3, disabled -1. Native ID 0 emergency,
1–11 regular, 12 User Tracks, 13 off. Do not send virtual indices to native.

Native track loader 4E0C50 / 4E0D20: STRMPAKS records 16 bytes; TRAKLKUP
records 12 bytes (pak byte +0, offset +4, length +8). Actual file position
offset+0x1F84; encrypted byte key initialized at 4F1750 then transformed at
4F17D0; XOR index uses absolute physical byte position. Original track count
table 8C9010, song table 8C9040, intro 8C9610 and outro 8CA1B0 (31 entries per
station; intro/outro pairs). Sentinel 1922.

## Layout

- Archive.h: validated, bounded and seekable archive index/reader.
- Config.h / Timeline.h: portable parser, clean INI, continuous timeline,
  signed wrap and cycle.
- ImaWave.h / RadioStream.h: inherited III IMA ADPCM fixes, virtual PCM and
  full-duration BASS loop procedures.
- Audio.h: unique BASS handle ownership, worker queue, cancellable requests,
  catalog, per-channel generation via cancellation tickets, async seek to
  current time after open.
- BassApi.h: explicit private bass2.dll loader, ABI and export checks. No static BASS import.
- Main.cpp: verified independent CALL hook groups, pool-ref-based emitters, player and
  frontend/HUD integration, native fallbacks, logo cache and rendering.
- Build: Win32 GitHub Actions runner, SDK pin, synthetic regression tests and
  BASS decode test; output ASI and DLL in ZIP.

## Design decisions / further work

No audio assets shipped. No changes to native station table size or save
format. Native audio remains active but its radio channel is attenuated
when a replacement is playing; this incurs duplicate native decoding and
may retain short native tuning effects. Native DJ/advert/mission-sensitive
broadcast scheduling is not yet recreated; the schedule is deterministic.
The additional station page is controlled through the stock radio option's
left/right input, not custom mouse hit-testing. Per-session custom selection is tracked by pool reference and propagated from Audio Setup; it is not part of native saved settings. User Tracks/emergency/special audio stay
native. Other ASIs that redirect optional CALL groups no longer stop the
entire mod. The corresponding feature is left native where its group cannot be
installed; existing audio service CALLs are chained after layout verification.
No game executable or real audio banks were available for live validation.

## Test checklist for the next session

1. Confirm log has 11 nonempty native playlists; verify music from each
   native archive, especially WCTR, and seek at intro/outro boundary.
2. Walk past occupied NPC vehicles; test distance/pan, player enters/exits,
   parked vehicles, driver death, pool reuse, special radio and emergency.
3. Test hot switching/vehicle changes, controller/wheel keyboard cycling,
   native User Tracks and off; check cutscenes, ambience overrides, replay,
   script retunes, pause transitions and restore defaults.
4. Rename a stock station, append two custom stations with PNGs, confirm name,
   preview, second row, additional page and HUD. Toggle both highlight options
   independently. Check 4:3, 16:9 and frontend mods.
5. Exercise long IMA ADPCM mono/stereo tracks at EOF and invalid fact headers.
   Confirm clock remains aligned after detuning, pause, or re-entering car.
6. Verify missing/corrupt archive, BASS initialization failures and
   hook conflict fallback. Check logs and engine volume restoration.
7. Profile initial catalog loading, rapid retunes and CPU. Consider
   mission-aware playlists, vehicle selection persistence, mouse hit-testing
   and native scripted tune observation after baseline runtime validation.

Portable Linux tests passed. The Windows workflow is the authoritative
Win32 compile and BASS runtime check; gameplay requires a genuine SA install.


## Startup diagnostics / private runtime revision

Reported symptom: no INI, log or audible behavior on first public SA build.
Original silent paths were the hard-linked bass.dll import, early SDK version
return and dependence on RenderWare init; a single unrelated hook conflict
also aborted all features. The revised ASI:

- Has no static BASS import. Resolve the pinned BASS 2.4 exports from
  `bass2.dll` at ASI directory, scripts, then game root; no shared bass.dll
  fallback. Check ABI and log each failed Win32 path/error.
- Writes attach log and default INI before executable layout validation.
  Uses expected data ranges and 13 original CALL anchors, allowing a modified
  0x401000 fingerprint when enough independent anchors match.
- Hooks each audio service CALL independently, preserving an existing
  executable destination; first native audio service boots audio on the
  game thread even if RenderWare init has already happened.
- Separates volume, station inputs, menu, HUD and SCM hook groups. Ambient
  emitters remain usable when an unrelated menu/HUD hook is preoccupied.
- Uses the SDK-verified 0x53D910 shutdown CALL (CGame::ShutdownRenderWare,
  original 0x53BB80) to stop streams/worker and unload the private library
  outside the loader lock. Process-lifetime holders avoid worker joins from
  CRT static destruction on abnormal exit.
- The Windows workflow checks PE dependencies, exercises the renamed DLL
  with the real BASS looping regressions, and loads the actual ASI into a
  synthetic 1.0-style image with a deliberate optional hook conflict and
  missing DLL. This is not a replacement for live gameplay testing.

Expected initial log: ASI attached -> INI read -> executable fingerprint /
anchor counts -> hook groups -> Effective features -> first native audio
service -> private BASS loaded -> device -> per-station native table counts ->
catalog ready. The first missing stage is the next debugging target.

## Runtime integration revision after v3

User confirmed the prior ASI attached and reached its hook bootstrap, but
no INI or radio behavior appeared. The old diagnostic-heavy entry point and
external probe were removed. The port now uses the normal CRT entry and the
III convention: immediately create SA.AmbientRadio.ini beside the loaded
module (absolute wide Win32 file operations); preserve pre-existing module
or legacy scripts/root configuration. Parse exactly those bytes, independent
of log file availability and CWD.

- Start the BASS device and queue catalog construction after native layout
  validation, independently of an audio-service callback. Retry transient
  BASS failures on frames. Each BASS caller selects the appropriate device.
- Verify CGame::Process through Plugin-SDK meta.CGame.h, native CALL at
  0x53E981 -> 0x53BEE0; hook it in addition to the audio service calls.
  Deduplicate ticks by CTimer::m_FrameCounter. Menu draw/name also drive
  frontend updates. Actual game operations run on the main game thread.
- Build configured station identities and order at initialization, not after
  all decoding finishes. Keep names and slots stable when audio catalog
  arrives asynchronously. Invalid/unavailable audio leaves native radio
  available, and menu names/logos remain functional. Separate menu hook
  groups; never use a custom station index in game memory. Save native proxy.
- Cross-checked installed archive structure, XOR key, playlist addresses,
  radio manager signatures and menu sprites with gta-reversed commit
  7beed6d04dc4a113dcce06e096c1d432882896de (read-only).
  The native key is EA 3A C4 A1 9A A8 14 F3 48 B0 D7 23 9D E8 FF F1;
  absolute pack offsets, track payload offset +0x1F84, lookup size unchanged.
- Tests now check real files instead of matching bootstrap log strings.
  Win32 synthetic game process hooks exercise actual custom and renamed
  station menu selection even with no audio-service calls; genuine BASS
  tests decode original generated encrypted Ogg audio and start separate
  ambient, player and menu channels. Live Hoodlum gameplay remains unverified.
