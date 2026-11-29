// Engine360 utility (origin: Fortnite360 engine/src/controller_look.h; see docs/PROVENANCE.md).
// PROJECT controller response tuning (Made by Codex). No target scans or allocations.
#pragma once
#include <cmath>
#include <algorithm>
struct ControllerLook {
    float x=0,y=0;
    void reset(){x=y=0;}
    void step(int rawX,int rawY,float dt,float& outX,float& outY){
        float sx=std::clamp(rawX/32767.f,-1.f,1.f),sy=std::clamp(rawY/32767.f,-1.f,1.f);
        float radius=std::sqrt(sx*sx+sy*sy);
        if(radius<=.16f || dt<=0){reset();outX=outY=0;return;}
        float travel=std::clamp((radius-.16f)/.84f,0.f,1.f);
        // Continuous radial deadzone; fine corrections stay slow, full turns keep full speed.
        float response=travel*(.35f+.65f*travel);
        sx=sx/radius*response;sy=sy/radius*response;
        // Short, time-based velocity filter. Release and reversal must never keep turning.
        if(sx*x<0)x=0;
        if(sy*y<0)y=0;
        float blend=1.f-std::exp(-std::min(dt,.1f)/.025f);
        x+=(sx-x)*blend;y+=(sy-y)*blend;outX=x;outY=y;
    }
};
