#include "../source/Config.h"
#include "../source/Timeline.h"
#include <cassert>
#include <iostream>
using namespace sa_radio;
static void Put(std::array<uint8_t,12>& a,size_t at,uint32_t v){
    for(size_t i=0;i<4;++i)a[at+i]=uint8_t(v>>(i*8));
}
int main() {
    const auto root=fs::temp_directory_path()/"sa-ambient-radio-tests";
    fs::remove_all(root);fs::create_directories(root/"audio"/"CONFIG");fs::create_directories(root/"audio"/"streams");
    {
        std::array<char,16> pack{};std::memcpy(pack.data(),"AA",2);
        std::ofstream p(root/"audio"/"CONFIG"/"STRMPAKS.DAT",std::ios::binary);p.write(pack.data(),pack.size());
        std::array<uint8_t,12> row{};Put(row,4,3);Put(row,8,33);
        std::ofstream f(root/"audio"/"CONFIG"/"TRAKLKUP.DAT",std::ios::binary);f.write(reinterpret_cast<char*>(row.data()),row.size());
        row[0]=99;f.write(reinterpret_cast<char*>(row.data()),row.size());
        std::vector<uint8_t> bytes(StreamHeaderSize+3+33,0);
        std::array<uint8_t,33> plaintext{};for(size_t i=0;i<plaintext.size();++i)plaintext[i]=uint8_t(i+10);
        std::memcpy(bytes.data()+StreamHeaderSize+3,plaintext.data(),plaintext.size());
        Transform(bytes.data()+StreamHeaderSize+3,plaintext.size(),StreamHeaderSize+3);
        std::ofstream a(root/"audio"/"streams"/"AA",std::ios::binary);a.write(reinterpret_cast<char*>(bytes.data()),bytes.size());
    }
    ArchiveIndex idx;assert(idx.Open(root));auto source=idx.Track(0);
    assert(source.start==StreamHeaderSize+3 && source.size==33 && source.encrypted);
    assert(idx.Track(-1).path.empty() && idx.Track(1).path.empty() && idx.Track(2).path.empty());
    BoundedStream stream;assert(stream.Open(source));
    std::array<uint8_t,64> out{};assert(stream.Read(out.data(),out.size())==33);assert(stream.Read(out.data(),1)==0);
    for(size_t i=0;i<33;++i)assert(out[i]==i+10);
    assert(stream.Seek(15));assert(stream.Read(out.data(),5)==5);assert(out[0]==25&&out[4]==29);
    assert(!stream.Seek(34));source.size=1000;BoundedStream bad;assert(!bad.Open(source));
    std::array<uint8_t,16> key{};Transform(key.data(),key.size(),0);
    assert(key[0]==0xea&&key[1]==0x3a&&key[2]==0xc4&&key[15]==0xf1);
    auto p=Locate({10,30,40},45);assert(p.track==0&&p.seconds==5);
    p=Locate({10,30,40},10);assert(p.track==1&&p.seconds==0);
    p=Locate({10,30,40},-1);assert(p.track==2&&p.seconds==9);
    assert(Cycle(0,-1,15)==14 && Cycle(14,1,15)==0);
    auto ini=root/"test.ini";
    auto c=ReadConfig(ini);assert(c.stations.size()==11&&c.stations[10].native==11);
    assert(DefaultIni().find("FROG FM")==std::string::npos&&DefaultIni().find("BALLS FM")==std::string::npos);
    {std::ofstream f(ini);f<<"[SETTINGS]\nMenuRadioUniformHighlight=0\nMenuRadioSelectionSquare=1\n[STATIONS]\nRenamed Station | SA:3\nAdded FM | radio.wav\n[STATIONICONS]\nAdded FM | added\n[STARTOFFSET]\nAdded FM | -10\n[VEHICLES]\n400 | Added FM\n[NORADIO]\n401\n";}
    c=ReadConfig(ini);assert(c.stations.size()==2&&c.stations[0].name=="Renamed Station"&&c.stations[0].native==3);
    assert(c.stations[1].offset==-10&&c.icons["added fm"]=="added"&&c.vehicles[400]=="added fm"&&c.noRadio.count(401));
    assert(!c.uniform&&c.square&&IconKey("CSR 103.9")=="csr1039");
    // On Windows stream still owns open file; scope cleanup performed by OS.
    std::cout<<"PASS: encrypted archive index, bounded reads, absolute key, timeline, custom names, config\n";
}
