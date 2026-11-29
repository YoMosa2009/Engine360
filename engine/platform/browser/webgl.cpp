// WebGL2 implementation of the same small D3D9 surface used by the real engine.
#include <d3d9.h>
#include <d3dcompiler.h>
#include <GLES3/gl3.h>
#include <emscripten/html5.h>
#include <emscripten/emscripten.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "block_decode.h"
#ifdef FN_BROWSER
extern "C" void browserGamepadFrame();
#endif

struct BrowserUniform {const char* name;int reg,kind;}; // vec4, matrix4, sampler
struct BrowserShaderSource {const char* name;const char* match;bool vertex;const char* glsl;const BrowserUniform* uniforms;size_t count;};
#include "shader_bundle.inc"
struct XenonShader {GLuint id=0;const BrowserShaderSource* source=nullptr;};
struct XenonBuffer {
    GLuint id=0;std::vector<uint8_t> cpu;bool locked=false,dirty=true,allocated=false,discard=false,readOnly=false;
    UINT lockBegin=0,lockEnd=0,dirtyBegin=0,dirtyEnd=0;
};
struct XenonTexture {GLuint id=0;std::vector<uint8_t> staging;UINT lockedLevel=0;};
namespace {
struct Binding {IDirect3DVertexBuffer9* vb=nullptr;UINT offset=0,stride=0,frequency=1;};
struct State {
    IDirect3DVertexShader9* vs=nullptr;IDirect3DPixelShader9* ps=nullptr;
    IDirect3DVertexDeclaration9* declaration=nullptr;IDirect3DIndexBuffer9* indices=nullptr;
    Binding streams[4];float vertex[256][4]{},pixel[256][4]{};
    IDirect3DTexture9* textures[16]{};DWORD sampler[16][16]{};
    IDirect3DSurface9* target=nullptr;IDirect3DSurface9* depth=nullptr;
    IDirect3DSurface9* back=nullptr;IDirect3DSurface9* autoDepth=nullptr;
    GLuint framebuffer=0,vao=0,scratch=0,program=0,backFramebuffer=0,backColor=0;GLenum src=GL_ONE,dst=GL_ZERO;
    IDirect3DVertexBuffer9* scratchBuffer=nullptr;uint32_t declarationSerial=0;
    bool s3tc=false,rgtc=false,bindingsDirty=true,depthWrite=true,diagnose=false;unsigned glErrors=0,diagnosed=0;double workMs=0,paceMs=0,yieldMs=0,worstMs=0,returned=-1;
    GLuint textureIds[16]{},samplers[16]{};bool samplerDirty[16]{};
    unsigned presents=0;double reportTime=0;
    DWORD fvf=0,cull=D3DCULL_NONE;UINT width=1280,height=720;double presented=-1;
} S;
struct UniformBinding {GLint location;BrowserUniform uniform;std::array<float,16> last{};bool valid=false;};
struct Program {GLuint id=0;std::vector<UniformBinding> vertex,pixel;};
std::map<std::pair<GLuint,GLuint>,Program> programs;
std::map<const BrowserShaderSource*,XenonShader*> shaders;
using LayoutKey=std::array<uint32_t,23>;
struct Layout {GLuint vao=0;uint64_t used=0;};
std::map<LayoutKey,Layout> layouts;uint64_t layoutClock=0;
void forgetBuffer(GLuint id){for(auto it=layouts.begin();it!=layouts.end();){bool found=it->first[1]==id;for(int stream=0;stream<4;stream++)found|=it->first[2+stream*5]==id;if(found){glDeleteVertexArrays(1,&it->second.vao);it=layouts.erase(it);}else++it;}}
bool good(){return glGetError()==GL_NO_ERROR;}
// glGetError/glGet* are synchronous GPU-process round trips in browsers. Per-draw
// checks serialize the whole frame, so hot paths only check in the GPU fixture
// (FN_BROWSER_GL_CHECKS); the game samples the error flag once per 45 Presents.
#ifdef FN_BROWSER_GL_CHECKS
bool hot(const char* =""){return good();}
#else
// After a sampled error, check every call for one frame and name the first few culprits.
bool hot(const char* where=""){if(!S.diagnose)return true;GLenum e=glGetError();if(e==GL_NO_ERROR)return true;if(S.diagnosed<8){S.diagnosed++;GLuint target=S.target&&!S.target->backbuffer&&S.target->owner?S.target->owner->tex->id:0;int loop=-1;for(int i=0;i<16;i++)if(target&&S.textureIds[i]==target)loop=i;
    printf("browser GL error 0x%04x after %s: vs=%s ps=%s target=%s feedback-stage=%d decl=%u stream0=%u/%u\n",e,where,S.vs&&S.vs->sh?S.vs->sh->source->name:"-",S.ps&&S.ps->sh?S.ps->sh->source->name:"-",target?"texture":"back",loop,S.declaration?S.declaration->count:0,S.streams[0].vb?S.streams[0].vb->length:0,S.streams[0].stride);}return false;}
#endif
template<class T>void bindReference(T*& current,T* next){if(current==next)return;if(next)next->AddRef();auto* prior=current;current=next;if(prior)prior->Release();}
GLenum primitive(D3DPRIMITIVETYPE t){switch(t){case D3DPT_POINTLIST:return GL_POINTS;case D3DPT_LINELIST:return GL_LINES;case D3DPT_LINESTRIP:return GL_LINE_STRIP;case D3DPT_TRIANGLESTRIP:return GL_TRIANGLE_STRIP;case D3DPT_TRIANGLEFAN:return GL_TRIANGLE_FAN;default:return GL_TRIANGLES;}}
UINT vertices(D3DPRIMITIVETYPE t,UINT n){return t==D3DPT_TRIANGLELIST?n*3:t==D3DPT_LINELIST?n*2:t==D3DPT_TRIANGLESTRIP||t==D3DPT_TRIANGLEFAN?n+2:t==D3DPT_LINESTRIP?n+1:n;}
GLenum blend(DWORD value){switch(value){case D3DBLEND_ZERO:return GL_ZERO;case D3DBLEND_ONE:return GL_ONE;case D3DBLEND_SRCALPHA:return GL_SRC_ALPHA;case D3DBLEND_INVSRCALPHA:return GL_ONE_MINUS_SRC_ALPHA;case D3DBLEND_SRCCOLOR:return GL_SRC_COLOR;case D3DBLEND_INVSRCCOLOR:return GL_ONE_MINUS_SRC_COLOR;case D3DBLEND_DESTALPHA:return GL_DST_ALPHA;case D3DBLEND_INVDESTALPHA:return GL_ONE_MINUS_DST_ALPHA;case D3DBLEND_DESTCOLOR:return GL_DST_COLOR;case D3DBLEND_INVDESTCOLOR:return GL_ONE_MINUS_DST_COLOR;default:return GL_ONE;}}
GLenum address(DWORD value){return value==D3DTADDRESS_CLAMP?GL_CLAMP_TO_EDGE:value==D3DTADDRESS_MIRROR?GL_MIRRORED_REPEAT:GL_REPEAT;}
void upload(XenonBuffer* b,GLenum target){
    glBindBuffer(target,b->id);
    if(!b->allocated||b->discard){glBufferData(target,b->cpu.size(),nullptr,GL_DYNAMIC_DRAW);b->allocated=true;}
    if(b->dirty&&b->dirtyEnd>b->dirtyBegin)glBufferSubData(target,b->dirtyBegin,b->dirtyEnd-b->dirtyBegin,b->cpu.data()+b->dirtyBegin);
    b->dirty=false;b->discard=false;b->dirtyBegin=b->dirtyEnd=0;
}
HRESULT lockBuffer(XenonBuffer* b,UINT length,UINT offset,UINT size,void** data,DWORD flags){
    if(!data||b->locked||offset>length||size>length-offset)return D3DERR_INVALIDCALL;
    *data=b->cpu.data()+offset;b->locked=true;b->readOnly=(flags&D3DLOCK_READONLY)!=0;
    b->lockBegin=offset;b->lockEnd=offset+(size?size:length-offset);
    if(flags&D3DLOCK_DISCARD)b->discard=true;
    return S_OK;
}
HRESULT unlockBuffer(XenonBuffer* b){
    if(!b->locked)return D3DERR_INVALIDCALL;b->locked=false;
    if(!b->readOnly){
        b->dirtyBegin=b->dirty?std::min(b->dirtyBegin,b->lockBegin):b->lockBegin;
        b->dirtyEnd=b->dirty?std::max(b->dirtyEnd,b->lockEnd):b->lockEnd;b->dirty=true;
    }
    return S_OK;
}
// D3D9's back buffer shares the engine's depth surface (the scene depth). The canvas's own framebuffer has a separate,
// empty depth buffer, so effects drawn after post-processing (e.g. the storm wall) lost occlusion. The back buffer is
// therefore an offscreen framebuffer with the bound D3D depth surface, copied to the canvas in Present.
// Texture targets are drawn Y-flipped (so sampling matches D3D), which also flips the scene depth. The back buffer must
// use the same orientation or anything depth-tested on it (the storm wall) tests against mirrored depth; Present flips
// it back while copying to the canvas.
void attach(){
    if(!S.target||S.target->backbuffer){
        glBindFramebuffer(GL_FRAMEBUFFER,S.backFramebuffer);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,S.depth?GLuint(uintptr_t(S.depth->cpu)):0);
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER,S.framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,S.target->owner->tex->id,S.target->level);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,S.depth?GLuint(uintptr_t(S.depth->cpu)):0);
}
void constants(std::vector<UniformBinding>& list,float bank[256][4]){
    for(auto& entry:list){GLint location=entry.location;const auto& u=entry.uniform;
        float flip=-1.f; // every target, back buffer included, is drawn Y-flipped (see attach())
        const float* values=u.kind==3?&flip:bank[u.reg];size_t size=u.kind==1?64:u.kind==3?4:16;
        if(u.kind==2){if(!entry.valid){glUniform1i(location,u.reg);entry.valid=true;}continue;}
        if(entry.valid&&!memcmp(entry.last.data(),values,size))continue;
        memcpy(entry.last.data(),values,size);entry.valid=true;
        if(u.kind==3)glUniform1f(location,flip);
        else if(u.kind==1){float matrix[16];for(int row=0;row<4;row++)for(int col=0;col<4;col++)matrix[col*4+row]=bank[u.reg+row][col];glUniformMatrix4fv(location,1,GL_FALSE,matrix);}
        else glUniform4fv(location,1,bank[u.reg]);
    }
}
bool prepare(INT baseVertex=0){
    if(!S.vs||!S.ps||!S.vs->sh||!S.ps->sh)return false;
    const bool flip=true;
    glFrontFace((S.cull==D3DCULL_CW)^flip?GL_CCW:GL_CW);
    auto key=std::make_pair(S.vs->sh->id,S.ps->sh->id);auto& program=programs[key];
    if(!program.id){
        program.id=glCreateProgram();glAttachShader(program.id,key.first);glAttachShader(program.id,key.second);glLinkProgram(program.id);
        GLint linked=0;glGetProgramiv(program.id,GL_LINK_STATUS,&linked);
        if(!linked){char log[4096];glGetProgramInfoLog(program.id,sizeof log,nullptr,log);fprintf(stderr,"WebGL link %s/%s: %s\n",S.vs->sh->source->name,S.ps->sh->source->name,log);glDeleteProgram(program.id);program.id=0;return false;}
        for(int stage=0;stage<2;stage++){auto* shader=stage?S.ps->sh:S.vs->sh;auto& list=stage?program.pixel:program.vertex;
            for(size_t i=0;i<shader->source->count;i++){const auto& uniform=shader->source->uniforms[i];GLint location=glGetUniformLocation(program.id,uniform.name);if(location>=0)list.push_back({location,uniform});}}
    }
    if(S.program!=program.id){glUseProgram(program.id);S.program=program.id;}
    constants(program.vertex,S.vertex);constants(program.pixel,S.pixel);
    for(unsigned stage=0;stage<16;stage++){
        auto* texture=S.textures[stage];GLuint id=texture?texture->tex->id:0;
        bool changed=S.bindingsDirty||S.textureIds[stage]!=id;
        if(changed){glActiveTexture(GL_TEXTURE0+stage);glBindTexture(GL_TEXTURE_2D,id);S.textureIds[stage]=id;}
        if(!texture)continue;
        if(!changed&&!S.samplerDirty[stage])continue;
        glSamplerParameteri(S.samplers[stage],GL_TEXTURE_WRAP_S,address(S.sampler[stage][D3DSAMP_ADDRESSU]));
        glSamplerParameteri(S.samplers[stage],GL_TEXTURE_WRAP_T,address(S.sampler[stage][D3DSAMP_ADDRESSV]));
        bool linear=S.sampler[stage][D3DSAMP_MINFILTER]!=D3DTEXF_POINT;
        bool mip=texture->levels>1&&S.sampler[stage][D3DSAMP_MIPFILTER]!=D3DTEXF_NONE;
        glSamplerParameteri(S.samplers[stage],GL_TEXTURE_MIN_FILTER,mip?(linear?GL_LINEAR_MIPMAP_LINEAR:GL_NEAREST_MIPMAP_NEAREST):(linear?GL_LINEAR:GL_NEAREST));
        glSamplerParameteri(S.samplers[stage],GL_TEXTURE_MAG_FILTER,S.sampler[stage][D3DSAMP_MAGFILTER]==D3DTEXF_POINT?GL_NEAREST:GL_LINEAR);
        S.samplerDirty[stage]=false;
    }
    S.bindingsDirty=false;
    if(!S.declaration)return false;
    LayoutKey layoutKey{};layoutKey[0]=S.declaration->identity;layoutKey[1]=S.indices?S.indices->mem->id:0;layoutKey[22]=uint32_t(baseVertex);
    for(unsigned stream=0;stream<4;stream++){const auto& binding=S.streams[stream];layoutKey[2+stream*5]=binding.vb?binding.vb->mem->id:0;layoutKey[3+stream*5]=binding.offset;layoutKey[4+stream*5]=binding.stride;layoutKey[5+stream*5]=binding.frequency;}
    for(UINT i=0;i<S.declaration->count;i++){
        unsigned stream=S.declaration->el[i].Stream;if(stream>=4||!S.streams[stream].vb)return false;
        auto* buffer=S.streams[stream].vb->mem;if(buffer->dirty||!buffer->allocated)upload(buffer,GL_ARRAY_BUFFER);
    }
    auto prior=layouts.find(layoutKey);
    if(prior!=layouts.end()){prior->second.used=++layoutClock;glBindVertexArray(prior->second.vao);return true;}
    if(layouts.size()>=2048){auto oldest=std::min_element(layouts.begin(),layouts.end(),[](const auto& a,const auto& b){return a.second.used<b.second.used;});glDeleteVertexArrays(1,&oldest->second.vao);layouts.erase(oldest);}
    Layout layout;layout.used=++layoutClock;glGenVertexArrays(1,&layout.vao);glBindVertexArray(layout.vao);layouts[layoutKey]=layout;
    if(S.indices)upload(S.indices->mem,GL_ELEMENT_ARRAY_BUFFER);
    for(UINT i=0;i<S.declaration->count;i++){
        const auto& e=S.declaration->el[i];if(e.Stream>=4||!S.streams[e.Stream].vb)return false;
        auto& stream=S.streams[e.Stream];upload(stream.vb->mem,GL_ARRAY_BUFFER);
        unsigned location=e.Usage==D3DDECLUSAGE_POSITION?0:e.Usage==D3DDECLUSAGE_COLOR?1:e.Usage==D3DDECLUSAGE_NORMAL?10:2+e.UsageIndex;
        if(location>=16)return false;
        GLenum type=GL_FLOAT;GLint size=1;bool normalized=false;
        switch(e.Type){case D3DDECLTYPE_FLOAT1:size=1;break;case D3DDECLTYPE_FLOAT2:size=2;break;case D3DDECLTYPE_FLOAT3:size=3;break;case D3DDECLTYPE_FLOAT4:size=4;break;
            case D3DDECLTYPE_D3DCOLOR:case D3DDECLTYPE_UBYTE4N:type=GL_UNSIGNED_BYTE;size=4;normalized=true;break;
            case D3DDECLTYPE_UBYTE4:type=GL_UNSIGNED_BYTE;size=4;break;case D3DDECLTYPE_SHORT2:type=GL_SHORT;size=2;break;case D3DDECLTYPE_SHORT4:type=GL_SHORT;size=4;break;default:return false;}
        bool instanced=(stream.frequency&D3DSTREAMSOURCE_INSTANCEDATA)!=0;
        size_t offset=stream.offset+e.Offset+(instanced?0:size_t(std::max(0,baseVertex))*stream.stride);
        glEnableVertexAttribArray(location);glVertexAttribPointer(location,size,type,normalized,stream.stride,reinterpret_cast<void*>(offset));
        if(instanced)glVertexAttribDivisor(location,std::max(1u,stream.frequency&0x3fffffffu));
    }
    return true;
}
struct Blob:ID3DBlob{XenonShader* shader;explicit Blob(XenonShader* value):shader(value){}LPVOID GetBufferPointer()override{return &shader;}SIZE_T GetBufferSize()override{return sizeof shader;}ULONG Release()override{delete this;return 0;}};
struct Error:ID3DBlob{std::string message;explicit Error(std::string value):message(std::move(value)){}LPVOID GetBufferPointer()override{return message.data();}SIZE_T GetBufferSize()override{return message.size()+1;}ULONG Release()override{delete this;return 0;}};
}
extern "C" HRESULT BrowserD3DCompile(LPCVOID input,SIZE_T length,LPCSTR,const void*,void*,LPCSTR,LPCSTR profile,UINT,UINT,void** output,void** errors){
    bool vertex=profile&&profile[0]=='v';std::string source(static_cast<const char*>(input),length);const BrowserShaderSource* selected=nullptr;
    for(const auto& shader:browserShaders){if(shader.vertex!=vertex||source.find(shader.match)==std::string::npos)continue;
        if(std::string(shader.name)=="post_direct.frag")continue;
        if(!selected||strlen(shader.match)>strlen(selected->match))selected=&shader;
    }
    if(!selected){if(errors)*errors=new Error("No browser shader for native shader source");return E_FAIL;}
    auto*& shader=shaders[selected];if(!shader){
        GLuint id=glCreateShader(vertex?GL_VERTEX_SHADER:GL_FRAGMENT_SHADER);glShaderSource(id,1,&selected->glsl,nullptr);glCompileShader(id);GLint compiled=0;glGetShaderiv(id,GL_COMPILE_STATUS,&compiled);
        if(!compiled){char log[4096];glGetShaderInfoLog(id,sizeof log,nullptr,log);if(errors)*errors=new Error(std::string(selected->name)+": "+log);glDeleteShader(id);return E_FAIL;}
        shader=new XenonShader{id,selected};
    }
    *output=new Blob(shader);if(errors)*errors=nullptr;return S_OK;
}
ULONG IUnknownLite::Release(){if(--refs)return refs;delete this;return 0;}
HRESULT IDirect3DVertexBuffer9::Lock(UINT offset,UINT size,void** data,DWORD flags){return lockBuffer(mem,length,offset,size,data,flags);}
HRESULT IDirect3DVertexBuffer9::Unlock(){return unlockBuffer(mem);}
IDirect3DVertexBuffer9::~IDirect3DVertexBuffer9(){if(mem){forgetBuffer(mem->id);glDeleteBuffers(1,&mem->id);delete mem;}}
HRESULT IDirect3DIndexBuffer9::Lock(UINT offset,UINT size,void** data,DWORD flags){return lockBuffer(mem,length,offset,size,data,flags);}
HRESULT IDirect3DIndexBuffer9::Unlock(){return unlockBuffer(mem);}
IDirect3DIndexBuffer9::~IDirect3DIndexBuffer9(){if(mem){forgetBuffer(mem->id);glDeleteBuffers(1,&mem->id);delete mem;}}
HRESULT IDirect3DSurface9::GetDesc(D3DSURFACE_DESC* d){if(!d)return E_INVALIDARG;*d={};d->Width=width;d->Height=height;d->Format=format;return S_OK;}
HRESULT IDirect3DSurface9::LockRect(D3DLOCKED_RECT* r,const RECT*,DWORD){if(!r||depth||!cpu)return E_NOTIMPL;r->Pitch=width*4;r->pBits=cpu;return S_OK;}
HRESULT IDirect3DSurface9::UnlockRect(){return S_OK;}
IDirect3DSurface9::~IDirect3DSurface9(){if(owner)owner->Release();else if(depth&&cpu){GLuint id=GLuint(uintptr_t(cpu));glDeleteRenderbuffers(1,&id);}else free(cpu);}
HRESULT IDirect3DTexture9::LockRect(UINT level,D3DLOCKED_RECT* r,const RECT* rectangle,DWORD){
    if(!r||level>=levels||rectangle||!tex->staging.empty())return D3DERR_INVALIDCALL;
    UINT w=std::max(1u,width>>level),h=std::max(1u,height>>level);bool block=format==D3DFMT_DXT1||format==D3DFMT_DXT5||format==D3DFMT_ATI2;
    size_t pitch=block?size_t((w+3)/4)*(format==D3DFMT_DXT1?8:16):size_t(w)*(format==D3DFMT_L8?1:format==D3DFMT_A8L8?2:4);
    tex->staging.resize(pitch*(block?(h+3)/4:h));tex->lockedLevel=level;r->Pitch=INT(pitch);r->pBits=tex->staging.data();return S_OK;
}
HRESULT IDirect3DTexture9::UnlockRect(UINT level){
    if(tex->staging.empty()||tex->lockedLevel!=level)return D3DERR_INVALIDCALL;
    UINT w=std::max(1u,width>>level),h=std::max(1u,height>>level);glBindTexture(GL_TEXTURE_2D,tex->id);S.bindingsDirty=true;glPixelStorei(GL_UNPACK_ALIGNMENT,1);
    const auto* bytes=tex->staging.data();
    if((S.s3tc&&(format==D3DFMT_DXT1||format==D3DFMT_DXT5))||(S.rgtc&&format==D3DFMT_ATI2)){
        GLenum compressed=format==D3DFMT_DXT1?0x83F1:format==D3DFMT_DXT5?0x83F3:0x8DBD;
        glCompressedTexImage2D(GL_TEXTURE_2D,level,compressed,w,h,0,tex->staging.size(),bytes);
        std::vector<uint8_t>().swap(tex->staging);return good()?S_OK:E_FAIL;
    }
    std::vector<uint8_t> rgba(size_t(w)*h*4);
    if(format==D3DFMT_DXT1||format==D3DFMT_DXT5||format==D3DFMT_ATI2){if(!fnweb::decodeBlocks(bytes,tex->staging.size(),w,h,format==D3DFMT_DXT1?1:format==D3DFMT_DXT5?3:5,rgba.data(),rgba.size()))return E_FAIL;}
    else if(format==D3DFMT_R32F){glTexImage2D(GL_TEXTURE_2D,level,GL_R32F,w,h,0,GL_RED,GL_FLOAT,bytes);std::vector<uint8_t>().swap(tex->staging);return good()?S_OK:E_FAIL;}
    else for(size_t i=0;i<size_t(w)*h;i++){
        if(format==D3DFMT_L8){rgba[i*4]=rgba[i*4+1]=rgba[i*4+2]=bytes[i];rgba[i*4+3]=255;}
        else if(format==D3DFMT_A8L8){rgba[i*4]=rgba[i*4+1]=rgba[i*4+2]=bytes[i*2];rgba[i*4+3]=bytes[i*2+1];}
        else if(format==D3DFMT_A2R10G10B10){uint32_t v;memcpy(&v,bytes+i*4,4);rgba[i*4]=uint8_t(((v>>20)&1023)*255/1023);rgba[i*4+1]=uint8_t(((v>>10)&1023)*255/1023);rgba[i*4+2]=uint8_t((v&1023)*255/1023);rgba[i*4+3]=uint8_t((v>>30)*85);}
        else {rgba[i*4]=bytes[i*4+2];rgba[i*4+1]=bytes[i*4+1];rgba[i*4+2]=bytes[i*4];rgba[i*4+3]=format==D3DFMT_X8R8G8B8?255:bytes[i*4+3];}
    }
    glTexImage2D(GL_TEXTURE_2D,level,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());std::vector<uint8_t>().swap(tex->staging);return good()?S_OK:E_FAIL;
}
HRESULT IDirect3DTexture9::GetSurfaceLevel(UINT level,IDirect3DSurface9** output){if(!output||level>=levels)return E_INVALIDARG;auto* s=new IDirect3DSurface9;s->owner=this;AddRef();s->level=level;s->width=std::max(1u,width>>level);s->height=std::max(1u,height>>level);s->format=format;*output=s;return S_OK;}
HRESULT IDirect3DTexture9::GetLevelDesc(UINT level,D3DSURFACE_DESC* d){if(!d||level>=levels)return E_INVALIDARG;*d={};d->Width=std::max(1u,width>>level);d->Height=std::max(1u,height>>level);d->Format=format;return S_OK;}
IDirect3DTexture9::~IDirect3DTexture9(){if(tex){glDeleteTextures(1,&tex->id);S.bindingsDirty=true;delete tex;}}
HRESULT IDirect3DDevice9::CreateTexture(UINT w,UINT h,UINT n,DWORD usage,D3DFORMAT fmt,D3DPOOL,IDirect3DTexture9** out,HANDLE*){
    if(!out||!w||!h||w>16384||h>16384)return E_INVALIDARG;
    auto* t=new IDirect3DTexture9;t->width=w;t->height=h;t->levels=n?n:1;t->format=fmt;t->usage=usage;t->tex=new XenonTexture;
    glGenTextures(1,&t->tex->id);glBindTexture(GL_TEXTURE_2D,t->tex->id);S.bindingsDirty=true;glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAX_LEVEL,t->levels-1);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    if(usage&D3DUSAGE_RENDERTARGET)glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    *out=t;return good()?S_OK:E_FAIL;
}
HRESULT IDirect3DDevice9::CreateVertexBuffer(UINT n,DWORD,DWORD,D3DPOOL,IDirect3DVertexBuffer9** out,HANDLE*){if(!out)return E_INVALIDARG;auto* b=new IDirect3DVertexBuffer9;b->length=n;b->mem=new XenonBuffer;b->mem->cpu.resize(n);b->mem->dirtyEnd=n;glGenBuffers(1,&b->mem->id);*out=b;return S_OK;}
HRESULT IDirect3DDevice9::CreateIndexBuffer(UINT n,DWORD,D3DFORMAT fmt,D3DPOOL,IDirect3DIndexBuffer9** out,HANDLE*){if(!out)return E_INVALIDARG;auto* b=new IDirect3DIndexBuffer9;b->length=n;b->is32=fmt==D3DFMT_INDEX32;b->mem=new XenonBuffer;b->mem->cpu.resize(n);b->mem->dirtyEnd=n;glGenBuffers(1,&b->mem->id);*out=b;return S_OK;}
HRESULT IDirect3DDevice9::CreateVertexDeclaration(const D3DVERTEXELEMENT9* el,IDirect3DVertexDeclaration9** out){if(!el||!out)return E_INVALIDARG;auto* d=new IDirect3DVertexDeclaration9;d->identity=++S.declarationSerial;while(d->count<16&&el[d->count].Stream!=0xff){d->el[d->count]=el[d->count];d->count++;}*out=d;return S_OK;}
HRESULT IDirect3DDevice9::CreateVertexShader(const DWORD* code,IDirect3DVertexShader9** out){if(!code||!out)return E_INVALIDARG;*out=new IDirect3DVertexShader9;memcpy(&(*out)->sh,code,sizeof(XenonShader*));return S_OK;}
HRESULT IDirect3DDevice9::CreatePixelShader(const DWORD* code,IDirect3DPixelShader9** out){if(!code||!out)return E_INVALIDARG;*out=new IDirect3DPixelShader9;memcpy(&(*out)->sh,code,sizeof(XenonShader*));return S_OK;}
HRESULT IDirect3DDevice9::CreateDepthStencilSurface(UINT w,UINT h,D3DFORMAT format,D3DMULTISAMPLE_TYPE,DWORD,BOOL,IDirect3DSurface9** out,HANDLE*){if(!out)return E_INVALIDARG;auto* d=new IDirect3DSurface9;d->width=w;d->height=h;d->format=format;d->depth=true;GLuint id;glGenRenderbuffers(1,&id);glBindRenderbuffer(GL_RENDERBUFFER,id);glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,w,h);d->cpu=reinterpret_cast<void*>(uintptr_t(id));*out=d;return good()?S_OK:E_FAIL;}
HRESULT IDirect3DDevice9::CreateOffscreenPlainSurface(UINT w,UINT h,D3DFORMAT format,D3DPOOL,IDirect3DSurface9** out,HANDLE*){if(!out||!w||!h)return E_INVALIDARG;auto* s=new IDirect3DSurface9;s->width=w;s->height=h;s->format=format;s->cpu=calloc(size_t(w)*h,4);*out=s;return s->cpu?S_OK:E_OUTOFMEMORY;}
HRESULT IDirect3DDevice9::SetRenderTarget(DWORD,IDirect3DSurface9* s){bindReference(S.target,s);attach();return hot("SetRenderTarget")?S_OK:E_FAIL;}
HRESULT IDirect3DDevice9::GetRenderTarget(DWORD,IDirect3DSurface9** out){if(!out||!S.target)return E_FAIL;*out=S.target;(*out)->AddRef();return S_OK;}
HRESULT IDirect3DDevice9::SetDepthStencilSurface(IDirect3DSurface9* s){bindReference(S.depth,s);attach();return hot("SetDepthStencilSurface")?S_OK:E_FAIL;}
HRESULT IDirect3DDevice9::GetDepthStencilSurface(IDirect3DSurface9** out){if(!out)return E_INVALIDARG;*out=S.depth;if(*out)(*out)->AddRef();return S_OK;}
HRESULT IDirect3DDevice9::GetBackBuffer(UINT,UINT,D3DBACKBUFFER_TYPE,IDirect3DSurface9** out){if(!out)return E_INVALIDARG;*out=S.back;(*out)->AddRef();return S_OK;}
HRESULT IDirect3DDevice9::GetRenderTargetData(IDirect3DSurface9* rt,IDirect3DSurface9* dst){if(!rt||!dst||!dst->cpu||rt->width!=dst->width||rt->height!=dst->height)return E_INVALIDARG;auto* saved=S.target;S.target=rt;attach();glReadPixels(0,0,rt->width,rt->height,GL_RGBA,GL_UNSIGNED_BYTE,dst->cpu);S.target=saved;attach();auto* p=static_cast<uint8_t*>(dst->cpu);std::vector<uint8_t> row(size_t(rt->width)*4);for(UINT y=0;y<rt->height/2;y++){auto* a=p+size_t(y)*row.size();auto* b=p+size_t(rt->height-1-y)*row.size();memcpy(row.data(),a,row.size());memcpy(a,b,row.size());memcpy(b,row.data(),row.size());}for(size_t i=0;i<size_t(rt->width)*rt->height;i++)std::swap(p[i*4],p[i*4+2]);return good()?S_OK:E_FAIL;}
HRESULT IDirect3DDevice9::SetViewport(const D3DVIEWPORT9* v){if(!v)return E_INVALIDARG;UINT height=S.target?S.target->height:S.height;glViewport(v->X,height-v->Y-v->Height,v->Width,v->Height);glDepthRangef(v->MinZ,v->MaxZ);return S_OK;}
HRESULT IDirect3DDevice9::Clear(DWORD,const void*,DWORD flags,D3DCOLOR color,float z,DWORD stencil){GLbitfield bits=0;if(flags&D3DCLEAR_TARGET){bits|=GL_COLOR_BUFFER_BIT;glClearColor(float((color>>16)&255)/255,float((color>>8)&255)/255,float(color&255)/255,float(color>>24)/255);}if(flags&D3DCLEAR_ZBUFFER){bits|=GL_DEPTH_BUFFER_BIT;glClearDepthf(z);}if(flags&D3DCLEAR_STENCIL){bits|=GL_STENCIL_BUFFER_BIT;glClearStencil(stencil);}if(!S.depthWrite)glDepthMask(GL_TRUE);glClear(bits);if(!S.depthWrite)glDepthMask(GL_FALSE);return hot("Clear")?S_OK:E_FAIL;}
HRESULT IDirect3DDevice9::BeginScene(){return S_OK;}HRESULT IDirect3DDevice9::EndScene(){return S_OK;}
HRESULT IDirect3DDevice9::Present(const RECT*,const RECT*,HWND,const void*){
    double now=emscripten_get_now(),entered=now;if(S.returned>=0)S.workMs+=now-S.returned;
    if(S.presented>=0)while(now-S.presented<1000.0/45.0){
        emscripten_sleep(unsigned(std::max(1.0,1000.0/45.0-(now-S.presented))));now=emscripten_get_now();
    }
    double paced=emscripten_get_now();S.paceMs+=paced-entered;if(S.presented>=0)S.worstMs=std::max(S.worstMs,paced-S.presented);S.presented=paced; // strict cap: releases >= 1000/45 ms apart
    glBindFramebuffer(GL_READ_FRAMEBUFFER,S.backFramebuffer);glBindFramebuffer(GL_DRAW_FRAMEBUFFER,0);
    glBlitFramebuffer(0,0,S.width,S.height,0,S.height,S.width,0,GL_COLOR_BUFFER_BIT,GL_NEAREST);attach();
    glFlush();emscripten_sleep(0);S.yieldMs+=emscripten_get_now()-paced;
#ifdef FN_BROWSER
    browserGamepadFrame();
#endif
    now=S.returned=emscripten_get_now();
    if(!S.reportTime)S.reportTime=now;
    S.diagnose=false;if(++S.presents%45==0){if(!good()){S.glErrors++;if(S.diagnosed<8)S.diagnose=true;}printf("browser Present: %u frames; last 45 average %.2f fps (includes loading); sampled GL errors %u; avg work %.2f ms, cap wait %.2f ms, browser yield %.2f ms, worst interval %.2f ms\n",S.presents,45000.0/(now-S.reportTime),S.glErrors,S.workMs/45,S.paceMs/45,S.yieldMs/45,S.worstMs);S.reportTime=now;S.workMs=S.paceMs=S.yieldMs=S.worstMs=0;}
    return S_OK;
}
HRESULT IDirect3DDevice9::SetRenderState(D3DRENDERSTATETYPE type,DWORD value){
    switch(type){
    case D3DRS_ZENABLE:if(value)glEnable(GL_DEPTH_TEST);else glDisable(GL_DEPTH_TEST);break;
    case D3DRS_ZWRITEENABLE:S.depthWrite=value!=0;glDepthMask(value?GL_TRUE:GL_FALSE);break;
    case D3DRS_ZFUNC:glDepthFunc(GL_NEVER+std::clamp(value,1u,8u)-1);break;
    case D3DRS_CULLMODE:
        S.cull=value;
        if(value==D3DCULL_NONE)glDisable(GL_CULL_FACE);
        else{glEnable(GL_CULL_FACE);glCullFace(GL_BACK);glFrontFace(value==D3DCULL_CW?GL_CCW:GL_CW);}
        break;
    case D3DRS_ALPHABLENDENABLE:if(value)glEnable(GL_BLEND);else glDisable(GL_BLEND);break;
    case D3DRS_SRCBLEND:S.src=blend(value);glBlendFunc(S.src,S.dst);break;
    case D3DRS_DESTBLEND:S.dst=blend(value);glBlendFunc(S.src,S.dst);break;
    case D3DRS_BLENDOP:glBlendEquation(value==2?GL_FUNC_SUBTRACT:value==3?GL_FUNC_REVERSE_SUBTRACT:value==4?GL_MIN:value==5?GL_MAX:GL_FUNC_ADD);break;
    case D3DRS_COLORWRITEENABLE:glColorMask(value&1,value&2,value&4,value&8);break;
    case D3DRS_FILLMODE:if(value!=D3DFILL_SOLID)return E_NOTIMPL;break;
    default:break;
    }
    return S_OK;
}
HRESULT IDirect3DDevice9::SetSamplerState(DWORD slot,D3DSAMPLERSTATETYPE type,DWORD value){if(slot>=16)return E_INVALIDARG;if(S.sampler[slot][type]!=value)S.samplerDirty[slot]=true;S.sampler[slot][type]=value;return S_OK;}
#ifdef FN_BROWSER
HRESULT IDirect3DDevice9::GetSamplerState(DWORD slot,D3DSAMPLERSTATETYPE type,DWORD* value){if(slot>=16||!value)return E_INVALIDARG;*value=S.sampler[slot][type];return S_OK;}
#endif
HRESULT IDirect3DDevice9::SetTexture(DWORD slot,IDirect3DTexture9* t){if(slot>=16)return E_INVALIDARG;if(S.textures[slot]==t)return S_OK;if(t)t->AddRef();auto* prior=S.textures[slot];S.textures[slot]=t;if(prior)prior->Release();return S_OK;}
HRESULT IDirect3DDevice9::SetVertexShader(IDirect3DVertexShader9* s){bindReference(S.vs,s);return S_OK;}HRESULT IDirect3DDevice9::SetPixelShader(IDirect3DPixelShader9* s){bindReference(S.ps,s);return S_OK;}
HRESULT IDirect3DDevice9::SetVertexShaderConstantF(UINT reg,const float* p,UINT n){if(reg>256||n>256-reg||!p)return E_INVALIDARG;memcpy(S.vertex[reg],p,size_t(n)*16);return S_OK;}
HRESULT IDirect3DDevice9::SetPixelShaderConstantF(UINT reg,const float* p,UINT n){if(reg>256||n>256-reg||!p)return E_INVALIDARG;memcpy(S.pixel[reg],p,size_t(n)*16);return S_OK;}
// D3D9: SetVertexDeclaration and SetFVF override each other; whichever was set last is active.
HRESULT IDirect3DDevice9::SetVertexDeclaration(IDirect3DVertexDeclaration9* d){bindReference(S.declaration,d);S.fvf=0;return S_OK;}
HRESULT IDirect3DDevice9::SetFVF(DWORD value){S.fvf=value;return S_OK;}
HRESULT IDirect3DDevice9::SetStreamSource(UINT stream,IDirect3DVertexBuffer9* b,UINT offset,UINT stride){if(stream>=4)return E_INVALIDARG;if(S.streams[stream].vb!=b){if(b)b->AddRef();auto* prior=S.streams[stream].vb;S.streams[stream].vb=b;if(prior)prior->Release();}S.streams[stream].offset=offset;S.streams[stream].stride=stride;return S_OK;}
HRESULT IDirect3DDevice9::SetStreamSourceFreq(UINT stream,UINT value){if(stream>=4)return E_INVALIDARG;S.streams[stream].frequency=value;return S_OK;}
HRESULT IDirect3DDevice9::SetIndices(IDirect3DIndexBuffer9* b){if(S.indices!=b){if(b)b->AddRef();auto* prior=S.indices;S.indices=b;if(prior)prior->Release();}return S_OK;}
HRESULT IDirect3DDevice9::DrawPrimitive(D3DPRIMITIVETYPE type,UINT start,UINT count){if(!prepare())return E_FAIL;glDrawArrays(primitive(type),start,vertices(type,count));return hot("DrawPrimitive")?S_OK:E_FAIL;}
HRESULT IDirect3DDevice9::DrawIndexedPrimitive(D3DPRIMITIVETYPE type,INT base,UINT,UINT,UINT start,UINT count){if(base<0||!S.indices||!prepare(base))return E_FAIL;upload(S.indices->mem,GL_ELEMENT_ARRAY_BUFFER);UINT instances=S.streams[0].frequency&D3DSTREAMSOURCE_INDEXEDDATA?S.streams[0].frequency&0x3fffffff:1;glDrawElementsInstanced(primitive(type),vertices(type,count),S.indices->is32?GL_UNSIGNED_INT:GL_UNSIGNED_SHORT,reinterpret_cast<void*>(uintptr_t(start)*(S.indices->is32?4:2)),instances);return hot("DrawIndexedPrimitive")?S_OK:E_FAIL;}
HRESULT IDirect3DDevice9::DrawPrimitiveUP(D3DPRIMITIVETYPE type,UINT count,const void* data,UINT stride){
    if(!data||!stride)return E_INVALIDARG;size_t size=size_t(vertices(type,count))*stride;if(size>4*1024*1024)return E_INVALIDARG;
    if(!S.scratchBuffer||S.scratchBuffer->length<size){if(S.scratchBuffer)S.scratchBuffer->Release();CreateVertexBuffer(UINT(std::max(size,size_t(4096))),D3DUSAGE_DYNAMIC,0,D3DPOOL_DEFAULT,&S.scratchBuffer,nullptr);}
    auto* vb=S.scratchBuffer;void* target=nullptr;vb->Lock(0,UINT(size),&target,D3DLOCK_DISCARD);memcpy(target,data,size);vb->Unlock();
    Binding previous=S.streams[0];auto* old=S.declaration;IDirect3DVertexDeclaration9 declaration;
    if(S.fvf&D3DFVF_XYZW){declaration.el[0]={0,0,D3DDECLTYPE_FLOAT4,0,D3DDECLUSAGE_POSITION,0};declaration.el[1]={0,16,D3DDECLTYPE_FLOAT2,0,D3DDECLUSAGE_TEXCOORD,0};declaration.count=2;S.declaration=&declaration;}
    S.streams[0]={vb,0,stride,1};auto result=DrawPrimitive(type,0,count);S.streams[0]=previous;S.declaration=old;return result;
}
HRESULT IDirect3D9::CreateDevice(UINT,D3DDEVTYPE,HWND,DWORD,D3DPRESENT_PARAMETERS* pp,IDirect3DDevice9** out){
    if(!pp||!out)return E_INVALIDARG;EmscriptenWebGLContextAttributes attributes;emscripten_webgl_init_context_attributes(&attributes);attributes.majorVersion=2;attributes.minorVersion=0;attributes.alpha=EM_FALSE;attributes.antialias=EM_FALSE;attributes.depth=EM_FALSE;attributes.stencil=EM_FALSE;
    // The worker's OffscreenCanvas is shown whenever the game thread yields (cap sleeps, mid-frame waits), not only
    // after Present. Without a preserved drawing buffer each extra presentation shows a cleared (black) canvas, which
    // flickers constantly. Keeping it means the canvas always holds the last complete frame blitted in Present.
    attributes.preserveDrawingBuffer=EM_TRUE;
    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context=emscripten_webgl_create_context("#canvas",&attributes);if(context<=0||emscripten_webgl_make_context_current(context)!=EMSCRIPTEN_RESULT_SUCCESS)return E_FAIL;
    S.s3tc=emscripten_webgl_enable_extension(context,"WEBGL_compressed_texture_s3tc");
    S.rgtc=emscripten_webgl_enable_extension(context,"EXT_texture_compression_rgtc");
    S.width=pp->BackBufferWidth;S.height=pp->BackBufferHeight;emscripten_set_canvas_element_size("#canvas",S.width,S.height);glGenVertexArrays(1,&S.vao);glBindVertexArray(S.vao);glGenFramebuffers(1,&S.framebuffer);glGenSamplers(16,S.samplers);for(unsigned slot=0;slot<16;slot++){glBindSampler(slot,S.samplers[slot]);S.samplerDirty[slot]=true;}
    S.back=new IDirect3DSurface9;S.back->width=S.width;S.back->height=S.height;S.back->format=D3DFMT_X8R8G8B8;S.back->backbuffer=true;S.target=S.back;S.target->AddRef();
    S.autoDepth=new IDirect3DSurface9;S.autoDepth->width=S.width;S.autoDepth->height=S.height;S.autoDepth->depth=true;S.autoDepth->format=D3DFMT_D24S8;
    GLuint defaultDepth;glGenRenderbuffers(1,&defaultDepth);glBindRenderbuffer(GL_RENDERBUFFER,defaultDepth);glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,S.width,S.height);S.autoDepth->cpu=reinterpret_cast<void*>(uintptr_t(defaultDepth));
    S.depth=S.autoDepth;S.depth->AddRef();
    glGenRenderbuffers(1,&S.backColor);glBindRenderbuffer(GL_RENDERBUFFER,S.backColor);glRenderbufferStorage(GL_RENDERBUFFER,GL_RGBA8,S.width,S.height);
    glGenFramebuffers(1,&S.backFramebuffer);glBindFramebuffer(GL_FRAMEBUFFER,S.backFramebuffer);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,S.backColor);attach();
    glViewport(0,0,S.width,S.height);*out=new IDirect3DDevice9;return good()?S_OK:E_FAIL;
}
HRESULT IDirect3D9::GetAdapterIdentifier(UINT,DWORD,D3DADAPTER_IDENTIFIER9* id){if(!id)return E_INVALIDARG;*id={};strcpy(id->Description,"Browser WebGL2");return S_OK;}
IDirect3D9* Direct3DCreate9(UINT){return new IDirect3D9;}
extern "C" double browserLastPresentRelease(){return S.presented;}
