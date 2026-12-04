#define NOMINMAX
#include "plugin.h"
#include "Audio.h"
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

using namespace sa_radio;
namespace {
std::mutex logMutex;
fs::path logPath;
}
void QueueRadioWorkerLog(const std::string& msg) {
    std::lock_guard<std::mutex> lock(logMutex);
    if(!logPath.empty()){std::ofstream f(logPath,std::ios::app);f<<msg<<'\n';}
}
namespace {
constexpr int NativeFallback=-3, UserTracks=-2, Off=-1;
constexpr uintptr_t NativeVolume=0x4D8870; // checked against CALL before redirect
constexpr uintptr_t NativeService=0x507750;
constexpr uintptr_t NativeRetune=0x507E10;
constexpr uintptr_t NativeScroll=0x573A00, NativePrint=0x5746F0, NativeName=0x507000;
constexpr uintptr_t NativeNext=0x5405B0, NativePrev=0x5405E0, NativeHud=0x507030;
using clock_type=std::chrono::steady_clock;
auto epoch=clock_type::now();
Config config;
Catalog catalog;
Worker worker;
std::future<Catalog> loading;
Channel playerChannel, menuChannel;
std::unordered_map<int,Channel> ambient;
bool started=false,ready=false,ownedBass=false,control=false,mute=false,menuOpen=false,playerOwned=false;
int vehicleRef=-1, selected=Off, menuSelected=Off, savedNativePref=0;
int passthroughNative=-1, pendingRetune=-1;
int persistedMenu=NativeFallback, persistedMenuProxy=-1;
DWORD bassDevice=0;
double hudUntil=0;
fs::path gameDir,scriptsDir;
plugin::SpriteLoader logos;
bool logosLoaded=false, menuDirty=false;
std::unordered_map<int,int> tunedVehicles;
std::unordered_map<std::string,RwTexture*> logoCache;
std::vector<int> ordered;
unsigned lastInputFrame=~0u;

double Now(){return std::chrono::duration<double>(clock_type::now()-epoch).count();}
bool Readable(uintptr_t a,size_t bytes) {
    MEMORY_BASIC_INFORMATION m{};
    return VirtualQuery(reinterpret_cast<void*>(a),&m,sizeof(m))&&m.State==MEM_COMMIT
        && !(m.Protect&(PAGE_NOACCESS|PAGE_GUARD)) && a+bytes>=a
        && a+bytes<=reinterpret_cast<uintptr_t>(m.BaseAddress)+m.RegionSize;
}
uintptr_t CallTarget(uintptr_t a) {
    if(!Readable(a,5)||*reinterpret_cast<const unsigned char*>(a)!=0xE8)return 0;
    int32_t delta;std::memcpy(&delta,reinterpret_cast<void*>(a+1),4);return a+5+delta;
}
struct Hook {uintptr_t address,target;void* replacement;};
bool Install(const std::vector<Hook>& hooks) {
    for(auto& h:hooks)if(CallTarget(h.address)!=h.target){
        QueueRadioWorkerLog("Unsupported/conflicting CALL at "+std::to_string(h.address));return false;
    }
    std::vector<Hook> written;
    for(auto& h:hooks){
        DWORD old=0;auto p=reinterpret_cast<unsigned char*>(h.address);
        if(!VirtualProtect(p,5,PAGE_EXECUTE_READWRITE,&old)){
            for(auto& x:written){DWORD a,b;auto q=reinterpret_cast<unsigned char*>(x.address);if(VirtualProtect(q,5,PAGE_EXECUTE_READWRITE,&a)){const int32_t d=int32_t(x.target-x.address-5);std::memcpy(q+1,&d,4);VirtualProtect(q,5,a,&b);FlushInstructionCache(GetCurrentProcess(),q,5);}}
            return false;
        }
        const int32_t d=int32_t(reinterpret_cast<uintptr_t>(h.replacement)-h.address-5);
        std::memcpy(p+1,&d,4);DWORD ignored;VirtualProtect(p,5,old,&ignored);
        FlushInstructionCache(GetCurrentProcess(),p,5);written.push_back(h);
    }
    return true;
}
bool Valid(int i){return i>=0&&size_t(i)<catalog.size()&&catalog[i].Ready();}
int ForNative(int id) {
    if(id==12)return UserTracks;
    if(id==13)return Off;
    if(id<1||id>11)return NativeFallback;
    for(size_t i=0;i<catalog.size();++i)if(catalog[i].slot==id&&catalog[i].spec.native==id)return int(i);
    for(size_t i=0;i<catalog.size();++i)if(catalog[i].slot==id&&i<11)return int(i);
    return NativeFallback;
}
int NativeId(int i){return i==UserTracks?12:i==Off?13:Valid(i)?catalog[i].slot:13;}
const char* Name(int i){return i==UserTracks?"User Tracks":i==Off?"Radio Off":Valid(i)?catalog[i].spec.name.c_str():"Radio Off";}
int RadioID(){return reinterpret_cast<char(__thiscall*)(CAudioEngine*)>(0x507040)(&AudioEngine);}
bool ForcedAudio(){
    return reinterpret_cast<bool(__thiscall*)(CAudioEngine*)>(0x507150)(&AudioEngine)
        || reinterpret_cast<bool(__thiscall*)(CAudioEngine*)>(0x507270)(&AudioEngine);
}
int Next(int i,int direction) {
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
        if(Valid(int(i))&&Lower(catalog[i].spec.name)==it->second)return int(i);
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
    else {pendingRetune=i==Off?1:NativeId(i);passthroughNative=-1;}
    playerChannel.Stop();
}
void SetMenu(int i) {
    menuSelected=i;menuChannel.Stop();menuDirty=true;
    const int native=NativeId(i);
    FrontEndMenuManager.m_nPrefsRadioStation=char(native);
    savedNativePref=native;persistedMenu=i;persistedMenuProxy=native;
    // Retune native User Tracks normally; custom streams never pass a custom ID.
    AudioEngine.RetuneRadio(char(native));
}
int MenuChoice(int pref){return persistedMenuProxy==pref?persistedMenu:ForNative(pref);}
void PollCatalog(){
    if(!loading.valid()||loading.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
    try{catalog=loading.get();}catch(const std::exception& e){QueueRadioWorkerLog(e.what());return;}
    for(size_t i=0;i<catalog.size()&&i<11;++i)if(Valid(int(i)))ordered.push_back(int(i));
    for(size_t i=11;i<catalog.size();++i)if(Valid(int(i))&&catalog[i].spec.native)ordered.push_back(int(i));
    if(std::none_of(catalog.begin(),catalog.end(),[](const Station& x){return x.Ready();})){QueueRadioWorkerLog("No usable radio stations; native audio remains untouched");return;}
    ordered.push_back(UserTracks);
    for(size_t i=11;i<catalog.size();++i)if(Valid(int(i))&&!catalog[i].spec.native)ordered.push_back(int(i));
    ordered.push_back(Off);ready=true;
}
void Tick() {
    if(!started)return;
    PollCatalog();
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
        if(!blocked){mute=menuSelected==Off||menuChannel.Tick(worker,catalog,menuSelected,now,MusicVolume());if(menuSelected==Off)menuChannel.Stop();}
        else menuChannel.Stop();
        return;
    }
    if(menuOpen){
        menuOpen=false;menuChannel.Stop();
        // Audio Setup changes must carry back into the vehicle, including custom
        // IDs represented by the same native preference byte.
        if(menuDirty&&vehicleRef>=0&&(Valid(menuSelected)||menuSelected==UserTracks||menuSelected==Off))SetPlayer(menuSelected);
        menuDirty=false;
    }
    if(blocked||CReplay::Mode==1||FrontEndMenuManager.m_bMenuActive||CTimer::m_UserPause||CTimer::m_CodePause) {
        playerChannel.Stop();StopAmbient();return;
    }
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
            else {passthroughNative=-1;if(Valid(selected)&&current!=NativeId(selected))pendingRetune=NativeId(selected);}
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
        const bool readyToReplace=Valid(selected);
        if(readyToReplace)playerOwned=playerChannel.Tick(worker,catalog,selected,now,MusicVolume());
        else playerChannel.Stop();
        mute=playerOwned||selected==Off;
    } else {
        vehicleRef=-1;pendingRetune=-1;playerChannel.Stop();
    }
    if(!config.ambient||!CPools::ms_pVehiclePool){StopAmbient();return;}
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
    if(!control)return pressed;
    if(pressed&&lastInputFrame!=CTimer::m_FrameCounter){
        lastInputFrame=CTimer::m_FrameCounter;SetPlayer(Next(selected,direction));
    }
    return false;
}
bool __fastcall NextHook(CPad* p,void*){return Input(p,1);}
bool __fastcall PrevHook(CPad* p,void*){return Input(p,-1);}
void __fastcall ScriptRetuneHook(CAudioEngine* self,void*,char native) {
    reinterpret_cast<void(__thiscall*)(CAudioEngine*,char)>(NativeRetune)(self,native);
    if(ready&&config.player&&config.script&&vehicleRef>=0){
        selected=ForNative(native);passthroughNative=native==12?12:-1;
        pendingRetune=-1;playerChannel.Stop();
        if(selected!=NativeFallback)tunedVehicles[vehicleRef]=selected;
        hudUntil=Now()+2.5;
    }
}
void __fastcall ServiceHook(CAudioEngine* self,void*) {
    Tick();
    reinterpret_cast<void(__thiscall*)(CAudioEngine*)>(NativeService)(self);
}
void __fastcall ScrollHook(CMenuManager* self,void*,char direction) {
    if(ready&&config.menu&&!ForcedAudio()&&direction){
        if(!menuOpen){menuDirty=false;menuSelected=MenuChoice(self->m_nPrefsRadioStation);savedNativePref=self->m_nPrefsRadioStation;menuOpen=true;}
        SetMenu(Next(menuSelected,direction));
    }else reinterpret_cast<void(__thiscall*)(CMenuManager*,char)>(NativeScroll)(self,direction);
}
char* __fastcall NameHook(CAudioEngine* self,void*,char native) {
    if(ready&&config.menu&&menuOpen&&(Valid(menuSelected)||menuSelected==Off))return const_cast<char*>(Name(menuSelected));
    return reinterpret_cast<char*(__thiscall*)(CAudioEngine*,char)>(NativeName)(self,native);
}
void FontText(float x,float y,float sx,float sy,const char* label,CRGBA rgba) {
    CFont::SetBackground(false,false);CFont::SetProportional(true);
    CFont::SetOrientation(ALIGN_CENTER);CFont::SetFontStyle(FONT_MENU);
    CFont::SetScale(sx,sy);CFont::SetColor(rgba);CFont::SetDropShadowPosition(0);
    CFont::PrintString(x,y,label);
}
RwTexture* Icon(int station) {
    if(!Valid(station))return nullptr;
    if(!logosLoaded){logosLoaded=true;logos.LoadAllSpritesFromFolder((scriptsDir/"SA.AmbientRadio"/"icons").string());}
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
char __fastcall PrintHook(CMenuManager* self,void*) {
    if(!ready||!config.menu)return reinterpret_cast<char(__thiscall*)(CMenuManager*)>(NativePrint)(self);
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
            int id=station==UserTracks?12:catalog[station].spec.native;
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
    return 0;
}
void __fastcall HudHook(CAudioEngine* self,void*) {
    if(!ready||!config.player||!control||vehicleRef<0||selected==UserTracks||(!playerOwned&&selected!=Off)){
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
    mute=control=playerOwned=false;
    started=ready=false;vehicleRef=-1;menuOpen=false;
    playerChannel.Stop();menuChannel.Stop();StopAmbient();worker.Stop();loading={};
    logos.Clear();logosLoaded=false;logoCache.clear();catalog.clear();ordered.clear();tunedVehicles.clear();
    if(ownedBass)BASS_Free();ownedBass=false;
}
void Start() {
    if(started)return;
    char exe[MAX_PATH]={};GetModuleFileNameA(nullptr,exe,MAX_PATH);gameDir=fs::path(exe).parent_path();
    scriptsDir=gameDir/"scripts";std::error_code ec;fs::create_directories(scriptsDir,ec);
    logPath=scriptsDir/"SA.AmbientRadio.log";
    {std::ofstream clear(logPath);}
    config=ReadConfig(scriptsDir/"SA.AmbientRadio.ini");
    if(!BASS_Init(-1,44100,0,nullptr,nullptr)){
        if(BASS_ErrorGetCode()!=BASS_ERROR_ALREADY){QueueRadioWorkerLog("BASS_Init failed; native radio retained");return;}
    }else ownedBass=true;
    bassDevice=BASS_GetDevice();
    worker.Start(bassDevice);epoch=clock_type::now();
    auto lists=CopyNativeLists();loading=worker.Post([lists]{return LoadCatalog(config,gameDir,scriptsDir,lists);});
    started=true;
}
struct Plugin {
    Plugin() {
        if(plugin::GetGameVersion()!=GAME_10US_HOODLUM && plugin::GetGameVersion()!=GAME_10US_COMPACT)return;
        // All native CALL targets verified as one transaction. No partial setup
        // if another ASI has already replaced one of our integration points.
        const std::vector<Hook> hooks={
            {0x4EA258,NativeVolume,reinterpret_cast<void*>(VolumeHook)},
            {0x4EB72A,NativeNext,reinterpret_cast<void*>(NextHook)},
            {0x4EB753,NativePrev,reinterpret_cast<void*>(PrevHook)},
            {0x53E7BC,NativeService,reinterpret_cast<void*>(ServiceHook)},
            {0x53E98B,NativeService,reinterpret_cast<void*>(ServiceHook)},
            {0x576C22,NativeService,reinterpret_cast<void*>(ServiceHook)},
            {0x576F3D,NativeService,reinterpret_cast<void*>(ServiceHook)},
            {0x5771AD,NativeScroll,reinterpret_cast<void*>(ScrollHook)},
            {0x579538,NativePrint,reinterpret_cast<void*>(PrintHook)},
            {0x579DCC,NativeName,reinterpret_cast<void*>(NameHook)},
            {0x53E4FA,NativeHud,reinterpret_cast<void*>(HudHook)},
            {0x47BEDE,NativeRetune,reinterpret_cast<void*>(ScriptRetuneHook)},
            {0x489BA2,NativeRetune,reinterpret_cast<void*>(ScriptRetuneHook)}
        };
        char exe[MAX_PATH]={};GetModuleFileNameA(nullptr,exe,MAX_PATH);
        const auto folder=fs::path(exe).parent_path()/"scripts";std::error_code ec;fs::create_directories(folder,ec);
        logPath=folder/"SA.AmbientRadio.log";
        if(!Install(hooks)){QueueRadioWorkerLog("Hooks were not installed; original audio retained");return;}
        plugin::Events::initRwEvent+=Start;
        plugin::Events::shutdownRwEvent+=Shutdown;
    }
} pluginInstance;
}
