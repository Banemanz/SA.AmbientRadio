#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include <cstddef>
namespace sa_radio {
struct Position { size_t track=0; double seconds=0; };
inline Position Locate(const std::vector<double>& ends,double clock) {
    if(ends.empty() || !std::isfinite(clock) || !std::isfinite(ends.back()) || ends.back()<=0) return {};
    auto t=std::fmod(clock,ends.back()); if(t<0)t+=ends.back();
    auto it=std::upper_bound(ends.begin(),ends.end(),t);
    size_t i=static_cast<size_t>(it-ends.begin());
    if(i==ends.size()) return {};
    return {i,t-(i?ends[i-1]:0)};
}
inline int Cycle(int current,int direction,int count) {
    if(count<=0)return 0;
    int next=(current+(direction<0?-1:1))%count;
    return next<0?next+count:next;
}
}
