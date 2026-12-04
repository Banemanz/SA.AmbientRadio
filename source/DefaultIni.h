#pragma once
// Shared by the module-relative Win32 initializer and config parser.
namespace sa_radio {
inline constexpr char DefaultIniText[]=R"ARINI(# SA.AmbientRadio - station files are relative to the game folder (INI folder fallback, or absolute).
# SA:1 through SA:11 read the installed game's native archives.
[SETTINGS]
AmbientRadio=1
PlayerRadio=1
PauseMenuRadio=1
RadioIconHud=0
MenuRadioUniformHighlight=1
MenuRadioSelectionSquare=1
RadioAutoTune=1
ScriptIntegration=1
RadioIconScale=0.10
RadioIconY=0.05
AmbientRadioDistance=24
FullVolumeDistance=5
AmbientRadioVolume=0.8
InsideVehicleVolume=0.45
MaxAmbientCars=6

[STATIONS]
Playback FM | SA:1
K Rose | SA:2
K-DST | SA:3
Bounce FM | SA:4
SF-UR | SA:5
Radio Los Santos | SA:6
Radio X | SA:7
CSR 103.9 | SA:8
K-JAH West | SA:9
Master Sounds 98.3 | SA:10
WCTR | SA:11

[STATIONICONS]
# Station Name | png_basename

[VEHICLES]
# model ID | Station Name

[NORADIO]
# model ID

[STARTOFFSET]
# Station Name | seconds
)ARINI";
}
