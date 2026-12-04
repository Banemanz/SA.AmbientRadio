#pragma once
// Resolve the SDK's BASS ABI from a private, explicitly named DLL. No static
// import: the ASI must still attach and log when the DLL is missing or wrong.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define NOBASSOVERLOADS
#include "bass/bass.h"
#include <filesystem>
#include <string>

namespace sa_radio::bass {
#define SA_BASS_EXPORTS(X) \
    X(BASS_GetVersion) X(BASS_ErrorGetCode) X(BASS_Init) X(BASS_Free) \
    X(BASS_GetDevice) X(BASS_SetDevice) X(BASS_StreamCreateFile) \
    X(BASS_StreamCreateFileUser) X(BASS_StreamFree) X(BASS_ChannelGetLength) \
    X(BASS_ChannelGetPosition) X(BASS_ChannelSetPosition) X(BASS_ChannelBytes2Seconds) \
    X(BASS_ChannelSeconds2Bytes) X(BASS_ChannelIsActive) X(BASS_ChannelPlay) \
    X(BASS_ChannelSetAttribute) X(BASS_ChannelGetData) X(BASS_ChannelGetInfo)
#define SA_BASS_DECLARE(n) inline decltype(&::n) n=nullptr;
SA_BASS_EXPORTS(SA_BASS_DECLARE)
#undef SA_BASS_DECLARE
inline HMODULE module=nullptr;
inline void Clear() {
#define SA_BASS_CLEAR(n) n=nullptr;
    SA_BASS_EXPORTS(SA_BASS_CLEAR)
#undef SA_BASS_CLEAR
}
inline bool LoadPrivate(const std::filesystem::path& file,std::string& error) {
    if(module)return true;
    if(!file.is_absolute()){error="BASS private DLL path must be absolute";return false;}
    // Only the requested absolute file is loaded, never another mod's bass.dll.
    auto h=LoadLibraryExW(file.c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
    if(!h){error="LoadLibraryExW failed (Win32 "+std::to_string(GetLastError())+")";return false;}
#define SA_BASS_BIND(n) \
    n=reinterpret_cast<decltype(n)>(GetProcAddress(h,#n)); \
    if(!n){error="Missing export " #n;Clear();FreeLibrary(h);return false;}
    SA_BASS_EXPORTS(SA_BASS_BIND)
#undef SA_BASS_BIND
    const DWORD version=BASS_GetVersion();
    if(HIWORD(version)!=BASSVERSION){
        error="Incompatible BASS ABI: "+std::to_string(version);
        Clear();FreeLibrary(h);return false;
    }
    module=h;return true;
}
// Explicit normal shutdown only; do not unload dependencies from DllMain.
inline void Unload() {
    auto h=module;module=nullptr;Clear();if(h)FreeLibrary(h);
}
#undef SA_BASS_EXPORTS
}
