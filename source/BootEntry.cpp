// Deliberately independent of C++ globals, Plugin-SDK and BASS. The Windows
// PE entry records actual execution even before the static CRT initializes.
// This translation unit is /GS-; delegate all CRT work to the normal CRT entry.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "DefaultIni.h"

extern "C" BOOL WINAPI _DllMainCRTStartup(HINSTANCE,DWORD,LPVOID);
extern "C" void WINAPI QueueRadioBootstrap(HMODULE);
namespace {
constexpr DWORD Capacity=4096;
HMODULE moduleHandle=nullptr; // zero-initialized by the PE loader
bool Parent(HMODULE m,wchar_t* path){
    DWORD n=GetModuleFileNameW(m,path,Capacity);
    if(!n || n>=Capacity)return false;
    while(n && path[n-1]!=L'\\' && path[n-1]!=L'/')--n;
    if(!n)return false;
    path[n-1]=0;return true;
}
DWORD Count(const wchar_t* s){DWORD n=0;while(n<Capacity&&s[n])++n;return n;}
bool Append(wchar_t* p,const wchar_t* tail){
    DWORD n=Count(p),k=Count(tail);
    if(n+k+1>Capacity)return false;
    for(DWORD i=0;i<=k;++i)p[n+i]=tail[i];
    return true;
}
DWORD TextBytes(const char* s){DWORD n=0;while(s[n])++n;return n;}
bool Write(const wchar_t* path,const char* text,DWORD mode){
    HANDLE f=CreateFileW(path,mode==CREATE_ALWAYS||mode==CREATE_NEW?GENERIC_WRITE:FILE_APPEND_DATA,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,mode,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE)return false;
    DWORD n=TextBytes(text),written=0;
    const bool ok=WriteFile(f,text,n,&written,nullptr)&&written==n;
    FlushFileBuffers(f);CloseHandle(f);return ok;
}
bool WriteAt(wchar_t* folder,const wchar_t* file,const char* text,DWORD mode){
    DWORD n=Count(folder);
    if(!Append(folder,file))return false;
    bool ok=Write(folder,text,mode);folder[n]=0;return ok;
}
void RawStage(const char* stage,bool initial){
    OutputDebugStringA(stage);
    const DWORD mode=initial?CREATE_ALWAYS:OPEN_ALWAYS;
    wchar_t path[Capacity];
    bool mainWritten=false;
    // First marker and default config exist even if the CRT never reaches
    // DllMain. CREATE_NEW cannot overwrite an existing user INI.
    if(Parent(nullptr,path)&&Append(path,L"\\scripts")){
        if(initial)CreateDirectoryW(path,nullptr);
        mainWritten=WriteAt(path,L"\\SA.AmbientRadio.log",stage,mode);
        if(initial)WriteAt(path,L"\\SA.AmbientRadio.ini",sa_radio::DefaultIniText,CREATE_NEW);
    }
    if(moduleHandle&&Parent(moduleHandle,path)){
        WriteAt(path,L"\\SA.AmbientRadio.bootstrap.log",stage,mode);
        if(!mainWritten){
            WriteAt(path,L"\\SA.AmbientRadio.log",stage,mode);
            if(initial)WriteAt(path,L"\\SA.AmbientRadio.ini",sa_radio::DefaultIniText,CREATE_NEW);
        }
    }
    // Per-user temporary directory remains writable on installations under
    // Program Files or when a loader virtualizes the working directory.
    DWORD n=GetTempPathW(Capacity,path);
    if(n&&n<Capacity)WriteAt(path,L"SA.AmbientRadio.bootstrap.log",stage,mode);
}
}

extern "C" HMODULE RadioModule(){return moduleHandle;}
extern "C" void RadioBootStage(const char* stage){RawStage(stage,false);}
extern "C" BOOL WINAPI RadioDllEntry(HINSTANCE m,DWORD reason,LPVOID reserved){
    if(reason==DLL_PROCESS_ATTACH){
        moduleHandle=m;
        RawStage("SA.AmbientRadio v3: PE entry reached (before CRT)\r\n",true);
    }
    BOOL result=_DllMainCRTStartup(m,reason,reserved);
    if(reason==DLL_PROCESS_ATTACH)
        RawStage(result?"SA.AmbientRadio v3: CRT returned TRUE\r\n":"SA.AmbientRadio v3: CRT returned FALSE\r\n",false);
    return result;
}
BOOL WINAPI DllMain(HINSTANCE m,DWORD reason,LPVOID){
    if(reason==DLL_PROCESS_ATTACH){
        moduleHandle=m;
        RawStage("SA.AmbientRadio v3: DllMain entered\r\n",false);
        // No audio initialization, SDK events or game-memory patching here.
        QueueRadioBootstrap(m);
    }
    return TRUE;
}
