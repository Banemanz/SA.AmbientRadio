#define NOMINMAX
#include "Audio.h"
#include "InstallPaths.h"
#include "CMenuManager.h"
#include "CAudioEngine.h"
#include "CAEAudioHardware.h"
#include "CPlayerPed.h"
#include "CVehicle.h"
#include "CPools.h"
#include "CPad.h"
#include "CTimer.h"
#include "CReplay.h"
#include "CFont.h"
#include "CSprite2d.h"
#include "SpriteLoader.h"
#include "common.h"
#include <windows.h>
#include <chrono>
#include <unordered_map>
#include <iomanip>
#include <sstream>
#include <cwctype>


using namespace sa_radio;
// Cross-check the fixture's native offsets against the exact pinned SDK.
static_assert(offsetof(CMenuManager,m_nPrefsRadioStation)==0x52);
static_assert(offsetof(CMenuManager,m_bMenuActive)==0x5C);
static_assert(offsetof(CMenuManager,m_nCurrentMenuPage)==0x15D);
namespace {
std::mutex logMutex;
fs::path logPath;
}
void QueueRadioWorkerLog(const std::string& msg) {
    std::lock_guard<std::mutex> lock(logMutex);
    if(!logPath.empty()){std::ofstream f(logPath,std::ios::app);f<<msg<<'\n';}
    OutputDebugStringA(("SA.AmbientRadio: "+msg+"\n").c_str());
}
namespace {
constexpr int NativeFallback=-3, UserTracks=-2, Off=-1;
constexpr uintptr_t NativeVolume=0x4D8870; // checked against CALL before redirect
constexpr uintptr_t NativeService=0x507750;
constexpr uintptr_t GameProcessSite=0x53E981,NativeGameProcess=0x53BEE0;
constexpr uintptr_t NativeRetune=0x507E10;
constexpr uintptr_t NativeScroll=0x573A00, NativePrint=0x5746F0, NativeName=0x507000;
constexpr uintptr_t NativeNext=0x5405B0, NativePrev=0x5405E0, NativeHud=0x507030;
using clock_type=std::chrono::steady_clock;
auto epoch=clock_type::now();
Config config;
Catalog catalog;
// Process-lifetime holders: the normal game shutdown explicitly stops them.
// Never join a worker or call BASS from C++ static destruction under the loader lock.
Worker& worker=*new Worker;
std::future<Catalog>& loading=*new std::future<Catalog>;
Channel& playerChannel=*new Channel;
Channel& menuChannel=*new Channel;
std::unordered_map<int,Channel>& ambient=*new std::unordered_map<int,Channel>;
bool started=false,ready=false,ownedBass=false,control=false,mute=false,menuOpen=false,playerOwned=false;
bool shutdownRequested=false,gameService=false,menuService=false,gameProcess=false;
clock_type::time_point nextStart{};
uint32_t lastTickFrame=~0u;
uintptr_t gameProcessTarget=0;
bool haveVolume=false,haveInputs=false,haveMenu=false,haveMenuScroll=false,haveMenuName=false,haveMenuDraw=false,haveHud=false;
std::array<uintptr_t,4> serviceTargets{};
uintptr_t shutdownTarget=0;
int vehicleRef=-1, selected=Off, menuSelected=Off, savedNativePref=0;
int passthroughNative=-1, pendingRetune=-1;
int persistedMenu=NativeFallback, persistedMenuProxy=-1;
DWORD bassDevice=0;
double hudUntil=0;
fs::path gameDir,scriptsDir,asiDir;
volatile LONG bootstrapBusy=0,bootstrapFinished=0,hooksReady=0;
bool pathsPrepared=false;
plugin::SpriteLoader logos;
bool logosLoaded=false, menuDirty=false;
std::unordered_map<int,int> tunedVehicles;
std::unordered_map<std::string,RwTexture*> logoCache;
std::vector<int> ordered;
unsigned lastInputFrame=~0u;

double Now(){return std::chrono::duration<double>(clock_type::now()-epoch).count();}
std::string Hex(uintptr_t value){
    std::ostringstream out;out<<"0x"<<std::uppercase<<std::hex<<value;return out.str();
}
bool ReadableRange(uintptr_t a,size_t bytes,void* requiredBase=nullptr) {
    if(!bytes||a+bytes<a)return false;
    const auto end=a+bytes;
    while(a<end){
        MEMORY_BASIC_INFORMATION m{};
        if(!VirtualQuery(reinterpret_cast<void*>(a),&m,sizeof(m))||m.State!=MEM_COMMIT
           ||(m.Protect&(PAGE_NOACCESS|PAGE_GUARD))||
           (requiredBase&&m.AllocationBase!=requiredBase))return false;
        const auto next=reinterpret_cast<uintptr_t>(m.BaseAddress)+m.RegionSize;
        if(next<=a)return false;
        a=next;
    }
    return true;
}
bool Readable(uintptr_t a,size_t bytes){return ReadableRange(a,bytes);}
bool GameAddress(uintptr_t a,size_t bytes){
    return ReadableRange(a,bytes,GetModuleHandleW(nullptr));
}
bool Executable(uintptr_t a) {
    MEMORY_BASIC_INFORMATION m{};
    if(!a||!VirtualQuery(reinterpret_cast<void*>(a),&m,sizeof(m))||m.State!=MEM_COMMIT
       ||(m.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    return (m.Protect&0xff)==PAGE_EXECUTE||(m.Protect&0xff)==PAGE_EXECUTE_READ
        ||(m.Protect&0xff)==PAGE_EXECUTE_READWRITE||(m.Protect&0xff)==PAGE_EXECUTE_WRITECOPY;
}
uintptr_t CallTarget(uintptr_t a) {
    if(!GameAddress(a,5)||*reinterpret_cast<const unsigned char*>(a)!=0xE8)return 0;
    int32_t delta;std::memcpy(&delta,reinterpret_cast<void*>(a+1),4);return a+5+delta;
}
struct Hook {uintptr_t address,target;void* replacement;};
bool Install(const char* group,const std::vector<Hook>& hooks) {
    bool valid=true;
    for(auto& h:hooks)if(CallTarget(h.address)!=h.target){
        QueueRadioWorkerLog(std::string(group)+": conflicting CALL at "+Hex(h.address)
            +" expected "+Hex(h.target)+", found "+Hex(CallTarget(h.address)));
        valid=false;
    }
    if(!valid)return false;
    std::vector<Hook> written;
    for(auto& h:hooks){
        DWORD old=0;auto p=reinterpret_cast<unsigned char*>(h.address);
        if(!VirtualProtect(p,5,PAGE_EXECUTE_READWRITE,&old)){
            for(auto& x:written){DWORD a,b;auto q=reinterpret_cast<unsigned char*>(x.address);if(VirtualProtect(q,5,PAGE_EXECUTE_READWRITE,&a)){const int32_t d=int32_t(x.target-x.address-5);std::memcpy(q+1,&d,4);VirtualProtect(q,5,a,&b);FlushInstructionCache(GetCurrentProcess(),q,5);}}
            QueueRadioWorkerLog(std::string(group)+": VirtualProtect failed at "+Hex(h.address));
            return false;
        }
        const int32_t d=int32_t(reinterpret_cast<uintptr_t>(h.replacement)-h.address-5);
        std::memcpy(p+1,&d,4);DWORD ignored;VirtualProtect(p,5,old,&ignored);
        FlushInstructionCache(GetCurrentProcess(),p,5);written.push_back(h);
    }
    QueueRadioWorkerLog(std::string(group)+": installed "+std::to_string(hooks.size())+" CALL hook(s)");
    return true;
}
bool Defined(int i){return i>=0&&size_t(i)<catalog.size();}
bool Valid(int i){return Defined(i)&&catalog[i].Ready();}
int ForNative(int id) {
    if(id==12)return UserTracks;
    if(id==13)return Off;
    if(id<1||id>11)return NativeFallback;
    for(size_t i=0;i<catalog.size();++i)if(catalog[i].slot==id&&catalog[i].spec.native==id)return int(i);
    for(size_t i=0;i<catalog.size();++i)if(catalog[i].slot==id&&i<11)return int(i);
    return NativeFallback;
}
int NativeId(int i){return i==UserTracks?12:i==Off?13:Defined(i)?catalog[i].slot:13;}
const char* Name(int i){return i==UserTracks?"User Tracks":i==Off?"Radio Off":Defined(i)?catalog[i].spec.name.c_str():"Radio Off";}
int RadioID(){return reinterpret_cast<char(__thiscall*)(CAudioEngine*)>(0x507040)(&AudioEngine);}
bool ForcedAudio(){
    return reinterpret_cast<bool(__thiscall*)(CAudioEngine*)>(0x507150)(&AudioEngine)
        || reinterpret_cast<bool(__thiscall*)(CAudioEngine*)>(0x507270)(&AudioEngine);
}
int Next(int i,int direction) {
    if(ordered.empty())return Off;
    auto pos=std::find(ordered.begin(),ordered.end(),i);
    int p=pos==ordered.end()?(direction>0?int(ordered.size())-1:0):int(pos-ordered.begin());
    return ordered[Cycle(p,direction,int(ordered.size()))];
}
bool Civilian(CVehicle* v) {
    return v && v->m_vehicleAudio.m_settings.m_nRadioType==RADIO_CIVILIAN
       && v->m_fHealth>0.f && !v->bIsDrowning
       && !config.noRadio.count(v->m_nModelIndex);
}
int Assigned(CVehicle* v,int fallback) {
    auto it=config.vehicles.find(v->m_nModelIndex);
    if(it!=config.vehicles.end())for(size_t i=0;i<catalog.size();++i)
        if(Defined(int(i))&&Lower(catalog[i].spec.name)==it->second)return int(i);
    return fallback;
}
float MusicVolume(){return std::clamp(float(static_cast<unsigned char>(FrontEndMenuManager.m_nPrefsMusicVolume))/64.f,0.f,1.f);}
void StopAmbient(){ambient.clear();}
void SetPlayer(int i) {
    selected=i;hudUntil=Now()+2.5;
    if(vehicleRef>=0)tunedVehicles[vehicleRef]=i;
    // Native station bytes never contain custom indices. Keep native radio alive
    // behind a muted channel so its own vehicle/script/mission lifecycle works.
    if(i==UserTracks){pendingRetune=12;passthroughNative=12;}
    else {pendingRetune=NativeId(i);passthroughNative=-1;}
    playerChannel.Stop();
}
void SetMenu(int i) {
    menuSelected=i;menuChannel.Stop();menuDirty=true;
    const int native=NativeId(i);
    FrontEndMenuManager.m_nPrefsRadioStation=char(native);
    savedNativePref=native;persistedMenu=i;persistedMenuProxy=native;
    // Retune native User Tracks normally; custom streams never pass a custom ID.
    AudioEngine.RetuneRadio(char(native));
    FrontEndMenuManager.SaveSettings();
}
int MenuChoice(int pref){return persistedMenuProxy==pref?persistedMenu:ForNative(pref);}
void BuildStationList(){
    ordered.clear();catalog.clear();
    for(size_t i=0;i<config.stations.size();++i){
        Station entry;entry.spec=config.stations[i];
        entry.slot=entry.spec.native?entry.spec.native:(i<11?int(i+1):1);
        catalog.push_back(std::move(entry));
    }
    for(size_t i=0;i<catalog.size();++i)
        if(i<11||catalog[i].spec.native)ordered.push_back(int(i));
    ordered.push_back(UserTracks);
    for(size_t i=11;i<catalog.size();++i)if(!catalog[i].spec.native)ordered.push_back(int(i));
    ordered.push_back(Off);
    ready=true; // configuration and menu are usable independently of BASS
}
void PollCatalog(){
    if(!loading.valid()||loading.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
    try{
        auto loaded=loading.get();
        if(loaded.size()!=catalog.size())return;
        // Keep station/name storage stable so returned GXT pointers and menu
        // choices survive async track loading.
        for(size_t i=0;i<loaded.size();++i){
            catalog[i].tracks=std::move(loaded[i].tracks);
            catalog[i].ends=std::move(loaded[i].ends);
        }
        const auto count=std::count_if(catalog.begin(),catalog.end(),[](const Station& x){return x.Ready();});
        QueueRadioWorkerLog("Playable stations: "+std::to_string(count)+"/"+std::to_string(catalog.size()));
    }catch(const std::exception& e){QueueRadioWorkerLog(e.what());}
}
void Tick() {
    if(started)PollCatalog();
    if(!ready)return;
    const double now=Now();
    const bool menu=FrontEndMenuManager.m_bMenuActive && FrontEndMenuManager.m_nCurrentMenuPage==MENUPAGE_SOUND_SETTINGS;
    const bool blocked=ForcedAudio();
    mute=false;control=false;playerOwned=false;
    if(menu && config.menu) {
        if(!menuOpen){menuDirty=false;menuSelected=MenuChoice(FrontEndMenuManager.m_nPrefsRadioStation);savedNativePref=FrontEndMenuManager.m_nPrefsRadioStation;menuOpen=true;}
        // Native mouse/restore-default handlers may change the preference directly.
        if(FrontEndMenuManager.m_nPrefsRadioStation!=savedNativePref){
            savedNativePref=FrontEndMenuManager.m_nPrefsRadioStation;
            menuSelected=ForNative(savedNativePref);persistedMenu=menuSelected;persistedMenuProxy=savedNativePref;menuDirty=true;
        }
        playerChannel.Stop();StopAmbient();
        if(!blocked){mute=haveVolume&&(menuSelected==Off||(started&&menuChannel.Tick(worker,catalog,menuSelected,now,MusicVolume())));if(menuSelected==Off)menuChannel.Stop();}
        else menuChannel.Stop();
        return;
    }
    if(menuOpen){
        menuOpen=false;menuChannel.Stop();
        // Audio Setup changes must carry back into the vehicle, including custom
        // IDs represented by the same native preference byte.
        if(menuDirty&&vehicleRef>=0&&(Defined(menuSelected)||menuSelected==UserTracks||menuSelected==Off))SetPlayer(menuSelected);
        menuDirty=false;
    }
    if(blocked||CReplay::Mode==1||FrontEndMenuManager.m_bMenuActive||CTimer::m_UserPause||CTimer::m_CodePause) {
        playerChannel.Stop();StopAmbient();return;
    }
    if(!CPools::ms_pPedPool){playerChannel.Stop();StopAmbient();vehicleRef=-1;return;}
    CPlayerPed* ped=FindPlayerPed();
    if(!ped){playerChannel.Stop();StopAmbient();vehicleRef=-1;return;}
    CVehicle* car=ped->bInVehicle?ped->m_pVehicle:nullptr;
    bool civilian=Civilian(car)&&car->m_pDriver&&car->bEngineOn
        && ped->m_ePedState!=PEDSTATE_EXIT_CAR && ped->m_ePedState!=PEDSTATE_DRAGGED_FROM_CAR
        && ped->m_ePedState!=PEDSTATE_DIE && ped->m_ePedState!=PEDSTATE_DEAD
        && ped->m_ePedState!=PEDSTATE_ARRESTED;
    if(civilian && config.player){
        const int ref=CPools::GetVehicleRef(car);
        if(vehicleRef!=ref){
            vehicleRef=ref;
            const int id=int(car->m_vehicleAudio.m_settings.m_nRadioID);
            const int current=RadioID();
            const auto old=tunedVehicles.find(ref);
            const int native=config.autoTune&&current>=1&&current<=12?current:id;
            int fallback=config.autoTune?MenuChoice(native):ForNative(native);
            if(old!=tunedVehicles.end())fallback=old->second;
            selected=old==tunedVehicles.end()?Assigned(car,fallback):fallback;
            // Pool reference includes the generation. Bound stale records.
            if(tunedVehicles.size()>1024)tunedVehicles.clear();
            if(selected!=NativeFallback)tunedVehicles[ref]=selected;
            if(selected==UserTracks){passthroughNative=12;if(current!=12)pendingRetune=12;}
            else {passthroughNative=-1;if(Defined(selected)&&current!=NativeId(selected))pendingRetune=NativeId(selected);}
            hudUntil=now+2.5;playerChannel.Stop();
        }
        control=car->m_pDriver==ped;
        // Poll the original edge helpers once per game frame, even when stock
        // manager is off and does not reach CheckForStationRetune.
        if(control && lastInputFrame!=CTimer::m_FrameCounter){
            lastInputFrame=CTimer::m_FrameCounter;
            auto* pad=CPad::GetPad(0);
            if(pad && pad->NextStationJustUp())SetPlayer(Next(selected,1));
            else if(pad && pad->LastStationJustUp())SetPlayer(Next(selected,-1));
        }
        if(pendingRetune>=0){AudioEngine.RetuneRadio(char(pendingRetune));pendingRetune=-1;}
        const bool readyToReplace=started&&Valid(selected);
        if(readyToReplace)playerOwned=playerChannel.Tick(worker,catalog,selected,now,MusicVolume());
        else playerChannel.Stop();
        mute=playerOwned||selected==Off;
    } else {
        vehicleRef=-1;pendingRetune=-1;playerChannel.Stop();
    }
    if(!started||!config.ambient||!CPools::ms_pVehiclePool){StopAmbient();return;}
    struct Near {int ref,station;float distance,pan;};
    std::vector<Near> emitters;
    auto* pool=CPools::ms_pVehiclePool;
    const auto& origin=ped->GetPosition();
    for(int i=0;i<pool->m_nSize;++i){
        auto* v=pool->GetAt(i);
        if(!v||v==car||!Civilian(v)||!v->m_pDriver||!v->bEngineOn)continue;
        auto d=v->GetPosition()-origin;
        const float dist=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);
        if(dist>=config.distance)continue;
        auto station=Assigned(v,ForNative(v->m_vehicleAudio.m_settings.m_nRadioID));
        if(!Valid(station))continue;
        float pan=0;
        if(dist>0.01f&&ped->m_matrix){const auto& right=ped->GetRight();pan=std::clamp((d.x*right.x+d.y*right.y+d.z*right.z)/dist,-1.f,1.f);}
        emitters.push_back({CPools::GetVehicleRef(v),station,dist,pan});
    }
    std::sort(emitters.begin(),emitters.end(),[](const Near& a,const Near& b){return a.distance<b.distance;});
    if(emitters.size()>size_t(config.maxCars))emitters.resize(config.maxCars);
    for(auto it=ambient.begin();it!=ambient.end();) {
        if(std::none_of(emitters.begin(),emitters.end(),[&](const Near& n){return n.ref==it->first;}))it=ambient.erase(it);
        else ++it;
    }
    // Avoid doubling synchronized copies of the very same station: retain the
    // closest emitter, including the listener's own active radio.
    std::set<int> heard;if(playerOwned)heard.insert(selected);
    for(auto& n:emitters){
        if(!heard.insert(n.station).second){ambient.erase(n.ref);continue;}
        float gain=std::clamp((config.distance-n.distance)/(config.distance-config.fullVolumeDistance),0.f,1.f);
        gain*=gain;
        ambient[n.ref].Tick(worker,catalog,n.station,now,MusicVolume()*config.ambientVolume*gain*(car?config.insideVolume:1.f),n.pan);
    }
}
void __fastcall VolumeHook(CAEAudioHardware* self,void*,short channel,unsigned short sub,float db,unsigned char flags) {
    reinterpret_cast<void(__thiscall*)(CAEAudioHardware*,short,unsigned short,float,unsigned char)>(NativeVolume)(self,channel,sub,mute?-100.f:db,flags);
}
bool Input(CPad* pad,int direction) {
    auto addr=direction>0?NativeNext:NativePrev;
    const bool pressed=reinterpret_cast<bool(__thiscall*)(CPad*)>(addr)(pad);
    if(!InterlockedCompareExchange(&hooksReady,0,0)||!control)return pressed;
    if(pressed&&lastInputFrame!=CTimer::m_FrameCounter){
        lastInputFrame=CTimer::m_FrameCounter;SetPlayer(Next(selected,direction));
    }
    return false;
}
bool __fastcall NextHook(CPad* p,void*){return Input(p,1);}
bool __fastcall PrevHook(CPad* p,void*){return Input(p,-1);}
void __fastcall ScriptRetuneHook(CAudioEngine* self,void*,char native) {
    reinterpret_cast<void(__thiscall*)(CAudioEngine*,char)>(NativeRetune)(self,native);
    if(InterlockedCompareExchange(&hooksReady,0,0)&&ready&&config.player&&config.script&&vehicleRef>=0){
        selected=ForNative(native);passthroughNative=native==12?12:-1;
        pendingRetune=-1;playerChannel.Stop();
        if(selected!=NativeFallback)tunedVehicles[vehicleRef]=selected;
        hudUntil=Now()+2.5;
    }
}
void Start();
void Frame(){
    if(!InterlockedCompareExchange(&hooksReady,0,0)||shutdownRequested)return;
    // Both game-process and frontend service can reach this in the same
    // frame. The timer counter also advances in FrontendIdle.
    if(lastTickFrame==CTimer::m_FrameCounter)return;
    lastTickFrame=CTimer::m_FrameCounter;
    if(!started&&clock_type::now()>=nextStart)Start();
    if(started)sa_radio::bass::BASS_SetDevice(bassDevice);
    Tick();
}
void __cdecl GameProcessHook(){
    reinterpret_cast<void(__cdecl*)()>(gameProcessTarget)();
    Frame();
}
template<size_t Slot> void __fastcall ServiceHook(CAudioEngine* self,void*) {
    Frame();
    reinterpret_cast<void(__thiscall*)(CAudioEngine*)>(serviceTargets[Slot])(self);
}
void __fastcall ScrollHook(CMenuManager* self,void*,char direction) {
    if(InterlockedCompareExchange(&hooksReady,0,0)&&ready&&config.menu&&!ForcedAudio()&&direction){
        if(!menuOpen){menuDirty=false;menuSelected=MenuChoice(self->m_nPrefsRadioStation);savedNativePref=self->m_nPrefsRadioStation;menuOpen=true;}
        SetMenu(Next(menuSelected,direction));
    }else reinterpret_cast<void(__thiscall*)(CMenuManager*,char)>(NativeScroll)(self,direction);
}
char* __fastcall NameHook(CAudioEngine* self,void*,char native) {
    Frame();
    if(InterlockedCompareExchange(&hooksReady,0,0)&&ready&&config.menu&&menuOpen&&(Defined(menuSelected)||menuSelected==Off))return const_cast<char*>(Name(menuSelected));
    return reinterpret_cast<char*(__thiscall*)(CAudioEngine*,char)>(NativeName)(self,native);
}
void FontText(float x,float y,float sx,float sy,const char* label,CRGBA rgba) {
    CFont::SetBackground(false,false);CFont::SetProportional(true);
    CFont::SetOrientation(ALIGN_CENTER);CFont::SetFontStyle(FONT_MENU);
    CFont::SetScale(sx,sy);CFont::SetColor(rgba);CFont::SetDropShadowPosition(0);
    CFont::PrintString(x,y,label);
}
RwTexture* Icon(int station) {
    if(!Defined(station))return nullptr;
    if(!logosLoaded){
        logosLoaded=true;
        const auto folder=scriptsDir/"SA.AmbientRadio"/"icons";
        std::error_code ec;
        if(fs::is_directory(folder,ec)){
            try{logos.LoadAllSpritesFromFolder(folder.string());}catch(const std::exception&){}
        }
    }
    const auto& spec=catalog[station].spec;
    auto key=Lower(spec.name);
    auto c=logoCache.find(key);if(c!=logoCache.end())return c->second;
    auto override=config.icons.find(key);
    auto* t=(override!=config.icons.end())?logos.GetTex(fs::path(override->second).stem().string()):logos.GetTex(IconKey(spec.name));
    if(!t&&override==config.icons.end())t=logos.GetTex(spec.name);
    logoCache[key]=t;return t;
}
void DrawTexture(RwTexture* tex,float x,float y,float w,float h,CRGBA color) {
    if(!tex||!tex->raster)return;
    const float ratio=float(tex->raster->width)/(std::max)(1,tex->raster->height);
    const float dw=(std::min)(w,h*ratio),dh=dw/ratio;
    CSprite2d sprite;sprite.m_pTexture=tex;
    sprite.Draw(x+(w-dw)/2,y+(h-dh)/2,dw,dh,color);
    sprite.m_pTexture=nullptr; // non-owning; native/SpriteLoader retains ownership
}
void __fastcall PrintHook(CMenuManager* self,void*) {
    if(!InterlockedCompareExchange(&hooksReady,0,0)||!ready||!config.menu){reinterpret_cast<void(__thiscall*)(CMenuManager*)>(NativePrint)(self);return;}
    Frame();
    if(!menuOpen){menuDirty=false;menuSelected=MenuChoice(self->m_nPrefsRadioStation);savedNativePref=self->m_nPrefsRadioStation;menuOpen=true;}
    // Same two-row footprint as SA's stock grid. Additional stations get pages
    // instead of drawing into the User Track Options / Back rows.
    const float sx=float(*reinterpret_cast<int*>(0xC17044))/640.f,sy=float(*reinterpret_cast<int*>(0xC17048))/448.f;
    const auto it=std::find(ordered.begin(),ordered.end(),menuSelected);
    const size_t page=it==ordered.end()?0:size_t(it-ordered.begin())/24;
    for(size_t k=0;k<24 && page*24+k<ordered.size();++k){
        int station=ordered[page*24+k];bool active=station==menuSelected;
        const bool twoRows=ordered.size()-page*24>12;
        // Native radio option starts at y=260; Restore Defaults starts y=367.
        // Two compressed rows fit in that gap even at 640x448.
        const float x=(44.f+47.f*float(k%12))*sx,y=(twoRows?292.f+32.f*float(k/12):300.f)*sy;
        const float w=40*sx,h=(twoRows?29.f:35.f)*sy;
        const CRGBA col=config.uniform||active?CRGBA(255,255,255,255):CRGBA(255,0,0,255);
        RwTexture* t=Icon(station);
        if(!t&&station!=Off){
            int id=station==UserTracks?12:catalog[station].spec.native?catalog[station].spec.native:(station<11?catalog[station].slot:0);
            if(id>=1&&id<=12)t=self->FrontEndSprites[MENUSPRITE_RADIO_PLAYBACK+id-1].m_pTexture;
        }
        if(t)DrawTexture(t,x,y,w,h,col);
        else FontText(x+w/2,y+8*sy,.33f*sx,.52f*sy,station==Off?"OFF":Name(station),col);
        if(active&&config.uniform&&config.square){
            CRGBA white(255,255,255,255);
            CSprite2d::DrawRect(CRect(x-1,y-1,x+w+1,y+1),white);
            CSprite2d::DrawRect(CRect(x-1,y+h-1,x+w+1,y+h+1),white);
            CSprite2d::DrawRect(CRect(x-1,y,x+1,y+h),white);
            CSprite2d::DrawRect(CRect(x+w-1,y,x+w+1,y+h),white);
        }
    }
    if(ordered.size()>24){
        const std::string text=std::to_string(page+1)+"/"+std::to_string((ordered.size()+23)/24);
        FontText(320*sx,279*sy,.4f*sx,.6f*sy,text.c_str(),CRGBA(255,255,255,255));
    }
}
void __fastcall HudHook(CAudioEngine* self,void*) {
    if(!InterlockedCompareExchange(&hooksReady,0,0)||!ready||!config.player||!control||vehicleRef<0||selected==UserTracks||(!Defined(selected)&&selected!=Off)){
        reinterpret_cast<void(__thiscall*)(CAudioEngine*)>(NativeHud)(self);return;
    }
    if(Now()>hudUntil)return;
    const float sx=float(*reinterpret_cast<int*>(0xC17044))/640.f,sy=float(*reinterpret_cast<int*>(0xC17048))/448.f;
    if(config.hud)if(auto* t=Icon(selected)){
        const float screenH=448*sy,screenW=640*sx,side=screenH*config.iconScale;
        DrawTexture(t,(screenW-side*2)/2,screenH*config.iconY,side*2,side,CRGBA(255,255,255,255));return;
    }
    FontText(320*sx,22*sy,.65f*sx,1.15f*sy,Name(selected),CRGBA(255,255,255,255));
}
NativeLists CopyNativeLists() {
    NativeLists out;
    const auto* counts=reinterpret_cast<const int*>(0x8C9010);
    const auto* songs=reinterpret_cast<const int*>(0x8C9040);
    const auto* intros=reinterpret_cast<const int*>(0x8C9610);
    const auto* outros=reinterpret_cast<const int*>(0x8CA1B0);
    if(!Readable(0x8C9010,48)||!Readable(0x8C9040,12*31*4)||!Readable(0x8C9610,12*31*8)||!Readable(0x8CA1B0,12*31*8))return out;
    auto add=[](std::vector<int>& dst,int id){if(id>=0&&id<1922)dst.push_back(id);};
    for(int id=1;id<=11;++id) {
        if(counts[id]<1||counts[id]>31)continue;
        for(int n=0;n<counts[id];++n) {
            int index=id*31+n;
            add(out[id],intros[index*2]);add(out[id],songs[index]);add(out[id],outros[index*2]);
        }
    }
    return out;
}
void Shutdown() {
    shutdownRequested=true;
    mute=control=playerOwned=false;
    started=ready=false;vehicleRef=-1;menuOpen=false;
    playerChannel.Stop();menuChannel.Stop();StopAmbient();worker.Stop();loading={};
    if(logosLoaded)logos.Clear();
    logosLoaded=false;logoCache.clear();catalog.clear();ordered.clear();tunedVehicles.clear();
    if(ownedBass)sa_radio::bass::BASS_Free();
    ownedBass=false;
    sa_radio::bass::Unload();
    QueueRadioWorkerLog("Normal shutdown");
}
void __cdecl ShutdownHook(){
    if(InterlockedCompareExchange(&hooksReady,0,0))Shutdown();
    reinterpret_cast<void(__cdecl*)()>(shutdownTarget)();
}
std::string PathText(const fs::path& p){
    const auto bytes=p.u8string();return std::string(reinterpret_cast<const char*>(bytes.data()),bytes.size());
}
bool PreparePaths(){
    gameDir=fs::path(gameFolder);
    asiDir=fs::path(moduleFolder);
    if(gameDir.empty()||asiDir.empty())return false;
    if(!ExistingIni(iniFile))EnsureIni(iniFile);
    const fs::path path(iniFile);
    scriptsDir=path.parent_path(); // assets are relative to the actual config
    if(scriptsDir.empty())scriptsDir=asiDir;
    logPath=scriptsDir/"SA.AmbientRadio.log";
    {std::ofstream log(logPath,std::ios::trunc);}
    // Explicit Win32 reading uses precisely the same path as creation.
    std::string data;
    HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f!=INVALID_HANDLE_VALUE){
        LARGE_INTEGER size{};
        if(GetFileSizeEx(f,&size)&&size.QuadPart>=0&&size.QuadPart<=1024*1024){
            data.resize(size_t(size.QuadPart));DWORD read=0;
            if(!ReadFile(f,data.data(),DWORD(data.size()),&read,nullptr)||read!=data.size())data.clear();
        }
        CloseHandle(f);
    }
    if(data.empty())data=DefaultIni();
    std::istringstream input(data);config=ParseConfig(input);
    BuildStationList();
    QueueRadioWorkerLog("Configured "+std::to_string(config.stations.size())+" stations");
    return true;
}
void Start() {
    if(started||shutdownRequested)return;
    nextStart=clock_type::now()+std::chrono::seconds(2);
    HMODULE pin=nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&Start),&pin);
    if(!config.ambient&&!config.player&&!config.menu)return;
    try{
        std::string error;
        // Prefer the ASI's actual directory (also ModLoader installations),
        // then scripts, then game root. Never resolve the shared bass.dll.
        for(const auto& dir: {asiDir,scriptsDir,gameDir}){
            if(dir.empty())continue;
            const auto path=dir/"bass2.dll";
            if(sa_radio::bass::LoadPrivate(path,error)){
                QueueRadioWorkerLog("Loaded private BASS: "+PathText(path)+"; ABI "+Hex(sa_radio::bass::BASS_GetVersion()));
                break;
            }
            QueueRadioWorkerLog(PathText(path)+": "+error);
        }
        if(!sa_radio::bass::module){
            QueueRadioWorkerLog("Private bass2.dll unavailable; native audio retained");return;
        }
        if(!sa_radio::bass::BASS_Init(-1,44100,0,nullptr,nullptr)){
            const int code=sa_radio::bass::BASS_ErrorGetCode();
            if(code!=BASS_ERROR_ALREADY){
                QueueRadioWorkerLog("BASS_Init failed, error "+std::to_string(code)+"; native radio retained");
                sa_radio::bass::Unload();return;
            }
        }else ownedBass=true;
        bassDevice=sa_radio::bass::BASS_GetDevice();
        if(bassDevice==DWORD(-1)){
            QueueRadioWorkerLog("BASS returned no playback device");if(ownedBass)sa_radio::bass::BASS_Free();ownedBass=false;sa_radio::bass::Unload();return;
        }
        QueueRadioWorkerLog("BASS initialized on device "+std::to_string(bassDevice));
        worker.Start(bassDevice);
        auto lists=CopyNativeLists();
        for(size_t i=1;i<lists.size();++i)QueueRadioWorkerLog("Native station "+std::to_string(i)+": "+std::to_string(lists[i].size())+" table entries");
        const auto currentConfig=config;const auto game=gameDir;const auto scripts=scriptsDir;
        loading=worker.Post([lists,currentConfig,game,scripts]{return LoadCatalog(currentConfig,game,scripts,lists);});
        started=true;
        QueueRadioWorkerLog("Archive catalog queued");
    }catch(const std::exception& e){QueueRadioWorkerLog(std::string("Startup failed: ")+e.what());worker.Stop();if(ownedBass)sa_radio::bass::BASS_Free();ownedBass=false;sa_radio::bass::Unload();}
}
constexpr std::array<uintptr_t,4> ServiceSites={0x53E7BC,0x53E98B,0x576C22,0x576F3D};
bool ValidateLayout(bool verbose){
    // Do not depend on Plugin-SDK's fragile 0x401000 entry fingerprint or
    // dereference addresses in a non-game host. Multiple independent native
    // CALLs plus the expected data ranges anchor the classic 1.0 US layout.
    if(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))!=0x400000||
       !GameAddress(0x401000,4)||!GameAddress(0x8C9010,48)||
       !GameAddress(0x8C9040,12*31*4)||!GameAddress(0x8C9610,12*31*8)||
       !GameAddress(0x8CA1B0,12*31*8)||!GameAddress(0xB74490,8)||
       !GameAddress(0xBA6748,sizeof(CMenuManager))||!GameAddress(0xC17044,8)){
        if(verbose)QueueRadioWorkerLog("Executable layout not ready/unsupported; no game memory patched");return false;
    }
    uint32_t entry=0;std::memcpy(&entry,reinterpret_cast<void*>(0x401000),4);
    if(verbose)QueueRadioWorkerLog("Executable fingerprint at 0x401000: "+Hex(entry));
    const bool known=entry==0x53EC8B55||entry==0x16197BE9;
    const std::array<std::pair<uintptr_t,uintptr_t>,14> anchors={{
        {GameProcessSite,NativeGameProcess},{0x4EA258,NativeVolume},{0x4EB72A,NativeNext},{0x4EB753,NativePrev},
        {0x53E7BC,NativeService},{0x53E98B,NativeService},{0x576C22,NativeService},{0x576F3D,NativeService},
        {0x5771AD,NativeScroll},{0x579538,NativePrint},{0x579DCC,NativeName},
        {0x53E4FA,NativeHud},{0x47BEDE,NativeRetune},{0x489BA2,NativeRetune}
    }};
    size_t matches=0;
    for(const auto& a:anchors)if(CallTarget(a.first)==a.second)++matches;
    if(verbose||matches>=(known?3u:5u))QueueRadioWorkerLog(std::string(known?"Known 1.0 US entry fingerprint":"Modified/unknown entry fingerprint")
        +"; "+std::to_string(matches)+"/"+std::to_string(anchors.size())+" original CALL anchors matched");
    if(matches<(known?3u:5u)){
        if(verbose)QueueRadioWorkerLog("Insufficient classic SA address evidence; waiting for executable");return false;
    }
    return true;
}
void InstallRuntimeHooks(){
            HMODULE pinned=nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(&ValidateLayout),&pinned);
            gameProcessTarget=CallTarget(GameProcessSite);
            if(Executable(gameProcessTarget))
                gameProcess=Install("Game process",{{GameProcessSite,gameProcessTarget,reinterpret_cast<void*>(GameProcessHook)}});
            // Individual audio service call sites: preserve another plugin's
            // existing executable CALL destination rather than overwriting it.
            const std::array<void*,4> serviceHooks={
                reinterpret_cast<void*>(ServiceHook<0>),reinterpret_cast<void*>(ServiceHook<1>),
                reinterpret_cast<void*>(ServiceHook<2>),reinterpret_cast<void*>(ServiceHook<3>)
            };
            for(size_t i=0;i<ServiceSites.size();++i){
                const auto site=ServiceSites[i],previous=CallTarget(site);
                if(!Executable(previous)){
                    QueueRadioWorkerLog("Service "+Hex(site)+": no executable CALL destination; skipped");continue;
                }
                serviceTargets[i]=previous;
                if(previous!=NativeService)QueueRadioWorkerLog("Service "+Hex(site)+": chaining existing destination "+Hex(previous));
                if(Install("Audio service",{{site,previous,serviceHooks[i]}})){
                    if(i<2)gameService=true;else menuService=true;
                }
            }
            if(config.player||config.menu)haveVolume=Install("Native radio volume",{
                {0x4EA258,NativeVolume,reinterpret_cast<void*>(VolumeHook)}});
            if((gameProcess||gameService)&&haveVolume&&config.player)haveInputs=Install("Station input",{
                {0x4EB72A,NativeNext,reinterpret_cast<void*>(NextHook)},
                {0x4EB753,NativePrev,reinterpret_cast<void*>(PrevHook)}});
            if(config.menu){
                haveMenuDraw=Install("Radio logos",{{0x579538,NativePrint,reinterpret_cast<void*>(PrintHook)}});
                haveMenuName=Install("Radio names",{{0x579DCC,NativeName,reinterpret_cast<void*>(NameHook)}});
                if(haveMenuDraw||haveMenuName)
                    haveMenuScroll=Install("Radio selection",{{0x5771AD,NativeScroll,reinterpret_cast<void*>(ScrollHook)}});
                haveMenu=haveMenuDraw||haveMenuName;
            }
            config.ambient=config.ambient&&(gameProcess||gameService);
            config.player=config.player&&(gameProcess||gameService)&&haveVolume&&haveInputs;
            config.menu=config.menu&&haveMenu;
            if(config.player){
                haveHud=Install("Radio HUD",{{0x53E4FA,NativeHud,reinterpret_cast<void*>(HudHook)}});
                if(config.script){
                    Install("SCM retune A",{{0x47BEDE,NativeRetune,reinterpret_cast<void*>(ScriptRetuneHook)}});
                    Install("SCM retune B",{{0x489BA2,NativeRetune,reinterpret_cast<void*>(ScriptRetuneHook)}});
                }
            }
            // SDK metadata identifies ShutdownRenderWare at this CALL. Chain a
            // compatible pre-existing CALL, but do not overwrite a JMP/NOP.
            shutdownTarget=CallTarget(0x53D910);
            if(Executable(shutdownTarget))
                Install("RenderWare shutdown",{{0x53D910,shutdownTarget,reinterpret_cast<void*>(ShutdownHook)}});
            else QueueRadioWorkerLog("RenderWare shutdown CALL unavailable");
            QueueRadioWorkerLog("Effective features: ambient="+std::to_string(config.ambient)
                +" player="+std::to_string(config.player)+" menu="+std::to_string(config.menu)
                +" HUD hook="+std::to_string(haveHud));


}
bool IsGameCandidate(){
    wchar_t image[PathCapacity]{};GetModuleFileNameW(nullptr,image,PathCapacity);
    auto name=fs::path(image).filename().wstring();
    for(auto& c:name)c=static_cast<wchar_t>(std::towlower(c));
    return name.rfind(L"gta_sa",0)==0||name.rfind(L"gta-sa",0)==0||name==L"gtasa.exe"
        ||(GameAddress(0x401000,4)&&
            (*reinterpret_cast<const uint32_t*>(0x401000)==0x16197BE9||*reinterpret_cast<const uint32_t*>(0x401000)==0x53EC8B55));
}
// Only one installer may run. A partially unpacked Hoodlum image is a
// retryable state, never a permanent early exit. BASS/catalog work is independent;
// actual game operations execute only from the native frame hooks.
bool TryBootstrap(bool verbose){
    if(InterlockedCompareExchange(&bootstrapFinished,0,0))return true;
    if(InterlockedCompareExchange(&bootstrapBusy,1,0))return false;
    struct Release {~Release(){InterlockedExchange(&bootstrapBusy,0);}} release;
    if(InterlockedCompareExchange(&bootstrapFinished,0,0))return true;
    try{
        if(!pathsPrepared){
            pathsPrepared=PreparePaths();
            if(!pathsPrepared){QueueRadioWorkerLog("Cannot determine game path");InterlockedExchange(&bootstrapFinished,1);return true;}
        }
        if(!ValidateLayout(verbose))return false;
        InstallRuntimeHooks();
        if(gameProcess||gameService||menuService||haveMenu){
            // Load BASS and schedule the archive catalog before any game
            // callback. A transient device failure is retried by Frame().
            Start();
            InterlockedExchange(&hooksReady,1);
        }
        InterlockedExchange(&bootstrapFinished,1);

        return true;
    }catch(const std::exception& e){
        QueueRadioWorkerLog(std::string("Bootstrap failed: ")+e.what());
        InterlockedExchange(&bootstrapFinished,1);return true;
    }
}
DWORD WINAPI BootstrapWorker(void* heldModule){
    // Modern UAL calls InitializeASI synchronously after LoadLibrary returns.
    // The fallback supports legacy loaders and waits out an early packed image.
    Sleep(20);
    if(!InterlockedCompareExchange(&bootstrapFinished,0,0)){

        const bool candidate=IsGameCandidate();
        const unsigned attempts=candidate?150:1;
        for(unsigned i=0;i<attempts;++i){
            if(TryBootstrap(i==0||i+1==attempts))break;
            if(i+1<attempts)Sleep(200);
        }
        if(!InterlockedCompareExchange(&bootstrapFinished,0,0)){
            QueueRadioWorkerLog("Bootstrap could not validate game layout; native audio retained");

            // An explicit loader callback can still retry later.
        }
    }
    FreeLibraryAndExitThread(static_cast<HMODULE>(heldModule),0);
    return 0;
}
}
extern "C" void __cdecl InitializeASI(){
    TryBootstrap(true);
}
extern "C" void WINAPI QueueRadioBootstrap(HMODULE module){
    // Retain a reference until the deferred worker exits. Never wait under the
    // loader lock; the thread begins only after process-attach returns.
    HMODULE held=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
        reinterpret_cast<LPCWSTR>(&QueueRadioBootstrap),&held)){
        return;
    }
    HANDLE thread=CreateThread(nullptr,0,BootstrapWorker,held,0,nullptr);
    if(thread){CloseHandle(thread);}
    else {
        // Do not FreeLibrary under the loader lock. A failed thread can still
        // be recovered by the InitializeASI export; the reference is harmless.

    }
    (void)module;
}
