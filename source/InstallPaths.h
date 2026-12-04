#pragma once
// The same installation convention as III: INI/log/assets beside the ASI;
// game audio is located relative to the executable, not the working directory.
#include <windows.h>
#include "DefaultIni.h"

namespace sa_radio {
inline constexpr wchar_t IniName[]=L"SA.AmbientRadio.ini";
inline constexpr DWORD PathCapacity=32768;
inline HMODULE moduleHandle=nullptr;
inline wchar_t moduleFolder[PathCapacity]{},gameFolder[PathCapacity]{},iniFile[PathCapacity]{};
inline DWORD PathLen(const wchar_t* s){DWORD i=0;while(i<PathCapacity&&s[i])++i;return i;}
inline bool ParentFolder(HMODULE m,wchar_t* dest){
    const DWORD n=GetModuleFileNameW(m,dest,PathCapacity);
    if(!n||n>=PathCapacity)return false;
    DWORD i=n;while(i&&dest[i-1]!=L'\\'&&dest[i-1]!=L'/')--i;
    if(!i)return false;dest[i]=0;return true;
}
inline bool JoinPath(wchar_t* dest,const wchar_t* dir,const wchar_t* suffix){
    const DWORD n=PathLen(dir),k=PathLen(suffix);
    if(!n||n+k>=PathCapacity)return false;
    for(DWORD i=0;i<n;++i)dest[i]=dir[i];
    for(DWORD i=0;i<=k;++i)dest[n+i]=suffix[i];
    return true;
}
inline bool ExistingIni(const wchar_t* p){
    const DWORD attr=GetFileAttributesW(p);
    return attr!=INVALID_FILE_ATTRIBUTES&&!(attr&FILE_ATTRIBUTE_DIRECTORY);
}
inline bool EnsureIni(const wchar_t* p){
    if(ExistingIni(p))return true;
    HANDLE file=CreateFileW(p,GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return ExistingIni(p);
    DWORD written=0;
    const DWORD size=DWORD(sizeof(DefaultIniText)-1);
    const bool ok=WriteFile(file,DefaultIniText,size,&written,nullptr)&&written==size;
    CloseHandle(file);
    if(!ok)DeleteFileW(p); // only our newly created, incomplete file
    return ok;
}
// Called even before the deferred installer runs. No game layout, BASS,
// log file, current working directory or SDK event is required.
inline void PrepareInstallPaths(HMODULE m){
    moduleHandle=m;
    ParentFolder(m,moduleFolder);
    ParentFolder(nullptr,gameFolder);
    if(JoinPath(iniFile,moduleFolder,IniName)&&ExistingIni(iniFile))return;
    // Honor an existing INI created by the older scripts-directory revision.
    if(JoinPath(iniFile,gameFolder,L"scripts\\SA.AmbientRadio.ini")&&ExistingIni(iniFile))return;
    if(JoinPath(iniFile,gameFolder,IniName)&&ExistingIni(iniFile))return;
    if(JoinPath(iniFile,moduleFolder,IniName)&&EnsureIni(iniFile))return;
    if(JoinPath(iniFile,gameFolder,IniName)&&EnsureIni(iniFile))return;
    // No usable location. Keep module-relative path for the next attempt.
    JoinPath(iniFile,moduleFolder,IniName);
}
}
