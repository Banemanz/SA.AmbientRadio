// Exercise encrypted native Ogg + loose custom audio through the exact
// production archive, catalog, worker, and playback channel on real BASS.
#include "../source/Audio.h"
#include "ogg_fixture.h"
#include <cassert>
#include <iostream>
#include <thread>
using namespace sa_radio;
void QueueRadioWorkerLog(const std::string& s){std::cout<<s<<'\n';}
int main(){
    const auto root=fs::absolute("catalog-fixture");
    fs::remove_all(root);
    fs::create_directories(root/"audio"/"CONFIG");
    fs::create_directories(root/"audio"/"streams");
    constexpr uint32_t base=17;
    constexpr size_t oggSize=sizeof(TestOgg);
    {
        std::array<char,16> pack{};pack[0]='A';pack[1]='A';
        std::ofstream p(root/"audio"/"CONFIG"/"STRMPAKS.DAT",std::ios::binary);p.write(pack.data(),pack.size());
        std::array<uint8_t,12> row{};
        auto le=[&](int at,uint32_t n){for(int i=0;i<4;++i)row[at+i]=uint8_t(n>>(i*8));};
        le(4,base);le(8,oggSize);
        std::ofstream lookup(root/"audio"/"CONFIG"/"TRAKLKUP.DAT",std::ios::binary);lookup.write(reinterpret_cast<char*>(row.data()),row.size());
        std::vector<unsigned char> encrypted(base+StreamHeaderSize+oggSize);
        std::copy(std::begin(TestOgg),std::end(TestOgg),encrypted.begin()+base+StreamHeaderSize);
        // Independent native key, not the decoder under test.
        constexpr unsigned char key[]={0xea,0x3a,0xc4,0xa1,0x9a,0xa8,0x14,0xf3,0x48,0xb0,0xd7,0x23,0x9d,0xe8,0xff,0xf1};
        for(size_t i=0;i<encrypted.size();++i)encrypted[i]^=key[i&15];
        std::ofstream archive(root/"audio"/"streams"/"AA",std::ios::binary);archive.write(reinterpret_cast<char*>(encrypted.data()),encrypted.size());
        std::ofstream loose(root/"custom.ogg",std::ios::binary);loose.write(reinterpret_cast<const char*>(TestOgg),oggSize);
    }
    std::string err;
    assert(sa_radio::bass::LoadPrivate(fs::absolute("bass2.dll"),err));
    assert(sa_radio::bass::BASS_Init(0,44100,0,nullptr,nullptr));
    const auto device=sa_radio::bass::BASS_GetDevice();
    Worker worker;worker.Start(device);
    Config config;config.stations={{"Renamed Native","SA:1",1,0},{"Custom FM","custom.ogg",0,0}};
    NativeLists lists;lists[1]={0};
    auto future=worker.Post([=]{return LoadCatalog(config,root,root,lists);});
    assert(future.wait_for(std::chrono::seconds(10))==std::future_status::ready);
    auto catalog=future.get();
    assert(catalog.size()==2&&catalog[0].Ready()&&catalog[1].Ready());
    assert(catalog[0].spec.name=="Renamed Native"&&catalog[1].spec.name=="Custom FM");
    assert(catalog[0].ends.back()>1.5&&catalog[0].ends.back()<2.5);
    // Prove decoder reads real decrypted PCM data after an arbitrary seek.
    auto decoded=OpenSource(catalog[0].tracks[0],BASS_STREAM_DECODE);
    assert(decoded.handle);
    assert(sa_radio::bass::BASS_ChannelSetPosition(decoded.handle,sa_radio::bass::BASS_ChannelSeconds2Bytes(decoded.handle,.5),BASS_POS_BYTE));
    std::array<short,256> pcm{};
    assert(sa_radio::bass::BASS_ChannelGetData(decoded.handle,pcm.data(),sizeof(pcm))==sizeof(pcm));
    assert(std::any_of(pcm.begin(),pcm.end(),[](short s){return s!=0;}));
    decoded=Stream();
    // Three independent playback channels exercise ambient/player/menu path.
    Channel ambient,player,preview;
    bool a=false,p=false,m=false;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while(std::chrono::steady_clock::now()<deadline&&!(a&&p&&m)){
        a=ambient.Tick(worker,catalog,0,.5,.4f,-.5f);
        p=player.Tick(worker,catalog,0,.5,.8f);
        m=preview.Tick(worker,catalog,1,.5,.6f);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(a&&p&&m);
    ambient.Stop();player.Stop();preview.Stop();worker.Stop();
    assert(sa_radio::bass::BASS_Free());sa_radio::bass::Unload();
    fs::remove_all(root);
    std::cout<<"PASS: real encrypted Ogg catalog, renamed native/custom stations, three playback channels\n";
}
