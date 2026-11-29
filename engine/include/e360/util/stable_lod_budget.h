// Engine360 utility (origin: Fortnite360 engine/src/stable_lod_budget.h; see docs/PROVENANCE.md).
// Settle discrete triangle budgets without repeatedly crossing the same LOD boundary.
#pragma once
#include <algorithm>
struct StableLodBudget {
    float good=0,bad=1.001f;
    bool bounded=false;
    void reset(){good=0;bad=1.001f;bounded=false;}
    float minScale=0.35f;  // Live21: the Xbox lowers this while it is missing 30 FPS (Made by Claude)
    void reopen(float scale){good=std::clamp(scale,minScale,1.0f);bad=1.001f;bounded=false;}
    float next(float scale,double triangles,double budget){
        scale=std::clamp(scale,minScale,1.0f);
        if(triangles>budget*1.03){
            bounded=true;bad=std::min(bad,scale);
            if(good>=bad)good=0;
            if(good>=minScale)return bad-good<0.002f?good:std::max(minScale,(good+bad)*0.5f);
            return std::max(minScale,scale*0.94f);
        }
        if(bounded){
            if(scale<=bad)good=std::max(good,std::max(minScale,scale));
            if(bad-good<0.002f)return std::max(minScale,good);
            return std::clamp(std::min(scale*1.03f,(good+bad)*0.5f),minScale,1.0f);
        }
        good=std::max(good,scale);
        return triangles<budget*0.85?std::min(1.0f,scale*1.03f):scale;
    }
};
