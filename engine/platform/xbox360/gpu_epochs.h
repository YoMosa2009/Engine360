// At most two submitted frame fences; resources are reusable only after completion.
#pragma once
#include <cstdint>
struct XenonGpuEpochs {
    struct Frame {uint32_t epoch,fence;};
    Frame frames[2]{};
    unsigned count=0;
    uint32_t current=1;
    void advance(){if(++current==0)++current;}
    void completeAll(){count=0;advance();}
    template<class Done> void retire(Done done){
        while(count && done(frames[0].fence)){
            if(count==2)frames[0]=frames[1];
            --count;
        }
    }
    template<class Done> bool pending(uint32_t epoch,Done done) const {
        if(!epoch)return false;
        if(epoch==current)return true;
        for(unsigned i=0;i<count;i++)if(frames[i].epoch==epoch)return !done(frames[i].fence);
        return false;
    }
    template<class Done,class Wait> bool finish(uint32_t fence,Done done,Wait wait){
        retire(done);
        if(count>=2)return false; // failed waits must never discard ownership records
        frames[count++]={current,fence};advance();
        if(count==2){if(!wait(frames[0].fence))return false;retire(done);}
        return true;
    }
};
