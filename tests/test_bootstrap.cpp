// Test the real ASI's load and bootstrap, without GTA/audio archives.
// Embed a large executable-image section so the second case can model the
// verified SA 1.0 call layout without any copyrighted game code.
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
namespace fs=std::filesystem;
#pragma section(".arfake",read,write,execute)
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
    assert(*reinterpret_cast<unsigned char*>(addr)==0xE8);
    int32_t d=0;std::memcpy(&d,reinterpret_cast<void*>(addr+1),4);
    return addr+5+d;
}
static std::string Read(const fs::path& p){
    std::ifstream file(p);std::ostringstream data;data<<file.rdbuf();return data.str();
}
static void Contains(const std::string& text,const std::string& expected){
    if(text.find(expected)==std::string::npos){
        std::cerr<<"Missing diagnostic: "<<expected<<"\nActual log:\n"<<text;
        std::exit(1);
    }
}
static void PopulateFakeLayout(){
        const std::array<std::pair<uintptr_t,uintptr_t>,14> calls={{
            {0x4EA258,0x4D8870},{0x4EB72A,0x5405B0},{0x4EB753,0x5405E0},
            {0x53E7BC,0x507750},{0x53E98B,0x507750},{0x576C22,0x507750},{0x576F3D,0x507750},
            {0x5771AD,0x573A00},{0x579538,0x5746F0},{0x579DCC,0x507000},
            {0x53E4FA,0x507030},{0x47BEDE,0x507E10},{0x489BA2,0x507E10},{0x53D910,0x53BB80}
        }};
        for(auto [a,b]:calls){const unsigned char ret=0xC3;Bytes(b,&ret,1);Call(a,b);}
        // One unrelated pause-menu hook conflict, plus an existing service
        // detour that must be chained rather than lost.
        Call(0x579538,0x507750);
        const unsigned char ret=0xC3;Bytes(0x507760,&ret,1);Call(0x53E7BC,0x507760);

}
static std::string WaitContains(const fs::path& path,const std::string& expected){
    for(int i=0;i<100;++i){auto data=Read(path);if(data.find(expected)!=std::string::npos)return data;Sleep(50);}
    auto data=Read(path);Contains(data,expected);return data;
}
int main(int argc,char** argv){
    const std::string mode=argc>1?argv[1]:"plain";
    const bool fake=mode!="plain", delayed=mode=="delayed", legacy=mode=="legacy", withBass=mode=="with-bass";
    const auto dll=fs::absolute("SAAmbientRadio.asi");
    const auto log=fs::path("scripts")/"SA.AmbientRadio.log";
    const auto ini=fs::path("scripts")/"SA.AmbientRadio.ini";
    assert(fs::exists("bass2.dll")==withBass&&!fs::exists("bass.dll"));
    assert(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))==0x400000);
    if(!fake){fs::remove(ini);}
    else {std::ofstream existing(ini,std::ios::app);existing<<"\n# preserve user configuration\n";}
    if(fake&&!delayed)PopulateFakeLayout();
    HMODULE asi=LoadLibraryW(dll.c_str());
    if(!asi){std::cerr<<"LoadLibrary ASI failed; Win32 "<<GetLastError()<<'\n';return 1;}
    auto captured=Read(log);
    Contains(captured,"PE entry reached (before CRT)");
    Contains(captured,"DllMain entered");
    Contains(captured,"CRT returned TRUE");
    Contains(Read(ini),"[STATIONS]");
    if(fake)Contains(Read(ini),"# preserve user configuration");
    auto init=reinterpret_cast<void(__cdecl*)()>(GetProcAddress(asi,"InitializeASI"));
    assert(init);
    if(!legacy)init();
    if(delayed){
        Contains(Read(log),"Insufficient classic SA address evidence");
        Sleep(350);
        PopulateFakeLayout();
    }
    captured=WaitContains(log,fake?"verified hook bootstrap finished":"INI read: 11 station entries");
    Contains(captured,"ASI attached; startup diagnostics v3");
    Contains(captured,"INI read: 11 station entries");
    assert(!GetModuleHandleW(L"bass.dll")&&!GetModuleHandleW(L"bass2.dll"));
    if(!fake){
        Contains(captured,"Insufficient classic SA address evidence");
        Sleep(350);
        assert(FreeLibrary(asi));
        std::cout<<"PASS: real ASI attaches without BASS and emits INI/log on unsupported executable\n";
        return 0;
    }
    Contains(captured,"11/13 original CALL anchors matched");
    Contains(captured,"chaining existing destination 0x507760");
    Contains(captured,"Audio Setup: conflicting CALL");
    Contains(captured,"Effective features: ambient=1 player=1 menu=0");
    assert(Target(0x579538)==0x507750);
    assert(Target(0x53E7BC)!=0x507760);
    // CALL our actual patched service wrapper; the native prior destination
    // above is a benign RET. Missing private DLL must fail with diagnostics.
    reinterpret_cast<void(__cdecl*)()>(0x53E7BC)();
    captured=Read(log);
    Contains(captured,"First native audio service reached");
    if(withBass)Contains(captured,"Loaded private BASS:");
    else {
        Contains(captured,"Private bass2.dll unavailable; native audio retained");
        assert(!GetModuleHandleW(L"bass2.dll"));
    }
    assert(!GetModuleHandleW(L"bass.dll"));
    reinterpret_cast<void(__cdecl*)()>(0x53D910)();
    Contains(Read(log),"Normal shutdown");
    std::cout<<"PASS: "<<mode<<" loader, verified call layout, native service and BASS diagnostics\n";
}
