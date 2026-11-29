#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

// Portable BC1/BC3/BC5 fallback for WebGL implementations without S3TC/RGTC.
// Input remains the original little-endian PC texture payload.
namespace fnweb {
inline uint16_t read16(const uint8_t* p) { return uint16_t(p[0]) | uint16_t(p[1]) << 8; }
inline void rgb565(uint16_t v, uint8_t* c) {
    c[0] = uint8_t(((v >> 11) & 31) * 255 / 31);
    c[1] = uint8_t(((v >> 5) & 63) * 255 / 63);
    c[2] = uint8_t((v & 31) * 255 / 31); c[3] = 255;
}
inline void alphaBlock(const uint8_t* input, uint8_t output[16]) {
    uint8_t colors[8] = {input[0], input[1]};
    if (colors[0] > colors[1]) for (int i=1;i<=6;i++) colors[i+1]=uint8_t(((7-i)*colors[0]+i*colors[1])/7);
    else { for(int i=1;i<=4;i++) colors[i+1]=uint8_t(((5-i)*colors[0]+i*colors[1])/5);colors[6]=0;colors[7]=255; }
    uint64_t bits=0;for(int i=0;i<6;i++) bits|=uint64_t(input[i+2])<<(i*8);
    for(int i=0;i<16;i++) output[i]=colors[(bits>>(i*3))&7];
}
// kind: 1=BC1, 3=BC3, 5=BC5. Returns false before touching output on invalid spans.
inline bool decodeBlocks(const uint8_t* source,size_t size,unsigned width,unsigned height,int kind,uint8_t* output,size_t capacity) {
    if(!source||!output||!width||!height||width>16384||height>16384||(kind!=1&&kind!=3&&kind!=5))return false;
    size_t blockBytes=kind==1?8:16;
    size_t needed=size_t((width+3)/4)*((height+3)/4)*blockBytes;
    if(size<needed||capacity<size_t(width)*height*4)return false;
    for(unsigned by=0;by<height;by+=4)for(unsigned bx=0;bx<width;bx+=4){
        uint8_t pixels[16][4]{};
        if(kind==5){
            uint8_t red[16],green[16];alphaBlock(source,red);alphaBlock(source+8,green);
            for(int i=0;i<16;i++){pixels[i][0]=red[i];pixels[i][1]=green[i];pixels[i][2]=0;pixels[i][3]=255;}
        }else{
            const uint8_t* color=source+(kind==3?8:0);uint16_t a=read16(color),b=read16(color+2);
            uint8_t colors[4][4]{};rgb565(a,colors[0]);rgb565(b,colors[1]);
            for(int channel=0;channel<3;channel++){
                colors[2][channel]=uint8_t(a>b||kind==3?(2*colors[0][channel]+colors[1][channel])/3:(colors[0][channel]+colors[1][channel])/2);
                colors[3][channel]=uint8_t(a>b||kind==3?(colors[0][channel]+2*colors[1][channel])/3:0);
            }
            colors[2][3]=255;colors[3][3]=a>b||kind==3?255:0;
            uint32_t bits=uint32_t(color[4])|uint32_t(color[5])<<8|uint32_t(color[6])<<16|uint32_t(color[7])<<24;
            for(int i=0;i<16;i++)for(int channel=0;channel<4;channel++)pixels[i][channel]=colors[(bits>>(i*2))&3][channel];
            if(kind==3){uint8_t alpha[16];alphaBlock(source,alpha);for(int i=0;i<16;i++)pixels[i][3]=alpha[i];}
        }
        for(unsigned y=0;y<4&&by+y<height;y++)for(unsigned x=0;x<4&&bx+x<width;x++)
            for(int channel=0;channel<4;channel++)output[(size_t(by+y)*width+bx+x)*4+channel]=pixels[y*4+x][channel];
        source+=blockBytes;
    }
    return true;
}
}
