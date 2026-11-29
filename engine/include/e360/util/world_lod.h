// Engine360 utility (origin: Fortnite360 engine/src/world_lod.h; see docs/PROVENANCE.md).
// Project hysteresis: retain geometry over small distance/budget changes, independent of facing.
#pragma once
#include <algorithm>
#include <math.h>
static unsigned stableWorldLod(float distance,unsigned count,unsigned previous){
    unsigned chosen=distance<4000?0:distance<11000?1:2;
    chosen=std::min(chosen,count-1);
    if(previous>=count)return chosen;
    const float edge[]={4000,11000};
    if(chosen>previous && previous<2 && distance<edge[previous]*1.10f)return previous;
    if(chosen<previous && previous>0 && distance>edge[previous-1]*0.90f)return previous;
    return chosen;
}

// Keep the same complete 3x3 source/HLOD window while hovering at a tile edge.
// Project 10% hysteresis; teleports immediately select the destination. No overlap/double rendering.
static int stableWorldTile(float position,float origin,float size,int count,int previous){
    int tile=std::clamp((int)floorf((position-origin)/size),0,count-1);
    if(previous<0 || previous>=count || abs(tile-previous)>1)return tile;
    float p=(position-origin)/size;
    if(tile>previous && p<previous+1.10f)return previous;
    if(tile<previous && p>previous-.10f)return previous;
    return tile;
}
