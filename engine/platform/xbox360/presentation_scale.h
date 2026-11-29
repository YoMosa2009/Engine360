#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

// Only fallback scanout is resampled; the engine still renders its complete 1280x720 frame. (Made by Codex)
// Addressing is supplied by the SDK, which owns the tiled framebuffer layout.
struct XenonPresentationScale {
    uint32_t sourceWidth=0,destinationWidth=0;
    std::vector<uint32_t> sourceX,sourceY;
    bool configure(uint32_t sourceW,uint32_t sourceH,uint32_t destinationW,uint32_t destinationH) {
        if(!sourceW||!sourceH||!destinationW||!destinationH||sourceW%32||destinationW%32)return false;
        sourceWidth=sourceW;destinationWidth=destinationW;sourceX.resize(destinationW);sourceY.resize(destinationH);
        for(uint32_t x=0;x<destinationW;x++)sourceX[x]=uint64_t(x)*sourceW/destinationW;
        for(uint32_t y=0;y<destinationH;y++)sourceY[y]=uint64_t(y)*sourceH/destinationH;
        return true;
    }
    template<class Address>
    bool copy(volatile uint32_t* destination,size_t destinationWords,const volatile uint32_t* source,size_t sourceWords,Address address)const {
        if(!destination||!source||sourceX.empty()||sourceY.empty())return false;
        for(uint32_t y=0;y<sourceY.size();y++)for(uint32_t x=0;x<sourceX.size();x++){
            size_t from=address(sourceX[x],sourceY[y],sourceWidth,2)/4,to=address(x,y,destinationWidth,2)/4;
            if(from>=sourceWords||to>=destinationWords)return false;
            destination[to]=source[from];
        }
        return true;
    }
};
