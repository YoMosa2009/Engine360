// Engine360 utility (origin: Fortnite360 engine/src/stream_wave_reader.h; see docs/PROVENANCE.md).
// Bounded PCM16 stream. Worker owns its FILE; four slots cross the main/audio boundary.
#pragma once
#include <array>
#include <vector>
#include <string>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <algorithm>
class StreamWaveReader {
public:
    static constexpr size_t Slots=4,BlockBytes=65536;
    struct Format {uint32_t rate=0;uint16_t channels=0;uint32_t dataBytes=0;};
private:
    enum State {Free,Reading,Ready,Queued};
    struct Slot {std::vector<uint8_t> data;State state=Free;uint64_t serial=0;};
    std::array<Slot,Slots> slots_;
    std::mutex mutex_;std::condition_variable cv_;std::thread thread_;
    bool quit_=false,ready_=false,failed_=false;
    Format format_{};uint64_t bytes_=0,serial_=0;
    static uint16_t u16(const uint8_t* p){return p[0]|uint16_t(p[1])<<8;}
    static uint32_t u32(const uint8_t* p){return p[0]|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;}
    static bool header(FILE* f,Format& fmt,long& offset){
        if(fseek(f,0,SEEK_END))return false;
        long length=ftell(f);
        if(length<12 || fseek(f,0,SEEK_SET))return false;
        uint8_t b[16];if(fread(b,1,12,f)!=12 || memcmp(b,"RIFF",4) || memcmp(b+8,"WAVE",4))return false;
        uint64_t end=uint64_t(u32(b+4))+8;if(end>uint64_t(length) || end<12)return false;
        bool haveFmt=false,haveData=false;uint64_t pos=12;
        for(int n=0;n<128 && pos+8<=end;n++){
            if(fseek(f,long(pos),SEEK_SET) || fread(b,1,8,f)!=8)return false;
            uint32_t size=u32(b+4);uint64_t next=pos+8+size+(size&1);
            if(next>end)return false;
            if(!memcmp(b,"fmt ",4)){
                if(size<16 || size>4096 || fread(b,1,16,f)!=16 || u16(b)!=1)return false;
                fmt.channels=u16(b+2);fmt.rate=u32(b+4);
                if(fmt.channels<1 || fmt.channels>2 || fmt.rate<8000 || fmt.rate>48000 || u16(b+14)!=16 || u16(b+12)!=fmt.channels*2 || u32(b+8)!=fmt.rate*fmt.channels*2)return false;
                haveFmt=true;
            }else if(!memcmp(b,"data",4)){
                if(haveData || !size)return false;
                offset=long(pos+8);fmt.dataBytes=size;haveData=true;
            }
            if(haveFmt && haveData)return fmt.dataBytes%(fmt.channels*2)==0;
            pos=next;
        }
        return false;
    }
    void fail(){std::lock_guard<std::mutex> lock(mutex_);failed_=true;}
    void work(std::string path){
#ifdef FN_XBOX360
        xenonAssignThread(5,"music-io");
#endif
        FILE* f=fopen(path.c_str(),"rb");Format fmt{};long offset=0;
        if(!f || !header(f,fmt,offset)){if(f)fclose(f);fail();return;}
        if(fseek(f,offset,SEEK_SET)){fclose(f);fail();return;}
        {std::lock_guard<std::mutex> lock(mutex_);format_=fmt;ready_=true;}
        uint32_t position=0;
        for(;;){
            size_t index=Slots;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock,[&](){if(quit_)return true;for(auto& s:slots_)if(s.state==Free)return true;return false;});
                if(quit_)break;
                for(size_t i=0;i<Slots;i++)if(slots_[i].state==Free){index=i;slots_[i].state=Reading;slots_[i].serial=serial_++;break;}
            }
            auto& slot=slots_[index];size_t written=0;bool good=true;
            while(written<BlockBytes){
                size_t count=std::min(BlockBytes-written,size_t(fmt.dataBytes-position));
                if(fread(slot.data.data()+written,1,count,f)!=count){good=false;break;}
                written+=count;position+=uint32_t(count);
                if(position==fmt.dataBytes){position=0;if(fseek(f,offset,SEEK_SET)){good=false;break;}}
            }
            if(!good){fail();break;}
            {std::lock_guard<std::mutex> lock(mutex_);slot.state=Ready;bytes_+=written;}
        }
        fclose(f);
    }
public:
    ~StreamWaveReader(){stop();}
    void start(const std::string& path){
        stop();
        {std::lock_guard<std::mutex> lock(mutex_);quit_=false;ready_=false;failed_=false;format_=Format{};bytes_=serial_=0;
            for(auto& s:slots_){s.data.resize(BlockBytes);s.state=Free;s.serial=0;}}
        thread_=std::thread([this,path](){work(path);});
    }
    void stop(){
        {std::lock_guard<std::mutex> lock(mutex_);quit_=true;}cv_.notify_one();
        if(thread_.joinable())thread_.join();
        std::lock_guard<std::mutex> lock(mutex_);
        for(auto& s:slots_){std::vector<uint8_t>().swap(s.data);s.state=Free;}
        ready_=false;
    }
    bool format(Format& f){std::lock_guard<std::mutex> lock(mutex_);f=format_;return ready_;}
    bool failed(){std::lock_guard<std::mutex> lock(mutex_);return failed_;}
    int acquire(const uint8_t*& bytes){
        std::lock_guard<std::mutex> lock(mutex_);int best=-1;
        for(size_t i=0;i<Slots;i++)if(slots_[i].state==Ready && (best<0 || slots_[i].serial<slots_[best].serial))best=int(i);
        if(best>=0){slots_[best].state=Queued;bytes=slots_[best].data.data();}return best;
    }
    void release(int slot){std::lock_guard<std::mutex> lock(mutex_);if(slot>=0 && size_t(slot)<Slots && slots_[slot].state==Queued){slots_[slot].state=Free;cv_.notify_one();}}
    uint64_t bytes(){std::lock_guard<std::mutex> lock(mutex_);return bytes_;}
};
