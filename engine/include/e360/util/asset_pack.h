// Engine360 utility (origin: Fortnite360 engine/src/asset_pack.h; see docs/PROVENANCE.md).
// Own runtime container. Explicit little-endian index on both PC and big-endian Xenon.
// One file handle; bounded index; serialized seek/read for render and texture-I/O threads.
#pragma once
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <mutex>
#include <memory>
class AssetPack {
    struct Entry {uint32_t offset,size;};
    FILE* file_=nullptr;
    std::unordered_map<std::string,Entry> entries_;
    std::mutex mutex_;
    uint64_t reads_=0,bytes_=0;
    size_t indexBytes_=0;
    static uint32_t u32(const uint8_t* p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
    static bool safe(const std::string& p){
        if(p.empty() || p.size()>1024 || p.front()=='/' || p.back()=='/')return false;
        size_t start=0;
        for(size_t i=0;i<=p.size();i++){
            if(i==p.size() || p[i]=='/'){
                auto n=i-start;if(!n || (n==1 && p[start]=='.') || (n==2 && p[start]=='.' && p[start+1]=='.'))return false;
                start=i+1;
            }else if((unsigned char)p[i]<32 || (unsigned char)p[i]>126 || (unsigned char)p[i]==92 || p[i]==':')return false;
        }
        return true;
    }
    static std::string key(std::string name){
        for(char& c:name)if(c>='A' && c<='Z')c=char(c-'A'+'a');
        return name;
    }
public:
    enum Result {Missing,Found,ReadError};
    ~AssetPack(){if(file_)fclose(file_);}
    // A missing archive is allowed. A malformed present archive must fail closed.
    bool open(const std::string& path,std::string& error){
        if(file_){error="already open";return false;}
        FILE* f=fopen(path.c_str(),"rb");if(!f)return true;
        auto fail=[&](const char* why){fclose(f);entries_.clear();error=why;return false;};
        uint8_t h[20];if(fread(h,1,sizeof h,f)!=sizeof h || memcmp(h,"F1PACK01",8))return fail("bad header");
        uint32_t count=u32(h+8),indexSize=u32(h+12),total=u32(h+16);
        if(!count || count>16384 || indexSize>2*1024*1024 || indexSize<10*uint64_t(count) || total>0x7fffffffU || uint64_t(indexSize)+20>total)return fail("index limits");
        if(fseek(f,0,SEEK_END)!=0 || ftell(f)!=long(total) || fseek(f,20,SEEK_SET)!=0)return fail("file size");
        std::vector<uint8_t> index(indexSize);if(fread(index.data(),1,index.size(),f)!=index.size())return fail("truncated index");
        std::vector<Entry> ranges;ranges.reserve(count);entries_.reserve(count);
        size_t p=0;
        for(uint32_t i=0;i<count;i++){
            if(p+10>index.size())return fail("truncated entry");
            Entry e{u32(index.data()+p),u32(index.data()+p+4)};
            size_t n=index[p+8]|(uint32_t(index[p+9])<<8);p+=10;
            if(!n || p+n>index.size())return fail("path size");
            std::string name((const char*)index.data()+p,n);p+=n;
            if(!safe(name) || e.size>64*1024*1024 || e.offset<uint64_t(indexSize)+20 || uint64_t(e.offset)+e.size>total)return fail("entry bounds/path");
            if(!entries_.emplace(key(name),e).second)return fail("duplicate path");
            ranges.push_back(e);
        }
        if(p!=index.size())return fail("unused index bytes");
        std::sort(ranges.begin(),ranges.end(),[](const Entry& a,const Entry& b){return a.offset<b.offset || (a.offset==b.offset && a.size<b.size);});
        uint64_t end=20+indexSize;
        for(const Entry& e:ranges){if(e.offset<end)return fail("overlapping entries");end=uint64_t(e.offset)+e.size;}
        indexBytes_=index.size();file_=f;return true;
    }
    Result read(const std::string& relative,std::vector<uint8_t>& out){
        auto it=entries_.find(key(relative));if(it==entries_.end())return Missing;
        std::lock_guard<std::mutex> lock(mutex_);
        out.resize(it->second.size);
        if(fseek(file_,long(it->second.offset),SEEK_SET)!=0 || (!out.empty() && fread(out.data(),1,out.size(),file_)!=out.size())){out.clear();return ReadError;}
        reads_++;bytes_+=out.size();return Found;
    }
    bool has(const std::string& relative)const{return entries_.count(key(relative))!=0;}
    bool overlaps(const AssetPack& other)const{for(const auto& entry:entries_)if(other.has(entry.first))return true;return false;}
    bool active()const{return file_!=nullptr;}
    size_t count()const{return entries_.size();}
    size_t indexBytes()const{return indexBytes_;}
    uint64_t reads(){std::lock_guard<std::mutex> lock(mutex_);return reads_;}
    uint64_t bytes(){std::lock_guard<std::mutex> lock(mutex_);return bytes_;}
};
// Fixed release groups preserve existing relative asset names. Legacy boot.fpak remains readable by old installs.
class AssetPacks {
 std::vector<std::unique_ptr<AssetPack>> packs_;
public:
 bool openData(const std::string& directory,std::string& error){
  if(!packs_.empty()){error="packs already mounted";return false;}
  const char* names[]={"world.fpak","characters.fpak","ui.fpak","effects.fpak","core.fpak"};
  auto fail=[&](const std::string& why){error=why;packs_.clear();return false;};
  for(const char* name:names){auto pack=std::make_unique<AssetPack>();if(!pack->open(directory+"/"+name,error))return fail(std::string(name)+": "+error);
   if(!pack->active())continue;for(const auto& prior:packs_)if(pack->overlaps(*prior))return fail("duplicate asset across split packs");packs_.push_back(std::move(pack));}
  if(!packs_.empty()){
   if(packs_.size()!=5)return fail("incomplete split-pack set");
   if(FILE* f=fopen((directory+"/boot.fpak").c_str(),"rb")){fclose(f);return fail("mixed legacy boot and split packs");}
  }else {auto pack=std::make_unique<AssetPack>();if(!pack->open(directory+"/boot.fpak",error))return false;if(pack->active())packs_.push_back(std::move(pack));}
  if(count()>16384 || indexBytes()>2*1024*1024)return fail("aggregate pack index exceeds original startup budget");
  return true;
 }
 AssetPack::Result read(const std::string& name,std::vector<uint8_t>& out){for(auto& p:packs_){auto result=p->read(name,out);if(result!=AssetPack::Missing)return result;}return AssetPack::Missing;}
 bool has(const std::string& name)const{for(const auto& p:packs_)if(p->has(name))return true;return false;}
 bool active()const{return !packs_.empty();}
 size_t count()const{size_t n=0;for(const auto& p:packs_)n+=p->count();return n;}
 size_t indexBytes()const{size_t n=0;for(const auto& p:packs_)n+=p->indexBytes();return n;}
 uint64_t reads(){uint64_t n=0;for(auto& p:packs_)n+=p->reads();return n;}
 uint64_t bytes(){uint64_t n=0;for(auto& p:packs_)n+=p->bytes();return n;}
 size_t handles()const{return packs_.size();}
};
