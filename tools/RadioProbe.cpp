// Read-only external diagnostic: never injects, loads, patches or opens a game
// process for writing. Toolhelp snapshots identify the actual loaded module.
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <cwctype>
namespace fs=std::filesystem;
static std::string Utf8(const std::wstring& s){
    if(s.empty())return {};
    int n=WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    if(n<=0)return "(unprintable path)";
    std::string out(n,'\0');
    WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),out.data(),n,nullptr,nullptr);
    return out;
}
static std::string Path(const fs::path& p){return Utf8(p.wstring());}
static std::wstring Lower(std::wstring s){for(auto& c:s)c=static_cast<wchar_t>(std::towlower(c));return s;}
static bool IsGame(const std::wstring& s){
    return s.rfind(L"gta_sa",0)==0||s.rfind(L"gta-sa",0)==0||s==L"gtasa.exe";
}
static bool IsRadio(const std::wstring& s){return s==L"saambientradio.asi"||s==L"sa.ambientradio.asi";}
static void File(std::ostream& out,const fs::path& p){
    std::error_code e;auto size=fs::file_size(p,e);
    out<<"  "<<Path(p)<<": ";
    if(e){out<<"not found/readable\n";return;}
    out<<size<<" bytes";
    if(Lower(p.extension().wstring())==L".asi"||Lower(p.extension().wstring())==L".dll"){
        std::ifstream f(p,std::ios::binary);IMAGE_DOS_HEADER dos{};
        f.read(reinterpret_cast<char*>(&dos),sizeof(dos));
        if(f&&dos.e_magic==IMAGE_DOS_SIGNATURE&&dos.e_lfanew>0&&static_cast<uintmax_t>(dos.e_lfanew)+sizeof(DWORD)+sizeof(IMAGE_FILE_HEADER)<=size){
            f.seekg(dos.e_lfanew);DWORD sig=0;IMAGE_FILE_HEADER header{};
            f.read(reinterpret_cast<char*>(&sig),sizeof(sig));f.read(reinterpret_cast<char*>(&header),sizeof(header));
            if(f&&sig==IMAGE_NT_SIGNATURE)out<<(header.Machine==IMAGE_FILE_MACHINE_I386?" (x86 PE)":header.Machine==IMAGE_FILE_MACHINE_AMD64?" (x64 PE; WRONG for classic SA)":" (other PE machine)");
            else out<<" (invalid PE)";
        }else out<<" (invalid PE)";
    }
    out<<'\n';
}
static void Inspect(std::ostream& out,const fs::path& root){
    out<<"Files under "<<Path(root)<<":\n";
    for(const auto& folder:{root,root/"scripts"}){
        for(const auto* name:{L"SAAmbientRadio.asi",L"SA.AmbientRadio.asi",L"bass2.dll",L"SA.AmbientRadio.log",L"SA.AmbientRadio.bootstrap.log",L"SA.AmbientRadio.ini"})File(out,folder/name);
    }
}
int wmain(int argc,wchar_t** argv){
    wchar_t self[32768]{};
    GetModuleFileNameW(nullptr,self,DWORD(std::size(self)));
    fs::path local=fs::path(self).parent_path();
    std::ostringstream out;
    out<<"SA AmbientRadio v3 - read-only module probe\n";
    Inspect(out,local);
    bool sawGame=false;
    HANDLE processes=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(processes==INVALID_HANDLE_VALUE)out<<"Process snapshot failed: Win32 "<<GetLastError()<<'\n';
    else {
        PROCESSENTRY32W process{};process.dwSize=sizeof(process);
        for(BOOL ok=Process32FirstW(processes,&process);ok;ok=Process32NextW(processes,&process)){
            if(!IsGame(Lower(process.szExeFile)))continue;
            sawGame=true;out<<"\nGame PID "<<process.th32ProcessID<<": "<<Utf8(process.szExeFile)<<'\n';
            HANDLE modules=INVALID_HANDLE_VALUE;
            for(int i=0;i<5;++i){
                modules=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE|TH32CS_SNAPMODULE32,process.th32ProcessID);
                if(modules!=INVALID_HANDLE_VALUE||GetLastError()!=ERROR_BAD_LENGTH)break;
                Sleep(50);
            }
            if(modules==INVALID_HANDLE_VALUE){out<<"Cannot enumerate modules; Win32 "<<GetLastError()<<" (run as same user/elevation as GTA).\n";continue;}
            MODULEENTRY32W m{};m.dwSize=sizeof(m);bool loaded=false,bass=false,any=false;unsigned asiCount=0;
            fs::path gameRoot;
            for(BOOL ok=Module32FirstW(modules,&m);ok;ok=Module32NextW(modules,&m)){
                any=true;const auto n=Lower(m.szModule);
                if(IsGame(n)){gameRoot=fs::path(m.szExePath).parent_path();out<<"  Executable: "<<Utf8(m.szExePath)<<'\n';}
                const bool asi=fs::path(n).extension()==L".asi";
                if(asi)++asiCount;
                if(IsRadio(n))loaded=true;
                if(n==L"bass2.dll")bass=true;
                if(asi||n==L"bass2.dll"||n==L"bass.dll"||n==L"vorbisfile.dll"||n==L"dinput8.dll"||n==L"version.dll"||n==L"dsound.dll")
                    out<<"  Loaded: "<<Utf8(m.szExePath)<<'\n';
            }
            CloseHandle(modules);
            if(!any){out<<"Module enumeration empty/unavailable.\n";continue;}
            out<<"  AmbientRadio ASI loaded: "<<(loaded?"YES":"NO")<<"; private BASS loaded: "<<(bass?"YES":"NO")<<"; ASI modules: "<<asiCount<<'\n';
            if(!gameRoot.empty()&&gameRoot!=local)Inspect(out,gameRoot);
            if(!loaded)out<<"  The running process has not loaded either AmbientRadio ASI filename. Check ASI loader discovery/installation.\n";
        }
        CloseHandle(processes);
    }
    if(!sawGame)out<<"\nNo classic GTA SA process found. Run this again while gta_sa.exe is open.\n";
    wchar_t temp[32768]{};DWORD n=GetTempPathW(DWORD(std::size(temp)),temp);
    if(n&&n<std::size(temp))File(out,fs::path(temp)/"SA.AmbientRadio.bootstrap.log");
    std::cout<<out.str();
    fs::path report=local/"SA.RadioProbe.log";
    std::ofstream f(report,std::ios::binary|std::ios::trunc);
    if(!f&&n&&n<std::size(temp)){f.clear();report=fs::path(temp)/"SA.RadioProbe.log";f.open(report,std::ios::binary|std::ios::trunc);}
    if(f){f<<out.str();f.close();std::cout<<"\nReport: "<<Path(report)<<'\n';}
    else std::cerr<<"Could not save report; copy the console output.\n";
    if(argc<2||std::wstring(argv[1])!=L"--no-pause"){std::cout<<"Press Enter to close."<<std::endl;std::cin.get();}
    return 0;
}
