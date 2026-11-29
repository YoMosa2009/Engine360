// Engine360 utility (origin: Fortnite360 engine/src/frame_buckets.h; see docs/PROVENANCE.md).
// Retain bucket storage, but visit only buckets touched in the current frame.
// Stable mesh/TextureData key order prevents hash rehash/history from changing equal-depth winners.
#pragma once
#include <algorithm>
#include <iterator>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>
template<class Bucket> class FrameBuckets {
    using Map=std::unordered_map<uint64_t,Bucket>;
public:
    using Node=typename Map::value_type;
private:
    Map storage;
    std::vector<Node*> touched,ranked,ordered,pendingRanks,mergeScratch;
    std::vector<uint32_t> activeBits;
    bool ranksDirty=false,orderDirty=false;
public:
    Bucket& operator[](uint64_t key) {
        auto result=storage.try_emplace(key);auto& bucket=result.first->second;
        if(result.second){ranksDirty=true;pendingRanks.push_back(&*result.first);}
        if(!bucket.frameActive){bucket.frameActive=true;touched.push_back(&*result.first);orderDirty=true;}
        return bucket;
    }
    void clearFrame() {
        for(Node* node:touched){auto& b=node->second;b.list.clear();b.minDist=1e30f;b.frameActive=false;}
        touched.clear();ordered.clear();orderDirty=false;
    }
    const std::vector<Node*>& active() {
        if(ranksDirty){
            auto less=[](const Node* a,const Node* b){return a->first<b->first;};
            std::sort(pendingRanks.begin(),pendingRanks.end(),less);
            mergeScratch.clear();mergeScratch.reserve(ranked.size()+pendingRanks.size());
            std::merge(ranked.begin(),ranked.end(),pendingRanks.begin(),pendingRanks.end(),std::back_inserter(mergeScratch),less);
            ranked.swap(mergeScratch);mergeScratch.clear();pendingRanks.clear();
            for(size_t i=0;i<ranked.size();i++)ranked[i]->second.frameRank=i;
            ranksDirty=false;orderDirty=true;
        }
        if(orderDirty){
            // Bit selection preserves key order without sorting pointer pairs
            // every frame. Cost is active entries plus one word per 32 retained.
            activeBits.assign((ranked.size()+31)/32,0);
            for(const Node* node:touched){size_t rank=node->second.frameRank;activeBits[rank/32]|=uint32_t(1)<<(rank%32);}
            ordered.clear();
            for(size_t word=0;word<activeBits.size();word++){
                uint32_t bits=activeBits[word];
                while(bits){unsigned bit=__builtin_ctz(bits);ordered.push_back(ranked[word*32+bit]);bits&=bits-1;}
            }
            orderDirty=false;
        }
        return ordered;
    }
    size_t size() const{return storage.size();}
    size_t activeSize() const{return touched.size();}
    auto begin(){return storage.begin();} auto end(){return storage.end();}
    auto begin() const{return storage.begin();} auto end() const{return storage.end();}
};
