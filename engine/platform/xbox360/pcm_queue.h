// Fixed source-buffer ownership for the XAudio stand-in. No allocations on the mixer thread.
#pragma once
#include <cstdint>
#include <cmath>
struct XenonPcmQueue {
    static constexpr unsigned Capacity=8;
    struct Buffer {const uint8_t* data=nullptr;uint32_t bytes=0;bool loop=false;void* context=nullptr;};
    Buffer buffers[Capacity];unsigned head=0,count=0;double position=0,played=0;
    bool submit(const uint8_t* data,uint32_t bytes,bool loop,void* context,unsigned channels){
        if(!data || !bytes || channels<1 || channels>2 || bytes%(2*channels) || count==Capacity)return false;
        if(!count)position=0;
        buffers[(head+count)%Capacity]={data,bytes,loop,context};count++;return true;
    }
    static float sample(const uint8_t* p){return float(int16_t(uint16_t(p[0])|uint16_t(p[1])<<8))/32768.0f;}
    bool next(unsigned channels,double step,float& left,float& right){
        if(!count)return false;
        for(;;){
            Buffer& b=buffers[head];unsigned frames=b.bytes/(2*channels);
            if(position<frames)break;
            if(b.loop){position=fmod(position,double(frames));break;}
            position-=frames;head=(head+1)%Capacity;count--;if(!count){position=0;return false;}
        }
        Buffer& b=buffers[head];unsigned frames=b.bytes/(2*channels),a=unsigned(position),n=a+1;
        double t=position-a;const uint8_t* p=b.data+(a*channels)*2;const uint8_t* q=nullptr;
        if(n<frames)q=b.data+(n*channels)*2;
        else if(b.loop)q=b.data;
        else if(count>1)q=buffers[(head+1)%Capacity].data;
        else q=p;
        left=sample(p)*float(1-t)+sample(q)*float(t);
        right=channels==2?sample(p+2)*float(1-t)+sample(q+2)*float(t):left;
        position+=step;played+=step;return true;
    }
};
