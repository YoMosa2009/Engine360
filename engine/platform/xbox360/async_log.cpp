extern "C" void xenonAssignThread(unsigned,const char*);
// Bounded asynchronous diagnostics. SDK early startup remains synchronous until
// main starts this writer; normal and fatal exits drain before the SDK closes.
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
extern "C" void __real_xsdk_log_write_bytes(const char*,size_t);
namespace {
struct Record {FILE* file;size_t size;char data[1024];};
Record records[256];size_t head=0,count=0;unsigned dropped=0;
std::mutex lock;std::condition_variable ready;std::thread writer;
std::atomic<bool> active{false};bool stopping=false;
void write(const Record& record) {
    if(record.file){fwrite(record.data,1,record.size,record.file);fflush(record.file);}
    else __real_xsdk_log_write_bytes(record.data,record.size);
}
void enqueue(FILE* file,const char* bytes,size_t size) {
    while(size) {
        size_t chunk=size<sizeof(Record::data)?size:sizeof(Record::data);
        bool queued=false;
        if(active.load()) {
            std::lock_guard<std::mutex> guard(lock);
            if(active.load()) {
                queued=true;
                if(count==256){dropped++;}
                else {Record& r=records[(head+count)%256];r.file=file;r.size=chunk;memcpy(r.data,bytes,chunk);count++;ready.notify_one();}
            }
        }
        if(!queued){Record r{};r.file=file;r.size=chunk;memcpy(r.data,bytes,chunk);write(r);}
        bytes+=chunk;size-=chunk;
    }
}
}
extern "C" void xenonLogStop() {
    if(!active.exchange(false))return;
    {std::lock_guard<std::mutex> guard(lock);stopping=true;ready.notify_one();}
    if(writer.joinable())writer.join();
    char line[100];int length=snprintf(line,sizeof line,"async log: %u chunks dropped (bounded 256 KiB queue)\n",dropped);
    __real_xsdk_log_write_bytes(line,size_t(length));
}
extern "C" void xenonLogStart() {
    if(active.load())return;
    {std::lock_guard<std::mutex> guard(lock);stopping=false;head=count=0;dropped=0;}
    active=true;
    writer=std::thread([] {
        xenonAssignThread(5,"log I/O");
        std::unique_lock<std::mutex> guard(lock);
        for(;;) {
            ready.wait(guard,[]{return stopping || count>0;});
            if(!count && stopping)break;
            Record r=records[head];head=(head+1)%256;count--;
            guard.unlock();write(r);guard.lock();
        }
    });
    std::atexit(xenonLogStop);
}
extern "C" void xenonEngineLogWrite(FILE* file,const char* bytes,size_t size){if(file)enqueue(file,bytes,size);}
extern "C" void __wrap_xsdk_log_write_bytes(const char* bytes,size_t size){enqueue(nullptr,bytes,size);}
extern "C" void __wrap_xsdk_log_write(const char* format,...) {
    char row[1024];va_list args;va_start(args,format);int length=vsnprintf(row,sizeof(row)-1,format,args);va_end(args);
    if(length<0)return;
    size_t n=size_t(length);if(n>sizeof(row)-2)n=sizeof(row)-2;
    row[n++]='\n';enqueue(nullptr,row,n);
}
