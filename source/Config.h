#pragma once
#include "Archive.h"
#include <cmath>
#include <cctype>
#include <map>
#include <set>
#include <sstream>
namespace sa_radio {
inline std::string Trim(std::string s) {
    const auto a=s.find_first_not_of(" \t\r\n"),b=s.find_last_not_of(" \t\r\n");
    return a==std::string::npos?"":s.substr(a,b-a+1);
}
inline std::string Lower(std::string s) {
    for(auto& c:s)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
inline std::string IconKey(std::string s) {
    s=Lower(s); s.erase(std::remove_if(s.begin(),s.end(),[](unsigned char c){return !std::isalnum(c);}),s.end()); return s;
}
struct StationSpec { std::string name, file; int native=0; double offset=0; };
inline const std::array<const char*,11> Names={"Playback FM","K Rose","K-DST","Bounce FM","SF-UR","Radio Los Santos","Radio X","CSR 103.9","K-JAH West","Master Sounds 98.3","WCTR"};
struct Config {
    std::vector<StationSpec> stations;
    std::map<std::string,std::string> icons;
    std::map<int,std::string> vehicles;
    std::set<int> noRadio;
    bool ambient=true, player=true, menu=true, hud=false, uniform=true, square=true, autoTune=true, script=true;
    float distance=24, fullVolumeDistance=5, ambientVolume=.8f, insideVolume=.45f;
    int maxCars=6;
    float iconScale=.10f,iconY=.05f;
};
inline std::string DefaultIni() {
    std::string s="# SA.AmbientRadio - station files are relative to the game folder (scripts fallback, or absolute).\n"
      "# SA:1 through SA:11 read the installed game's native archives.\n"
      "[SETTINGS]\nAmbientRadio=1\nPlayerRadio=1\nPauseMenuRadio=1\nRadioIconHud=0\nMenuRadioUniformHighlight=1\nMenuRadioSelectionSquare=1\nRadioAutoTune=1\nScriptIntegration=1\nRadioIconScale=0.10\nRadioIconY=0.05\nAmbientRadioDistance=24\nFullVolumeDistance=5\nAmbientRadioVolume=0.8\nInsideVehicleVolume=0.45\nMaxAmbientCars=6\n\n[STATIONS]\n";
    for(size_t i=0;i<Names.size();++i)s+=std::string(Names[i])+" | SA:"+std::to_string(i+1)+"\n";
    return s+"\n[STATIONICONS]\n# Station Name | png_basename\n\n[VEHICLES]\n# model ID | Station Name\n\n[NORADIO]\n# model ID\n\n[STARTOFFSET]\n# Station Name | seconds\n";
}
inline Config ReadConfig(const fs::path& path) {
    Config c; std::ifstream f(path);
    if(!f){
        std::error_code ec;
        if(!fs::exists(path,ec)&&!ec){std::ofstream o(path);o<<DefaultIni();o.close();f.open(path);}
    }
    std::istringstream fallback(DefaultIni()); std::istream& in=f?static_cast<std::istream&>(f):fallback;
    std::string section,line; std::map<std::string,double> offsets;
    while(std::getline(in,line)) {
        if(line.compare(0,3,"\xEF\xBB\xBF")==0)line.erase(0,3);
        const auto comment=line.find('#'); if(comment!=std::string::npos)line.erase(comment);
        line=Trim(line); if(line.empty())continue;
        if(line.front()=='['){section=Lower(line);continue;}
        const auto sep=line.find(section=="[settings]"?'=':'|');
        auto key=Trim(line.substr(0,sep));auto val=sep==std::string::npos?"":Trim(line.substr(sep+1));
        try {
            if(section=="[settings]") {
                key=Lower(key);
                const double n=std::stod(val);if(!std::isfinite(n))continue;
                if(key=="ambientradio")c.ambient=n!=0;
                else if(key=="playerradio")c.player=n!=0;
                else if(key=="pausemenuradio")c.menu=n!=0;
                else if(key=="radioiconhud")c.hud=n!=0;
                else if(key=="menuradiouniformhighlight")c.uniform=n!=0;
                else if(key=="menuradioselectionsquare")c.square=n!=0;
                else if(key=="radioautotune")c.autoTune=n!=0;
                else if(key=="scriptintegration")c.script=n!=0;
                else if(key=="radioiconscale")c.iconScale=float(std::clamp(n,.02,.6));
                else if(key=="radioicony")c.iconY=float(std::clamp(n,0.,.85));
                else if(key=="ambientradiodistance")c.distance=float(std::clamp(n,1.,150.));
                else if((key=="fullvolumedistance"||key=="ambientradiofullvolumedistance"))c.fullVolumeDistance=float(std::clamp(n,0.,149.));
                else if(key=="ambientradiovolume")c.ambientVolume=float(std::clamp(n,0.,2.));
                else if((key=="insidevehiclevolume"||key=="ambientradioincarvolume"))c.insideVolume=float(std::clamp(n,0.,1.));
                else if(key=="maxambientcars")c.maxCars=int(std::clamp(n,0.,16.));
            } else if(section=="[stations]" && !key.empty() && !val.empty() && c.stations.size()<120) {
                int native=0; if(Lower(val).rfind("sa:",0)==0) { native=std::stoi(val.substr(3));if(native<1||native>11)continue; }
                c.stations.push_back({key,val,native,0});
            } else if(section=="[stationicons]" && !val.empty())c.icons[Lower(key)]=val;
            else if(section=="[vehicles]" && !val.empty())c.vehicles[std::stoi(key)]=Lower(val);
            else if(section=="[noradio]")c.noRadio.insert(std::stoi(key));
            else if(section=="[startoffset]") { double n=std::stod(val);
                const auto colon=val.find(':');if(colon!=std::string::npos)n=n*60+std::stod(val.substr(colon+1));
                if(std::isfinite(n))offsets[Lower(key)]=n; }
        }catch(const std::exception&){}
    }
    for(auto& s:c.stations){auto it=offsets.find(Lower(s.name));if(it!=offsets.end())s.offset=it->second;}
    c.fullVolumeDistance=(std::min)(c.fullVolumeDistance,c.distance-.5f);
    return c;
}
}
