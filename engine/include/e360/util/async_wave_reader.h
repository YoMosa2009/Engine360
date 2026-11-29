// Engine360 utility (origin: Fortnite360 engine/src/async_wave_reader.h; see docs/PROVENANCE.md).
#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#ifdef FN_XBOX360
extern "C" void xenonAssignThread(uint32_t,const char*);
#endif

// One bounded raw WAV in flight. The consumer must release after decoding, so
// the worker cannot allocate another raw buffer while that decode is alive.
class AsyncWaveReader {
public:
    static constexpr size_t maxBytes=4u<<20, maxRequests=64;
    using Bytes=std::vector<uint8_t>;
    using Read=std::function<Bytes(const std::string&)>;
    ~AsyncWaveReader(){stop();}
    void start(Read read) {
        stop();
        {std::lock_guard<std::mutex> lock(m);quit=false;running=true;reader=std::move(read);}
        worker=std::thread([this]{
#ifdef FN_XBOX360
            xenonAssignThread(5,"WAV I/O");
#endif
            std::unique_lock<std::mutex> lock(m);
            for(;;) {
                cv.wait(lock,[&]{return quit || (phase==0 && !jobs.empty());});
                if(quit)break;
                name=std::move(jobs.front());jobs.pop_front();phase=1;
                std::string path=name;lock.unlock();
                Bytes result=reader(path);
                if(result.size()>maxBytes)Bytes().swap(result);
                lock.lock();
                if(quit)break;
                bytes=std::move(result);phase=2;
            }
        });
    }
    bool request(const std::string& path) {
        std::lock_guard<std::mutex> lock(m);
        if(!running || quit)return false;
        if(requests.count(path))return true;
        if(requests.size()>=maxRequests)return false;
        requests.insert(path);jobs.push_back(path);cv.notify_one();return true;
    }
    bool take(std::string& path,Bytes& result) {
        std::lock_guard<std::mutex> lock(m);
        if(phase!=2)return false;
        path=name;result=std::move(bytes);phase=3;return true;
    }
    void defer(Bytes&& result) {
        std::lock_guard<std::mutex> lock(m);
        if(phase==3){bytes=std::move(result);phase=2;}
    }
    void release() {
        std::lock_guard<std::mutex> lock(m);
        if(phase!=3)return;
        requests.erase(name);name.clear();phase=0;cv.notify_one();
    }
    void stop() {
        {std::lock_guard<std::mutex> lock(m);quit=true;cv.notify_all();}
        if(worker.joinable())worker.join();
        std::lock_guard<std::mutex> lock(m);
        running=false;phase=0;jobs.clear();requests.clear();name.clear();Bytes().swap(bytes);
    }
private:
    std::mutex m;std::condition_variable cv;std::thread worker;Read reader;
    std::deque<std::string> jobs;std::unordered_set<std::string> requests;
    std::string name;Bytes bytes;int phase=0;bool quit=true,running=false;
};
