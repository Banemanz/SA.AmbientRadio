// Load the actual ASI from a nested mod folder in a synthetic Win32 image.
// No Rockstar game code or assets. Test real file creation and live native
// game-process/menu call wrappers rather than startup message text.
#define NOMINMAX
#include <windows.h>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include "../source/DefaultIni.h"
namespace fs=std::filesystem;
#pragma section(".arfake",read,execute)
#pragma comment(linker,"/SECTION:.arfake,ERW")
__declspec(allocate(".arfake")) volatile unsigned char fakeImage[0x900000]={1};
static void Bytes(uintptr_t addr,const void* src,size_t len){
    const auto begin=reinterpret_cast<uintptr_t>(&fakeImage[0]);
    assert(addr>=begin&&addr+len<=begin+sizeof(fakeImage));
    DWORD old=0;assert(VirtualProtect(reinterpret_cast<void*>(addr),len,PAGE_EXECUTE_READWRITE,&old));
    std::memcpy(reinterpret_cast<void*>(addr),src,len);
    DWORD unused=0;assert(VirtualProtect(reinterpret_cast<void*>(addr),len,old,&unused));
    FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void*>(addr),len);
}
static void Call(uintptr_t addr,uintptr_t target){
    std::array<unsigned char,6> code={0xE8,0,0,0,0,0xC3};
    const int32_t displacement=int32_t(target-addr-5);
    std::memcpy(code.data()+1,&displacement,4);Bytes(addr,code.data(),code.size());
}
static uintptr_t Target(uintptr_t addr){
    if(*reinterpret_cast<unsigned char*>(addr)!=0xE8)return 0;
    int32_t d=0;std::memcpy(&d,reinterpret_cast<void*>(addr+1),4);return addr+5+d;
}
static std::string Read(const fs::path& p){
    std::ifstream f(p,std::ios::binary);std::ostringstream data;data<<f.rdbuf();return data.str();
}
static void PopulateFakeLayout(bool noService){
    const std::array<std::pair<uintptr_t,uintptr_t>,15> calls={{
        {0x53E981,0x53BEE0},{0x4EA258,0x4D8870},{0x4EB72A,0x5405B0},{0x4EB753,0x5405E0},
        {0x53E7BC,0x507750},{0x53E98B,0x507750},{0x576C22,0x507750},{0x576F3D,0x507750},
        {0x5771AD,0x573A00},{0x579538,0x5746F0},{0x579DCC,0x507000},
        {0x53E4FA,0x507030},{0x47BEDE,0x507E10},{0x489BA2,0x507E10},{0x53D910,0x53BB80}
    }};
    for(auto [a,b]:calls){
        if(noService&&b==0x507750)continue;
        const unsigned char ret=0xC3;Bytes(b,&ret,1);Call(a,b);
    }
    const unsigned char ret=0xC3;
    const unsigned char falseRet[]={0x31,0xC0,0xC3};
    const unsigned char retArg[]={0xC2,4,0};
    Bytes(0x507150,falseRet,sizeof(falseRet));Bytes(0x507270,falseRet,sizeof(falseRet));
    const unsigned char nameRet[]={0x31,0xC0,0xC2,4,0};
    Bytes(0x507000,nameRet,sizeof(nameRet));
    Bytes(0x507E10,retArg,sizeof(retArg));Bytes(0x57C660,&ret,1);
    // The synthetic executable section is RX by default. The real menu
    // manager is writable game data: model that protection as well.
    // Make the whole fixture data/code range writable with the same image
    // allocation and protection; the linker pragma also specifies ERW.
    DWORD oldData=0;
    assert(VirtualProtect(const_cast<unsigned char*>(&fakeImage[0]),sizeof(fakeImage),PAGE_EXECUTE_READWRITE,&oldData));
    // Simulate the menu's prefs volume, station, active flag and page using
    // the pinned SDK CMenuManager offsets. On audio setup Tick never accesses pools.
    const unsigned char vol=64,radio=1,active=1,page=3;
    Bytes(0xBA6748+0x50,&vol,1);Bytes(0xBA6748+0x52,&radio,1);
    Bytes(0xBA6748+0x5C,&active,1);Bytes(0xBA6748+0x15D,&page,1);
}
static LONG WINAPI OnException(EXCEPTION_POINTERS* p){
    std::cerr<<"Fixture exception "<<std::hex<<p->ExceptionRecord->ExceptionCode
        <<" at "<<p->ExceptionRecord->ExceptionAddress<<std::endl;
    if(p->ExceptionRecord->ExceptionCode==EXCEPTION_ACCESS_VIOLATION)
        std::cerr<<"Access to 0x"<<p->ExceptionRecord->ExceptionInformation[1]<<std::endl;
    return EXCEPTION_CONTINUE_SEARCH;
}
int main(int argc,char** argv){
    SetUnhandledExceptionFilter(OnException);
    const std::string mode=argc>1?argv[1]:"plain";
    const bool plain=mode=="plain", delayed=mode=="delayed", legacy=mode=="legacy", withBass=mode=="with-bass";
    const auto folder=fs::absolute("mods/AmbientRadio");
    const auto dll=folder/"SAAmbientRadio.asi";
    const auto ini=folder/"SA.AmbientRadio.ini";
    const std::string custom="[SETTINGS]\nAmbientRadio=1\nPlayerRadio=1\nPauseMenuRadio=1\n[STATIONS]\nRenamed Playback | SA:1\nCustom FM | custom.ogg\n";
    assert(fs::exists(dll));
    assert(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))==0x400000);
    fs::remove(ini);
    fs::remove("scripts/SA.AmbientRadio.ini");
    if(!plain){std::ofstream f(ini,std::ios::binary);f<<custom;}
    if(!plain&&!delayed)PopulateFakeLayout(legacy);
    // The genuine loader may change working directory; config must stay next to ASI.
    fs::create_directories("unrelated");
    fs::current_path("unrelated");
    HMODULE asi=LoadLibraryW(dll.c_str());
    if(!asi){std::cerr<<"LoadLibrary failed: "<<GetLastError()<<'\n';return 1;}
    assert(fs::exists(ini)); // immediate PROCESS_ATTACH, no callback or timer required
    assert(Read(ini)==(plain?std::string(sa_radio::DefaultIniText):custom));
    assert(!fs::exists("SA.AmbientRadio.ini"));
    auto init=reinterpret_cast<void(__cdecl*)()>(GetProcAddress(asi,"InitializeASI"));
    assert(init);
    if(!legacy)init();
    if(plain){Sleep(500);assert(FreeLibrary(asi));std::cout<<"PASS: module-adjacent default INI at LoadLibrary, independent of working directory\n";return 0;}
    if(delayed){Sleep(350);PopulateFakeLayout(false);}
    // Wait for installed native menu call and independently installed game
    // process callback (not for a printed diagnostic or service hook).
    for(int i=0;i<100&&Target(0x579DCC)==0x507000;++i)Sleep(50);
    if(Target(0x53E981)==0x53BEE0||Target(0x579DCC)==0x507000||Target(0x5771AD)==0x573A00){
        std::cerr<<Read(folder/"SA.AmbientRadio.log")<<std::endl;
        std::cerr<<"Fixture targets: "<<std::hex<<Target(0x53E981)<<", "<<Target(0x579DCC)<<", "<<Target(0x5771AD)<<std::endl;
        return 1;
    }
    using Game=void(__cdecl*)();
    using Name=const char*(__thiscall*)(void*,char);
    using Scroll=void(__thiscall*)(void*,char);
    auto name=reinterpret_cast<Name>(Target(0x579DCC));
    auto scroll=reinterpret_cast<Scroll>(Target(0x5771AD));
    auto* menu=reinterpret_cast<void*>(0xBA6748);
    auto* engine=reinterpret_cast<void*>(0xB6BC90);
    // After actual game callback, renamed native station is shown. The call
    // wrapper does not depend on the service call (legacy fixture omits all).
    const char* display=nullptr;
    for(uint32_t i=1;i<100;++i){
        Bytes(0xB7CB4C,&i,4);
        reinterpret_cast<Game>(0x53E981)();
        // The bootstrap publishes hooks only after initialization; allow time.
        if(i>20){display=name(engine,1);if(display&&std::strcmp(display,"Renamed Playback")==0)break;}
        Sleep(50);
    }
    if(!display||std::strcmp(display,"Renamed Playback")){
        std::cerr<<"Unexpected name: "<<(display?display:"<null>")<<'\n'<<Read(folder/"SA.AmbientRadio.log")<<std::endl;
        return 1;
    }
    std::cout<<"PASS: "<<mode<<" configured station name returned by actual hook"<<std::endl;
    scroll(menu,1);
    assert(*reinterpret_cast<const unsigned char*>(0xBA6748+0x52)==2);
    assert(std::strcmp(name(engine,2),"Custom FM")==0);
    // Cycling backward restores the renamed station.
    scroll(menu,-1);
    assert(*reinterpret_cast<const unsigned char*>(0xBA6748+0x52)==1);
    assert(std::strcmp(name(engine,1),"Renamed Playback")==0);
    assert(Read(ini)==custom);
    assert(GetModuleHandleW(L"bass.dll")==nullptr);
    (void)withBass; // real BASS catalog/playback tested separately
    reinterpret_cast<Game>(0x53D910)();
    std::cout<<"PASS: "<<mode<<" game-process integration, renamed and custom menu cycling, existing INI preserved\n";
}
