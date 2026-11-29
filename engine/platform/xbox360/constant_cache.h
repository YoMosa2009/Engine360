// Actual GPU constant state, including compiler-owned literal overlays.
#pragma once
#include <cstdint>
#include <cstring>
struct XenonConstantCache {
    float values[256*4]{};
    bool valid[256]{};
    void invalidate() { std::memset(valid,0,sizeof valid); }
    template<class Emit> void upload(uint32_t first,uint32_t count,const float* source,const bool* skip,Emit emit) {
        uint32_t i=0;
        auto changed=[&](uint32_t n) {
            uint32_t reg=first+n;
            return (!skip || !skip[reg]) && (!valid[reg] || std::memcmp(values+reg*4,source+n*4,16)!=0);
        };
        while(i<count) {
            if(!changed(i)){i++;continue;}
            uint32_t start=i++;
            while(i<count && changed(i))i++;
            emit(first+start,i-start,source+start*4);
            std::memcpy(values+(first+start)*4,source+start*4,(i-start)*16);
            for(uint32_t n=start;n<i;n++)valid[first+n]=true;
        }
    }
};

struct XenonLiteralOwner {
    const bool* previous=nullptr;
    void invalidate(){previous=nullptr;}
    bool transition(const bool* current,int& dirtyLo,int& dirtyHi) {
        if(previous==current)return false;
        if(previous)for(int reg=0;reg<256;reg++)if(previous[reg]){
            if(reg<dirtyLo)dirtyLo=reg;
            if(reg>dirtyHi)dirtyHi=reg;
        }
        previous=current;return true;
    }
};
