// Engine360 utility (origin: Fortnite360 engine/src/sphere_cull_tree.h; see docs/PROVENANCE.md).
// Conservative static-world broad phase. Exact sphere/LOD/hidden tests remain at
// the caller; output is original instance order. (Made by Codex)
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

class SphereCullTree {
    struct Node {
        std::array<float,3> lo{},hi{};
        uint32_t begin=0,end=0,left=0,right=0;
    };
    std::vector<Node> nodes;
    std::vector<uint32_t> order,roots,bits;
    template<class Bounds> uint32_t buildNode(uint32_t begin,uint32_t end,const Bounds& bounds) {
        uint32_t at=(uint32_t)nodes.size();nodes.emplace_back();
        Node n;n.begin=begin;n.end=end;
        n.lo.fill(1e30f);n.hi.fill(-1e30f);
        for(uint32_t i=begin;i<end;i++) {
            auto b=bounds(order[i]);
            for(int a=0;a<3;a++){n.lo[a]=std::min(n.lo[a],b[a]-b[3]-1.f);n.hi[a]=std::max(n.hi[a],b[a]+b[3]+1.f);}
        }
        if(end-begin>32) {
            int axis=0;for(int a=1;a<3;a++)if(n.hi[a]-n.lo[a]>n.hi[axis]-n.lo[axis])axis=a;
            uint32_t mid=begin+(end-begin)/2;
            std::nth_element(order.begin()+begin,order.begin()+mid,order.begin()+end,
                [&](uint32_t a,uint32_t b){auto x=bounds(a),y=bounds(b);return x[axis]==y[axis]?a<b:x[axis]<y[axis];});
            n.left=buildNode(begin,mid,bounds);n.right=buildNode(mid,end,bounds);
        }
        nodes[at]=n;return at;
    }
    void visit(uint32_t at,const float planes[6][4],unsigned mask) {
        const Node& n=nodes[at];++testedNodes;
        for(int p=0;p<6;p++)if(mask&(1u<<p)) {
            float minimum=planes[p][3],maximum=minimum;
            for(int a=0;a<3;a++) {
                float x=planes[p][a];minimum+=x*(x>=0?n.lo[a]:n.hi[a]);maximum+=x*(x>=0?n.hi[a]:n.lo[a]);
            }
            // A centimetre margin in the bounds plus this arithmetic tolerance
            // prevents boundary rounding from removing an exact-sphere survivor.
            if(maximum < -1.f)return;
            if(minimum > 1.f)mask&=~(1u<<p);
        }
        if(n.left){visit(n.left,planes,mask);visit(n.right,planes,mask);return;}
        for(uint32_t i=n.begin;i<n.end;i++){uint32_t id=order[i];bits[id/32]|=1u<<(id%32);}
    }
public:
    size_t testedNodes=0;
    template<class Bounds> void build(const std::vector<uint32_t>& source,const std::vector<uint32_t>& offsets,const Bounds& bounds) {
        nodes.clear();order=source;roots.assign(offsets.size()-1,~0u);bits.resize((order.size()+31)/32);
        for(size_t g=0;g<roots.size();g++)if(offsets[g]<offsets[g+1])roots[g]=buildNode(offsets[g],offsets[g+1],bounds);
    }
    template<class Selected> void query(const float planes[6][4],const Selected& selected,std::vector<uint32_t>& out) {
        std::fill(bits.begin(),bits.end(),0);testedNodes=0;
        for(size_t g=0;g<roots.size();g++)if(roots[g]!=~0u && selected(g))visit(roots[g],planes,63);
        out.clear();
        for(size_t w=0;w<bits.size();w++)for(uint32_t b=bits[w];b;b&=b-1)out.push_back(uint32_t(w*32+__builtin_ctz(b)));
    }
    size_t bytes()const{return nodes.capacity()*sizeof(Node)+(order.capacity()+roots.capacity()+bits.capacity())*sizeof(uint32_t);}
};
