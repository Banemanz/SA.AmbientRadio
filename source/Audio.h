#pragma once
#include "Config.h"
#include "Timeline.h"
#include "RadioStream.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

namespace sa_radio {
struct Stream {
    HSTREAM handle=0;
    explicit Stream(HSTREAM h=0):handle(h){}
    ~Stream(){if(handle)sa_radio::bass::BASS_StreamFree(handle);}
    Stream(Stream&& other) noexcept:handle(other.handle){other.handle=0;}
    Stream& operator=(Stream&& other) noexcept {
        if(this!=&other) {if(handle)sa_radio::bass::BASS_StreamFree(handle);handle=other.handle;other.handle=0;}
        return *this;
    }
    Stream(const Stream&)=delete;
    Stream& operator=(const Stream&)=delete;
};
struct ArchiveBass {
    BoundedStream file;
    std::atomic<int> refs{2};
    std::atomic<bool> closed{false};
    static void Release(ArchiveBass* p){if(p->refs.fetch_sub(1)==1)delete p;}
    static void CALLBACK Close(void* p){auto* f=static_cast<ArchiveBass*>(p);if(!f->closed.exchange(true))Release(f);}
    static QWORD CALLBACK Length(void* p){return static_cast<ArchiveBass*>(p)->file.Length();}
    static DWORD CALLBACK Read(void* b,DWORD n,void* p){auto got=static_cast<ArchiveBass*>(p)->file.Read(b,n);return got?DWORD(got):DWORD(-1);}
    static BOOL CALLBACK Seek(QWORD n,void* p){return static_cast<ArchiveBass*>(p)->file.Seek(n)?TRUE:FALSE;}
};
inline Stream OpenSource(const Source& src,DWORD flags) {
    if(!src.encrypted)return Stream(OpenBroadcastFile(src.path,flags));
    auto p=std::make_unique<ArchiveBass>();
    if(!p->file.Open(src))return Stream();
    char magic[4]={};if(p->file.Read(magic,4)!=4||std::memcmp(magic,"OggS",4)||!p->file.Seek(0))return Stream();
    auto* raw=p.release();
    const BASS_FILEPROCS procs={ArchiveBass::Close,ArchiveBass::Length,ArchiveBass::Read,ArchiveBass::Seek};
    const HSTREAM h=sa_radio::bass::BASS_StreamCreateFileUser(STREAMFILE_NOBUFFER,flags,&procs,raw);
    if(!h)ArchiveBass::Close(raw);
    ArchiveBass::Release(raw);
    return Stream(h);
}
inline double Length(HSTREAM h) {
    const auto n=sa_radio::bass::BASS_ChannelGetLength(h,BASS_POS_BYTE);
    if(n==QWORD(-1))return 0;
    const double s=sa_radio::bass::BASS_ChannelBytes2Seconds(h,n);
    return std::isfinite(s)&&s>0?s:0;
}
struct Station {
    StationSpec spec;
    int slot=0; // Native proxy radio id, never an out-of-range custom index.
    std::vector<Source> tracks;
    std::vector<double> ends;
    bool Ready()const{return !tracks.empty() && tracks.size()==ends.size();}
    void Add(const Source& src) {
        if(src.path.empty())return;
        const auto h=OpenSource(src,BASS_STREAM_DECODE);
        if(!h.handle)return;
        const double len=Length(h.handle);
        if(len<=0)return;
        tracks.push_back(src);ends.push_back(len+(ends.empty()?0:ends.back()));
    }
};
using NativeLists=std::array<std::vector<int>,12>;
using Catalog=std::vector<Station>;
inline Catalog LoadCatalog(const Config& config,const fs::path& game,const fs::path& scripts,const NativeLists& native) {
    ArchiveIndex idx;
    const bool archive=idx.Open(game);
    Catalog result;
    for(size_t i=0;i<config.stations.size();++i) {
        const auto& spec=config.stations[i];Station s; s.spec=spec;
        // Replacing a stock line with a loose file keeps its original proxy slot.
        s.slot=spec.native?spec.native:(i<11?int(i+1):1);
        if(spec.native && archive)for(int id:native[spec.native])s.Add(idx.Track(id));
        else if(!spec.native) {
            #if defined(__cpp_char8_t)
            fs::path p=fs::path(std::u8string(reinterpret_cast<const char8_t*>(spec.file.data()),spec.file.size()));
#else
            fs::path p=fs::u8path(spec.file);
#endif
            if(p.is_relative()){
                std::error_code ec;
                const auto fromGame=game/p;
                p=fs::exists(fromGame,ec)?fromGame:scripts/p;
            }
            s.Add({p,0,0,false});
        }
        QueueRadioWorkerLog("Station "+spec.name+": "+std::to_string(s.tracks.size())+" tracks, "+std::to_string(s.ends.empty()?0:s.ends.back())+" seconds");
        result.push_back(std::move(s));
    }
    return result;
}
class Worker {
    std::mutex m;std::condition_variable cv;std::deque<std::function<void()>> jobs;
    bool stopping=false;std::thread thread;
public:
    void Start(DWORD device) {
        stopping=false;
        thread=std::thread([this,device]{
            sa_radio::bass::BASS_SetDevice(device);
            for(;;){
                std::function<void()> job;
                {std::unique_lock<std::mutex> lock(m);cv.wait(lock,[this]{return stopping||!jobs.empty();});
                 if(stopping)return;job=std::move(jobs.front());jobs.pop_front();}
                job();
            }
        });
    }
    template<class F> auto Post(F f)->std::future<decltype(f())> {
        using T=decltype(f());auto task=std::make_shared<std::packaged_task<T()>>(std::move(f));auto future=task->get_future();
        {std::lock_guard<std::mutex> lock(m);jobs.emplace_back([task]{(*task)();});}
        cv.notify_one();return future;
    }
    void Stop(){
        {std::lock_guard<std::mutex> lock(m);stopping=true;jobs.clear();}
        cv.notify_one();if(thread.joinable())thread.join();
    }
    ~Worker(){Stop();}
};
class Channel {
    int station=-1;size_t track=0;
    Stream stream;
    std::future<Stream> pending;
    std::shared_ptr<std::atomic<bool>> cancel;
    double retryAfter=0;
    void Cancel(){
        if(cancel)cancel->store(true);
        cancel.reset();
        pending=std::future<Stream>();
    }
public:
    void Stop(){Cancel();stream=Stream();station=-1;retryAfter=0;}
    bool Tick(Worker& work,const Catalog& catalog,int requested,double now,float volume,float pan=0) {
        if(requested<0 || size_t(requested)>=catalog.size() || !catalog[requested].Ready()){Stop();return false;}
        volume=std::clamp(volume,0.f,1.f);
        const auto& s=catalog[requested];
        auto pos=Locate(s.ends,now+s.spec.offset);
        if(station!=requested||track!=pos.track){
            Stop();station=requested;track=pos.track;
        }
        if(stream.handle && sa_radio::bass::BASS_ChannelIsActive(stream.handle)==BASS_ACTIVE_STOPPED) {
            stream=Stream();retryAfter=0;
        }
        if(pending.valid()&&pending.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            try{stream=pending.get();}catch(...){stream=Stream();}
            cancel.reset();
            if(stream.handle){
                // Seeking after async load aligns to *current* broadcast time.
                if(s.tracks.size()==1){
                    sa_radio::bass::BASS_ChannelSetPosition(stream.handle,0,BASS_POS_LOOP);
                    sa_radio::bass::BASS_ChannelSetPosition(stream.handle,0,BASS_POS_END);
                }
                const auto n=sa_radio::bass::BASS_ChannelSeconds2Bytes(stream.handle,pos.seconds);
                if(n==QWORD(-1)||!sa_radio::bass::BASS_ChannelSetPosition(stream.handle,n,BASS_POS_BYTE)){
                    stream=Stream();retryAfter=now+2;
                }else{
                    sa_radio::bass::BASS_ChannelSetAttribute(stream.handle,BASS_ATTRIB_VOL,volume);
                    sa_radio::bass::BASS_ChannelSetAttribute(stream.handle,BASS_ATTRIB_PAN,pan);
                    if(!sa_radio::bass::BASS_ChannelPlay(stream.handle,FALSE)){stream=Stream();retryAfter=now+2;}
                }
            }else retryAfter=now+2;
        }
        if(!stream.handle && !pending.valid() && now>=retryAfter){
            const auto src=s.tracks[track];
            const DWORD flags=s.tracks.size()==1?BASS_SAMPLE_LOOP:0;
            cancel=std::make_shared<std::atomic<bool>>(false);
            auto ticket=cancel;
            pending=work.Post([src,flags,ticket]{
                if(ticket->load())return Stream();
                auto result=OpenSource(src,flags);
                if(ticket->load())return Stream();
                return result;
            });
        }
        if(stream.handle) {
            sa_radio::bass::BASS_ChannelSetAttribute(stream.handle,BASS_ATTRIB_VOL,volume);
            sa_radio::bass::BASS_ChannelSetAttribute(stream.handle,BASS_ATTRIB_PAN,pan);
        }
        return stream.handle!=0;
    }
};
}
