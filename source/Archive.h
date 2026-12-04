#pragma once
// SA PC encrypted stream archive access. No decoded game audio is written to disk.
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <cstring>

namespace sa_radio {
namespace fs = std::filesystem;
constexpr uint64_t StreamHeaderSize = 0x1F84;
constexpr std::array<uint8_t,16> Seed = {0xEA,0x3B,0xC6,0xA2,0x9E,0xAD,0x12,0xF4,0x40,0xB9,0xDD,0x28,0x91,0xE5,0xF1,0xFE};
inline void Transform(void* p, size_t n, uint64_t absolute) {
    auto* b = static_cast<uint8_t*>(p);
    for (size_t i=0;i<n;++i) {
        const auto k = static_cast<size_t>((absolute+i)&15);
        b[i] ^= static_cast<uint8_t>(Seed[k]^k);
    }
}
inline uint32_t LE32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1])<<8 | uint32_t(p[2])<<16 | uint32_t(p[3])<<24;
}
struct Source {
    fs::path path;
    uint64_t start=0, size=0;
    bool encrypted=false;
};
class BoundedStream {
    std::ifstream file;
    Source src;
    uint64_t cursor=0;
public:
    bool Open(const Source& s) {
        src=s; cursor=0;
        file.open(s.path,std::ios::binary|std::ios::ate);
        if (!file) return false;
        const auto end=file.tellg();
        if (end<0 || !s.size || s.start>uint64_t(end) || s.size>uint64_t(end)-s.start) return false;
        return Seek(0);
    }
    uint64_t Length() const { return src.size; }
    bool Seek(uint64_t pos) {
        if (pos>src.size) return false;
        file.clear(); file.seekg(static_cast<std::streamoff>(src.start+pos));
        if (!file) return false;
        cursor=pos; return true;
    }
    size_t Read(void* dst,size_t count) {
        count=static_cast<size_t>((std::min)(uint64_t(count),src.size-cursor));
        if (!count) return 0;
        file.read(static_cast<char*>(dst),static_cast<std::streamsize>(count));
        const auto got=static_cast<size_t>(file.gcount());
        if (src.encrypted) Transform(dst,got,src.start+cursor);
        cursor+=got; return got;
    }
};
class ArchiveIndex {
    std::vector<fs::path> packs;
    struct Entry { uint8_t pack; uint32_t offset,length; };
    std::vector<Entry> tracks;
public:
    bool Open(const fs::path& game) {
        packs.clear(); tracks.clear();
        std::ifstream p(game/"audio"/"CONFIG"/"STRMPAKS.DAT",std::ios::binary);
        std::ifstream t(game/"audio"/"CONFIG"/"TRAKLKUP.DAT",std::ios::binary);
        std::array<char,16> name{};
        while (p.read(name.data(),name.size())) {
            auto e=std::find(name.begin(),name.end(),'\0');
            if(e==name.end() || e==name.begin() || packs.size()>=256) return false;
            std::string str(name.begin(),e);
            if(str.find_first_of("/\\:")!=std::string::npos || str==".." || str==".") return false;
            packs.push_back(game/"audio"/"streams"/str);
        }
        if(p.gcount()!=0 || packs.empty()) return false;
        std::array<uint8_t,12> row{};
        while(t.read(reinterpret_cast<char*>(row.data()),row.size())) {
            if(tracks.size()>=100000) return false;
            tracks.push_back({row[0],LE32(row.data()+4),LE32(row.data()+8)});
        }
        return t.gcount()==0 && !tracks.empty();
    }
    Source Track(int id) const {
        if(id<0 || size_t(id)>=tracks.size()) return {};
        const auto& e=tracks[id];
        if(e.pack>=packs.size() || !e.length) return {};
        return {packs[e.pack],uint64_t(e.offset)+StreamHeaderSize,e.length,true};
    }
};
}
