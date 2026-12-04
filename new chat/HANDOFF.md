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

## v3: no-log/no-INI investigation

The second distributed Win32 ASI was inspected: valid i386 DLL, only
KERNEL32 imported, no export table, normal CRT entry. Its Windows test had
proved LoadLibrary/INI/log creation in a synthetic host, not attachment
inside the user's actual Hoodlum installation. No genuine GTA executable
is available here; the lack of runtime files alone cannot distinguish
loader discovery from a failure before C++ initialization.

- BootEntry.cpp is deliberately independent of C++ runtime globals and SDK.
  Custom x86 PE entry records the first marker and generates the shared
  default INI using Win32 CREATE_NEW before delegating to normal CRT startup.
  Markers are mirrored next to the ASI and in the per-user temp folder.
  Entry TU has stack-cookie generation disabled; CRT remains responsible
  for normal security-cookie initialization for all other TUs.
- The exact InitializeASI export supports current Ultimate ASI Loader's
  post-LoadLibrary callback. DllMain only schedules a retained-reference
  deferred worker for legacy loaders; no BASS or native hooks under loader
  lock. One installer wins via Interlocked guards. Existing calls are chained
  and the first native service waits until hook installation is published.
- Wait for expected native CALL anchors to become available on the classic
  filename/known fingerprint for about 30 seconds, allowing initially packed
  Hoodlum images. Layout failure leaves native game audio untouched.
- The shipped filename is SAAmbientRadio.asi, with first installation in the
  game root beside bass2.dll. Remove the old dotted ASI, not other mods' DLLs.
  Configuration and main log paths remain compatible.
- tools/RadioProbe.cpp checks live classic-SA processes via read-only Toolhelp
  snapshots; reports module paths and root/scripts file presence, x86 vs x64,
  loader hints and temp marker location. No injection, remote writes or
  alternate loader installation. Run while GTA is still running.
- Win32 smoke tests use the actual ASI and assert pre-CRT/CRT markers,
  preservation of existing INI, explicit export and legacy loader invocation,
  a delayed synthetic gta_sa.exe layout, and private BASS load on the native
  first-service path. Package the files directly to eliminate the previous
  double ZIP. If actual game startup still fails, the live probe and the
  last fresh bootstrap marker establish the next debugging boundary.
