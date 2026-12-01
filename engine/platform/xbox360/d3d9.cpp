// Engine360 Xbox 360 backend: the Direct3D 9 subset (include/d3d9.h) on xsdk's Xenos GPU layer.
// Origin: Fortnite360 engine/xbox360/d3d9.cpp; see docs/PROVENANCE.md.
//
// - GPU memory: big write-combined arenas from xsdk_gpu_alloc, sub-allocated (64 KB pages per buffer would waste most
//   of the 512 MB). CPU writes go through staging copies, flushed with 32-bit stores on Unlock.
// - Render targets: eDRAM holds the one being drawn; leaving a texture target resolves eDRAM into it, and Present
//   resolves into the next front buffer. Clear is a full-screen draw (eDRAM keeps no separate clear).
// - Instancing (SetStreamSourceFreq): each instance is its own draw, with the instance stream pointed at that
//   instance's data and a stride of 0, so the unchanged per-instance vertex inputs read it for every vertex.
// - Shaders: precompiled xost containers found from the HLSL source (shaders.cpp); vertex shaders get a patched copy
//   per vertex layout, as xsdk patches fetches in place.
#include <d3d9.h>
#include <string>
#include "resource_lifetime.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <tuple>
#include <thread>
#include <chrono>
#include <vector>
#include "xenon_shaders.h"
#include "texture_bytes.h"
#include "constant_cache.h"
#include "gpu_epochs.h"
#include "presentation_scale.h"
#include "xsdk/gpu.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

#define XLOG(...) xsdk_log_write(__VA_ARGS__)

// SDK tiling helper, used only for the bounded diagnostic readbacks below.
extern "C" uint32_t xsdk_tiled_2d(uint32_t x, uint32_t y, uint32_t pitch, uint32_t bytesLog2);
extern bool g_xSceneCheck;
extern bool g_xGpuCapture;
extern bool g_xLegacySync;
bool g_xBootLoading=false;
static uint32_t g_presentWidth=1280,g_presentHeight=720;
static volatile uint32_t* g_fallbackResolve=nullptr;
static XenonPresentationScale g_presentationScale;

// Watchdog status (xbox_main.cpp logs it every few seconds): the last GPU step entered and running counts.
volatile const char* g_xStage = "start";
volatile uint32_t g_xDraws, g_xFrames, g_xClears, g_xResolves, g_xTargets;
extern bool g_xDetailedTrace;
static uint32_t g_shaderBinds,g_uniformGroups,g_literalGroups,g_traceFences,g_textureBinds;
static uint32_t g_textureFetchWords[16][6];
static bool g_textureFetchValid[16];
static bool g_stateValid=false,g_vertexFetchValid[4]{};
static uint32_t g_vertexFetchAddress[4]{},g_vertexFetchSize[4]{};
static uint32_t g_stateBinds,g_vertexBinds,g_bufferUploads,g_layoutHits,g_layoutMisses,g_samplerBuilds;
static void setVertices(uint32_t stream,uint32_t address,uint32_t size) {
    if(!g_vertexFetchValid[stream] || g_vertexFetchAddress[stream]!=address || g_vertexFetchSize[stream]!=size) {
        xsdk_gpu_set_vertices(stream,address,size);g_vertexBinds++;
        g_vertexFetchValid[stream]=true;g_vertexFetchAddress[stream]=address;g_vertexFetchSize[stream]=size;
    }
}
static XenonConstantCache g_vertexConstants,g_pixelConstants;
static XenonLiteralOwner g_vertexLiteralOwner,g_pixelLiteralOwner;
static const XsdkShader* g_boundVertex;
static const XsdkShader* g_boundPixel;
static void invalidateSubmission() {
    g_vertexConstants.invalidate();g_pixelConstants.invalidate();
    g_vertexLiteralOwner.invalidate();g_pixelLiteralOwner.invalidate();
    g_boundVertex=g_boundPixel=nullptr;
    memset(g_textureFetchValid,0,sizeof g_textureFetchValid);
    memset(g_vertexFetchValid,0,sizeof g_vertexFetchValid);g_stateValid=false;
}
static uint64_t timestampNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static XenonGpuEpochs g_gpuEpochs;
static uint32_t g_fullDrains=0,g_frameWaits=0,g_bufferRenames=0,g_renameFallbacks=0;
static uint32_t g_renameBytes=0,g_arenaReservedBytes=0;
static uint64_t g_frameSyncNs;
// Bounded render-thread telemetry; no allocation, sorting or per-frame log I/O.
static void recordFrameTiming(uint64_t presentStarted,uint64_t endSyncNs,uint64_t acquireNs,uint64_t queueNs) {
    static uint64_t previous=0,window=0,total=0,worst=0,beforePresent=0,inPresent=0,syncTotal=0,endSyncTotal=0,acquireTotal=0,queueTotal=0;
    static uint32_t frames=0,overBudget=0,over50=0,over100=0;
    if(g_xBootLoading){previous=0;return;} // disk-loading gaps are not gameplay frame times
    uint64_t stamp=timestampNs();
    if(previous && (!g_xGpuCapture || g_xFrames!=12)) {
        beforePresent+=presentStarted-previous;inPresent+=stamp-presentStarted;
        syncTotal+=g_frameSyncNs;endSyncTotal+=endSyncNs;acquireTotal+=acquireNs;queueTotal+=queueNs;
        uint64_t delta=stamp-previous;total+=delta;worst=std::max(worst,delta);frames++;
        overBudget+=delta>33400000;over50+=delta>50000000;over100+=delta>100000000;
    }
    previous=stamp;
    if(!window)window=stamp;
    if(stamp-window>=5000000000ull && frames) {
        XLOG("frame pacing: %.1f fps, avg %.2f ms, max %.2f ms | >33.4ms %u >50ms %u >100ms %u / %u frames (capture frame excluded when enabled)",
            frames*1e9/double(total),total/1e6/frames,worst/1e6,overBudget,over50,over100,frames);
        XLOG("frame phases avg: before Present %.2f ms | Present %.2f ms | explicit sync %.2f ms (end %.2f ms) | acquire %.2f ms queue %.2f ms",beforePresent/1e6/frames,inPresent/1e6/frames,syncTotal/1e6/frames,endSyncTotal/1e6/frames,acquireTotal/1e6/frames,queueTotal/1e6/frames);
        beforePresent=inPresent=syncTotal=endSyncTotal=acquireTotal=queueTotal=0;
        XLOG("submission totals: shader binds %u uniform groups %u literal groups %u diagnostic fences %u texture binds %u",g_shaderBinds,g_uniformGroups,g_literalGroups,g_traceFences,g_textureBinds);
        XLOG("GPU lifetimes: renames %u retained %u bytes; full drains %u frame waits %u rename fallbacks %u; pending frames %u",g_bufferRenames,g_renameBytes,g_fullDrains,g_frameWaits,g_renameFallbacks,g_gpuEpochs.count);
        XLOG("GPU arenas: %u reserved bytes (VB/IB/texture allocations; excludes SDK-owned allocations)",g_arenaReservedBytes);
        XLOG("submission detail: state groups %u vertex fetches %u buffer uploads %u",g_stateBinds,g_vertexBinds,g_bufferUploads);
        XLOG("vertex layout cache: hits %u misses %u; sampler states built %u",g_layoutHits,g_layoutMisses,g_samplerBuilds);
        window=stamp;total=worst=0;frames=overBudget=over50=over100=0;
    }
}
extern "C" void xenonStatus(char* out, int size) {
    XsdkGpuStats st;
    xsdk_gpu_stats(&st);
    snprintf(out, size, "stage %s | frames %u draws %u clears %u resolves %u targets %u | gpu dwords %llu kicks %u waits %u waited %llu us swaps %u fence %u/%u",
             (const char*)g_xStage, g_xFrames, g_xDraws, g_xClears, g_xResolves, g_xTargets, (unsigned long long)st.dwords, st.kicks,
             st.waits, (unsigned long long)st.waited_us, st.swaps, st.swap_fence_landed, st.swap_fence);
}

// GPU trace retains 1024 steps. Normal mode fences every 128; --gputrace restores detailed groups of 8.
namespace {
struct XTrace {
    uint32_t fence, frame, draw;
    const char *what, *vs, *ps;
    uint32_t a, b, c;
};
XTrace g_trace[1024];
uint32_t g_traceN;
}  // namespace
static void xtrace(const char* what, const char* vs, const char* ps, uint32_t a, uint32_t b, uint32_t c) {
    XTrace& t = g_trace[g_traceN & 1023];
    t = {0, g_xFrames, g_xDraws, what, vs ? vs : "-", ps ? ps : "-", a, b, c};
    // A fence emits PS_DONE_TS and submits a GPU segment. Keep draw-level diagnostic barriers opt-in;
    // the normal frame/resource fences below still protect all GPU memory lifetimes. (Made by Codex)
    if ((++g_traceN & 7u) == 0 && g_xDetailedTrace) {t.fence=xsdk_gpu_fence();g_traceFences++;}
}
// Logs the group of steps the GPU stopped in (called by the watchdog when nothing moves).
extern "C" void xenonTraceDump() {
    uint32_t n = g_traceN, first = n > 1024 ? n - 1024 : 0, stuck = n;
    for (uint32_t i = first; i < n; i++) {
        const XTrace& t = g_trace[i & 1023];
        if (t.fence && !xsdk_gpu_fence_done(t.fence)) {
            stuck = i;
            break;
        }
    }
    if (stuck == n) {
        xsdk_log_write("trace: no unfinished draw diagnostic fence (%u steps); last CPU-submitted steps follow, GPU stop is not isolated", n);
        uint32_t from=n>16?std::max(first,n-16):first;
        for(uint32_t i=from;i<n;i++){const XTrace& t=g_trace[i&1023];
            xsdk_log_write("trace %u: frame %u draw %u %s vs %s ps %s | %u %u 0x%X",i,t.frame,t.draw,t.what,t.vs,t.ps,t.a,t.b,t.c);}
        return;
    }
    uint32_t from = stuck >= 15 ? stuck - 15 : 0;
    xsdk_log_write("trace: the GPU stopped in steps %u-%u (frame %u); the last 16:", stuck >= (g_xDetailedTrace?7u:127u) ? stuck - (g_xDetailedTrace?7u:127u) : 0, stuck,
                   g_trace[stuck & 1023].frame);
    for (uint32_t i = std::max(from, first); i <= stuck; i++) {
        const XTrace& t = g_trace[i & 1023];
        xsdk_log_write("trace %u: frame %u draw %u %s vs %s ps %s | %u %u 0x%X%s", i, t.frame, t.draw, t.what, t.vs, t.ps, t.a,
                       t.b, t.c, t.fence ? (xsdk_gpu_fence_done(t.fence) ? " [done]" : " [NOT DONE]") : "");
    }
}

// CPU/GPU sync: the engine rewrites dynamic buffers (instances, skinned meshes, UP vertices) every frame, as D3D9's
// DISCARD lets it. Here the GPU reads that same memory, so rewriting one the GPU may still read waits for it first.
// DISCARD renames storage while old readers remain in flight. All other rewrites/releases wait for their owning epoch.
static uint32_t g_gpuWaitMs = 3000;
static bool gpuFenceDone(uint32_t fence){return xsdk_gpu_fence_done(fence);}
static bool resourcePending(uint32_t epoch){return g_gpuEpochs.pending(epoch,gpuFenceDone);}
static bool waitGpuFence(uint32_t fence,const char* why){
    uint64_t started=timestampNs();
    if(xsdk_gpu_wait(fence,g_gpuWaitMs)<0){
        XLOG("d3d9: the GPU did not finish within %u ms (%s); resources preserved",g_gpuWaitMs,why);
        xenonTraceDump();g_xStage="GPU timeout (resources preserved)";
        for(;;)std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    g_frameSyncNs+=timestampNs()-started;return true;
}
static void gpuSync(const char* why){
    ++g_fullDrains;waitGpuFence(xsdk_gpu_fence(),why);g_gpuEpochs.completeAll();
}
static void finishGpuFrame(){
    if(g_xLegacySync){gpuSync("legacy end of frame");return;}
    if(!g_gpuEpochs.finish(xsdk_gpu_fence(),gpuFenceDone,[](uint32_t fence){
        if(!gpuFenceDone(fence)){++g_frameWaits;return waitGpuFence(fence,"oldest frame slot");}
        return true;
    })){
        // Defensive fallback never retires a frame whose fence failed.
        gpuSync("frame ownership fallback");
    }
}

// Capture once per launch, after completion, without a frame-sized CPU buffer.
// Scene textures are native ARGB words; presentation buffers are RGBA words.
static void captureTiled(const char* path, volatile const uint32_t* pixels, uint32_t width,
                         uint32_t height, uint32_t pitch, bool rgba) {
    FILE* f = fopen(path, "wb");
    std::string fallback;
    if (!f && !strncmp(path, "game:", 5)) {  // Engine360: Xenia's game: is read-only; cache: is the emulator's storage
        fallback = std::string("cache:") + (path + 5);
        f = fopen(fallback.c_str(), "wb");
        if (f) path = fallback.c_str();
    }
    if (!f) { XLOG("capture: cannot write %s", path); return; }
    XLOG("capture: writing %s", path);
    // Quarter-size diagnostics avoid multi-second USB/WC readback stalls.
    const uint32_t step = width >= 1280 && height >= 720 ? 4 : 1;
    const uint32_t outWidth = width / step, outHeight = height / step;
    fprintf(f, "P6\n%u %u\n255\n", outWidth, outHeight);
    std::vector<uint8_t> row(outWidth * 3);
    bool good = true;
    for (uint32_t y = 0; y < outHeight && good; y++) {
        for (uint32_t x = 0; x < outWidth; x++) {
            uint32_t word = pixels[xsdk_tiled_2d(x * step, y * step, pitch, 2) / 4];
            row[x * 3] = (uint8_t)(word >> (rgba ? 24 : 16));
            row[x * 3 + 1] = (uint8_t)(word >> (rgba ? 16 : 8));
            row[x * 3 + 2] = (uint8_t)(word >> (rgba ? 8 : 0));
        }
        good = fwrite(row.data(), 1, row.size(), f) == row.size();
    }
    fclose(f);
    XLOG("capture: %s %ux%u %s", path, outWidth, outHeight, good ? "saved" : "write failed");
}

// ---------------------------------------------------------------- GPU memory
namespace {
const uint32_t kArenaBytes = 32u << 20;
struct Arena {
    volatile uint32_t* base;
    uint32_t address, size;
    std::map<uint32_t, uint32_t> freeList;  // offset -> size
};
std::deque<Arena> g_arenas;  // a deque: buffers keep Arena pointers, which a growing vector would invalidate
uint64_t g_gpuBytes;

bool arenaAlloc(uint32_t size, uint32_t align, Arena*& out, uint32_t& offset) {
    size = (size + 63) & ~63u;
    for (int pass = 0; pass < 2; pass++) {
        for (Arena& a : g_arenas) {
            for (auto it = a.freeList.begin(); it != a.freeList.end(); ++it) {
                uint32_t start = (it->first + align - 1) & ~(align - 1), pad = start - it->first;
                if (it->second < pad + size) continue;
                uint32_t blockOff = it->first, blockSize = it->second;
                a.freeList.erase(it);
                if (pad) a.freeList[blockOff] = pad;
                if (blockSize > pad + size) a.freeList[start + size] = blockSize - pad - size;
                out = &a, offset = start;
                g_gpuBytes += size;
                return true;
            }
        }
        uint32_t bytes = std::max(kArenaBytes, (size + align + 0xFFFF) & ~0xFFFFu);
        volatile uint32_t* mem = xsdk_gpu_alloc(bytes);
        if (!mem) {
            XLOG("d3d9: out of GPU memory (%u bytes wanted, %llu in use)", size, (unsigned long long)g_gpuBytes);
            return false;
        }
        Arena a{mem, xsdk_gpu_address(mem), bytes, {}};
        a.freeList[0] = bytes;
        g_arenas.push_back(a);g_arenaReservedBytes+=bytes;
    }
    return false;
}
void arenaFree(Arena* a, uint32_t offset, uint32_t size) {
    size = (size + 63) & ~63u;
    g_gpuBytes -= size;
    auto next = a->freeList.lower_bound(offset);
    if (next != a->freeList.end() && offset + size == next->first) size += next->second, next = a->freeList.erase(next);
    if (next != a->freeList.begin()) {
        auto prev = std::prev(next);
        if (prev->first + prev->second == offset) {
            prev->second += size;
            return;
        }
    }
    a->freeList[offset] = size;
}
void writeWords(volatile uint32_t* dst, const void* src, uint32_t bytes) {
    const uint8_t* s = (const uint8_t*)src;
    uint32_t words = bytes / 4;
    for (uint32_t i = 0; i < words; i++) {
        uint32_t w;
        memcpy(&w, s + i * 4, 4);
        dst[i] = w;
    }
    if (bytes & 3) {
        uint32_t w = 0;
        memcpy(&w, s + words * 4, bytes & 3);
        dst[words] = w;
    }
}
}  // namespace

struct XenonBuffer {
    Arena* arena = nullptr;
    uint32_t offset = 0, size = 0;
    volatile uint32_t* cpu() const { return arena->base + offset / 4; }
    uint32_t gpu() const { return arena->address + offset; }
    std::vector<uint8_t> staging;
    uint32_t lockOff = 0, lockLen = 0;
    bool readOnly = false;
    bool retainStaging=false;
    uint32_t serial = 0;  // g_gpuEpochs.current when last bound for a draw
};
static XenonBuffer* newBuffer(uint32_t size, uint32_t align = 64) {
    XenonBuffer* b = new XenonBuffer();
    b->size = size;
    if (!arenaAlloc(size, align, b->arena, b->offset)) {
        delete b;
        return nullptr;
    }
    return b;
}
struct RetainedBufferPage {Arena* arena;uint32_t offset,size,epoch;};
static RetainedBufferPage g_renamePool[128]{};
static unsigned g_renameCount=0;
static bool renameBuffer(XenonBuffer* b){
    if(g_xLegacySync)return false;
    RetainedBufferPage old{b->arena,b->offset,b->size,b->serial};
    for(unsigned i=0;i<g_renameCount;i++){
        auto& page=g_renamePool[i];
        if(page.size!=b->size || resourcePending(page.epoch))continue;
        b->arena=page.arena;b->offset=page.offset;b->serial=0;page=old;++g_bufferRenames;return true;
    }
    uint32_t bytes=(b->size+63)&~63u;
    constexpr uint32_t limit=24u<<20;
    if(g_renameCount>=128 || bytes>limit || g_renameBytes>limit-bytes)return false;
    Arena* arena=nullptr;uint32_t offset=0;
    if(!arenaAlloc(b->size,64,arena,offset))return false;
    g_renamePool[g_renameCount++]=old;g_renameBytes+=bytes;
    b->arena=arena;b->offset=offset;b->serial=0;++g_bufferRenames;return true;
}
static void freeBuffer(XenonBuffer* b) {
    if (!b) return;
    if (resourcePending(b->serial)) gpuSync("buffer release");
    if (b->arena) arenaFree(b->arena, b->offset, b->size);
    delete b;
}
static HRESULT lockBuffer(XenonBuffer* b, UINT off, UINT size, void** data, DWORD flags) {
    if (!b) return E_FAIL;
    if(!(flags&(D3DLOCK_READONLY|D3DLOCK_NOOVERWRITE)) && resourcePending(b->serial)){
        if(!(flags&D3DLOCK_DISCARD) || !renameBuffer(b)){++g_renameFallbacks;gpuSync("buffer rewrite / rename fallback");}
    }
    if (!size || off + size > b->size) size = b->size - off;
    b->lockOff = off, b->lockLen = size, b->readOnly = (flags & D3DLOCK_READONLY) != 0;
    b->staging.resize(size);
    if (b->readOnly) {  // write-combined memory reads slowly; only the skinned meshes read back, once
        volatile const uint32_t* src = b->cpu() + off / 4;
        for (UINT i = 0; i < size / 4; i++) {
            uint32_t w = src[i];
            memcpy(&b->staging[i * 4], &w, 4);
        }
    }
    *data = b->staging.data();
    return S_OK;
}
static void unlockBuffer(XenonBuffer* b) {
    if (!b || b->readOnly) return;
    writeWords(b->cpu() + b->lockOff / 4, b->staging.data(), b->lockLen);
    xsdk_gpu_invalidate(b->gpu() + b->lockOff, b->lockLen);g_bufferUploads++;
    if (!b->retainStaging && b->lockLen > (1u << 16)) std::vector<uint8_t>().swap(b->staging);  // keep small dynamic stagings around
}

ULONG IUnknownLite::Release() {
    if (--refs) return refs;
    delete this;
    return 0;
}
HRESULT IDirect3DVertexBuffer9::Lock(UINT o, UINT s, void** d, DWORD f) { return lockBuffer(mem, o, s, d, f); }
HRESULT IDirect3DVertexBuffer9::Unlock() { unlockBuffer(mem); return S_OK; }
namespace {
void forgetVertexBinding(const IDirect3DVertexBuffer9* retiring);
void forgetIndexBinding(const IDirect3DIndexBuffer9* retiring);
void forgetTextureBinding(const IDirect3DTexture9* retiring);
}
IDirect3DVertexBuffer9::~IDirect3DVertexBuffer9() { forgetVertexBinding(this);freeBuffer(mem); }
HRESULT IDirect3DIndexBuffer9::Lock(UINT o, UINT s, void** d, DWORD f) { return lockBuffer(mem, o, s, d, f); }
HRESULT IDirect3DIndexBuffer9::Unlock() {
    // Indices are packed little-endian (PC) or built on the CPU (native); the packs' indices are swapped by
    // make_data360.py, so both are native here, which is what the GPU reads.
    unlockBuffer(mem);
    return S_OK;
}
IDirect3DIndexBuffer9::~IDirect3DIndexBuffer9() { forgetIndexBinding(this);freeBuffer(mem); }

// ---------------------------------------------------------------- textures
struct XenonTexture {
    XsdkTexture t{};
    Arena* arena = nullptr;
    uint32_t offset = 0;
    std::vector<uint8_t> staging;
    UINT lockLevel = 0, rowBytes = 0, rows = 0;
    uint32_t serial = 0;
};
static bool mapFormat(D3DFORMAT f, uint32_t& xf, uint32_t& blockBytes, bool& block) {
    block = false;
    switch (f) {
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A2R10G10B10: xf = XSDK_FORMAT_A8R8G8B8, blockBytes = 4; return true;
        case D3DFMT_L8: xf = XSDK_FORMAT_R8, blockBytes = 1; return true;
        case D3DFMT_A8L8: xf = XSDK_FORMAT_R8G8, blockBytes = 2; return true;
        case D3DFMT_R32F: xf = XSDK_FORMAT_R32F, blockBytes = 4; return true;
        case D3DFMT_DXT1: xf = XSDK_FORMAT_DXT1, blockBytes = 8, block = true; return true;
        case D3DFMT_DXT5: xf = XSDK_FORMAT_DXT5, blockBytes = 16, block = true; return true;
        default: return false;
    }
}
HRESULT IDirect3DTexture9::LockRect(UINT level, D3DLOCKED_RECT* r, const RECT*, DWORD) {
    uint32_t xf, bb;
    bool block;
    mapFormat(format, xf, bb, block);
    UINT w = std::max(1u, width >> level), h = std::max(1u, height >> level);
    tex->rowBytes = block ? std::max(1u, (w + 3) / 4) * bb : w * bb;
    tex->rows = block ? std::max(1u, (h + 3) / 4) : h;
    tex->lockLevel = level;
    tex->staging.assign((size_t)tex->rowBytes * tex->rows, 0);
    r->Pitch = (INT)tex->rowBytes, r->pBits = tex->staging.data();
    return S_OK;
}
HRESULT IDirect3DTexture9::UnlockRect(UINT level) {
    if (level < tex->t.levels) {
        if (resourcePending(tex->serial)) gpuSync("texture rewrite");
        if (format == D3DFMT_DXT1 || format == D3DFMT_DXT5)
            xenonDdsToNative(tex->staging.data(), tex->staging.size());
        xsdk_texture_upload(&tex->t, level, tex->staging.data(), tex->rowBytes);
        xsdk_gpu_invalidate(tex->t.address, tex->t.size_bytes);
    }
    std::vector<uint8_t>().swap(tex->staging);
    return S_OK;
}
HRESULT IDirect3DTexture9::GetSurfaceLevel(UINT level, IDirect3DSurface9** s) {
    IDirect3DSurface9* x = new IDirect3DSurface9();
    x->owner = this, x->level = level, x->width = std::max(1u, width >> level), x->height = std::max(1u, height >> level);
    x->format = format;
    AddRef();
    *s = x;
    return S_OK;
}
HRESULT IDirect3DTexture9::GetLevelDesc(UINT level, D3DSURFACE_DESC* d) {
    memset(d, 0, sizeof *d);
    d->Format = format, d->Width = std::max(1u, width >> level), d->Height = std::max(1u, height >> level), d->Usage = usage;
    return S_OK;
}
IDirect3DTexture9::~IDirect3DTexture9() {
    forgetTextureBinding(this);
    if (tex) {
        if (resourcePending(tex->serial)) gpuSync("texture release");
        if (tex->arena) arenaFree(tex->arena, tex->offset, tex->t.size_bytes);
        delete tex;
    }
}
HRESULT IDirect3DSurface9::GetDesc(D3DSURFACE_DESC* d) {
    memset(d, 0, sizeof *d);
    d->Format = format, d->Width = width, d->Height = height;
    return S_OK;
}
HRESULT IDirect3DSurface9::LockRect(D3DLOCKED_RECT* r, const RECT*, DWORD) {
    if (!cpu) return E_FAIL;
    r->Pitch = (INT)width * 4, r->pBits = cpu;
    return S_OK;
}
HRESULT IDirect3DSurface9::UnlockRect() { return S_OK; }
IDirect3DSurface9::~IDirect3DSurface9() {
    if (owner) owner->Release();
    free(cpu);
}

// ---------------------------------------------------------------- device state
namespace {
struct Stream {
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT offset = 0, stride = 0, freq = 1;
};
struct Sampler {
    DWORD addrU = D3DTADDRESS_WRAP, addrV = D3DTADDRESS_WRAP, mag = D3DTEXF_POINT, min = D3DTEXF_POINT, mip = D3DTEXF_NONE,
          aniso = 1;
    bool gpuValid=false;
    XsdkSamplerState gpu{};
};
struct State {
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    Stream streams[4];
    IDirect3DIndexBuffer9* ib = nullptr;
    IDirect3DTexture9* tex[16] = {};
    Sampler samp[16];
    float vsc[256 * 4] = {}, psc[256 * 4] = {};
    int vsDirtyLo = 256, vsDirtyHi = -1, psDirtyLo = 256, psDirtyHi = -1;
    DWORD zenable = 1, zwrite = 1, blend = 0, src = D3DBLEND_ONE, dst = D3DBLEND_ZERO, cull = D3DCULL_CCW;
    IDirect3DSurface9* rt = nullptr;  // current colour target (a texture level or the back buffer)
    IDirect3DSurface9* depth = nullptr;
    D3DVIEWPORT9 vp{0, 0, 1280, 720, 0, 1};
    bool targetSet = false;
} S;
void forgetVertexBinding(const IDirect3DVertexBuffer9* retiring){for(auto& stream:S.streams)fnx::forgetBorrowedBinding(stream.vb,retiring);}
void forgetIndexBinding(const IDirect3DIndexBuffer9* retiring){fnx::forgetBorrowedBinding(S.ib,retiring);}
void forgetTextureBinding(const IDirect3DTexture9* retiring){for(auto& binding:S.tex)fnx::forgetBorrowedBinding(binding,retiring);}
IDirect3DSurface9* g_backbuffer;
IDirect3DSurface9* g_autoDepth;
XenonBuffer* g_upRing;  // DrawPrimitiveUP vertices, rewound each frame
uint32_t g_upUsed;
XenonShader* g_clearVS;
XenonShader* g_clearPS;
IDirect3DVertexDeclaration9* g_clearDecl;
bool g_opened;
bool g_presentOpen;  // false without a display controller (Xenia): frames are drawn but not shown
XsdkTexture* g_captureScene;

uint32_t blendFactor(DWORD b) {
    switch (b) {
        case D3DBLEND_ZERO: return XSDK_BLEND_ZERO;
        case D3DBLEND_ONE: return XSDK_BLEND_ONE;
        case D3DBLEND_SRCCOLOR: return XSDK_BLEND_SRC_COLOR;
        case D3DBLEND_INVSRCCOLOR: return XSDK_BLEND_ONE_MINUS_SRC_COLOR;
        case D3DBLEND_SRCALPHA: return XSDK_BLEND_SRC_ALPHA;
        case D3DBLEND_INVSRCALPHA: return XSDK_BLEND_ONE_MINUS_SRC_ALPHA;
        case D3DBLEND_DESTALPHA: return XSDK_BLEND_DST_ALPHA;
        case D3DBLEND_INVDESTALPHA: return XSDK_BLEND_ONE_MINUS_DST_ALPHA;
        case D3DBLEND_DESTCOLOR: return XSDK_BLEND_DST_COLOR;
        case D3DBLEND_INVDESTCOLOR: return XSDK_BLEND_ONE_MINUS_DST_COLOR;
    }
    return XSDK_BLEND_ONE;
}

// Points eDRAM at the current target. Called lazily before the first draw after a target change.
void bindTarget() {
    if (S.targetSet) return;
    g_xStage = "set target";
    UINT w = S.rt ? S.rt->width : 1280, h = S.rt ? S.rt->height : 720;
    // Colour from tile 0; one shared depth after a full 720p colour target, so smaller passes (bloom) leave the
    // scene's depth alone and the effects drawn after the post pass still test against the world.
    static const uint32_t depthTile = xsdk_gpu_target_tiles(1280, 720);
    xsdk_gpu_set_target_at(w, h, 0, depthTile);
    invalidateSubmission();
    S.targetSet = true;
    xtrace("target", 0, 0, w, h, S.rt ? (uint32_t)S.rt->format : 0);
    S.vsDirtyLo = 0, S.vsDirtyHi = 255, S.psDirtyLo = 0, S.psDirtyHi = 255;  // resolves change the shader state
}
// Resolves eDRAM into the current texture target (leaving it for another target or for sampling).
void resolveTarget() {
    if (!S.targetSet) return;
    if (S.rt && S.rt->owner && S.rt->owner->tex) {
        g_xStage = "resolve texture";
        // Resolve destinations are GPU users even when no later shader samples them.
        S.rt->owner->tex->serial=g_gpuEpochs.current;
        xsdk_gpu_resolve_texture(&S.rt->owner->tex->t, 0xFF000000);
        g_xResolves++;
        xtrace("resolve", 0, 0, S.rt->width, S.rt->height, (uint32_t)S.rt->format);
        if (g_xGpuCapture && g_xFrames == 12 && S.rt->width == 1280 && S.rt->height == 720) {
            gpuSync("scene diagnostic readback");
            XsdkTexture& texture = S.rt->owner->tex->t;
            g_captureScene = &texture;
            captureTiled(g_xSceneCheck ? "game:\\scenecheck_scene.ppm" : "game:\\scene_resolve.ppm",
                         texture.texels, texture.width, texture.height, texture.pitch, false);
        }
    }
    S.targetSet = false;
}

void applyStates() {
    static DWORD previous[6]{};
    static D3DVIEWPORT9 previousVP{};
    const DWORD values[]={S.zenable,S.zwrite,S.blend,S.src,S.dst,S.cull};
    if(g_stateValid && !memcmp(values,previous,sizeof values) && !memcmp(&S.vp,&previousVP,sizeof previousVP))return;
    memcpy(previous,values,sizeof values);previousVP=S.vp;g_stateValid=true;g_stateBinds++;
    XsdkDepthStencil ds{};
    ds.depth_test = S.zenable != 0, ds.depth_write = S.zenable && S.zwrite, ds.depth_compare = XSDK_COMPARE_LESS_EQUAL;
    XsdkDepthStencilState dss;
    xsdk_gpu_depth_stencil_state(&dss, &ds);
    xsdk_gpu_set_depth_stencil(&dss);
    XsdkBlend b{};
    if (S.blend) b = {blendFactor(S.src), blendFactor(S.dst), XSDK_BLEND_OP_ADD, blendFactor(S.src), blendFactor(S.dst), XSDK_BLEND_OP_ADD, XSDK_WRITE_ALL};
    else b = {XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD, XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD, XSDK_WRITE_ALL};
    XsdkBlendState bs;
    xsdk_gpu_blend_state(&bs, &b);
    xsdk_gpu_set_blend(&bs);
    // D3D9 culls counter-clockwise faces by default (D3DCULL_CCW) in its y-up clip space; xsdk's front_clockwise
    // uses the same convention as D3D's viewport, so CCW culling is "cull back, front clockwise".
    XsdkRaster r{};
    r.cull = S.cull == D3DCULL_NONE ? XSDK_CULL_NONE : XSDK_CULL_BACK;
    r.front_clockwise = S.cull != D3DCULL_CW;
    XsdkRasterState rs;
    xsdk_gpu_raster_state(&rs, &r);
    xsdk_gpu_set_raster(&rs);
    xsdk_gpu_set_viewport((float)S.vp.X, (float)S.vp.Y, (float)S.vp.Width, (float)S.vp.Height, S.vp.MinZ, S.vp.MaxZ);
}

void applyConstants(XenonShader* vertex,XenonShader* pixel) {
    // Never first restore engine values in registers this shader immediately
    // overwrites with private literals. Keep the engine shadow untouched.
    if(S.vsDirtyHi>=S.vsDirtyLo)g_vertexConstants.upload(S.vsDirtyLo,S.vsDirtyHi-S.vsDirtyLo+1,&S.vsc[S.vsDirtyLo*4],vertex->literalMask,
        [](uint32_t first,uint32_t count,const float* values){xsdk_gpu_set_vertex_constants(first,values,count);g_uniformGroups++;});
    if(S.psDirtyHi>=S.psDirtyLo)g_pixelConstants.upload(S.psDirtyLo,S.psDirtyHi-S.psDirtyLo+1,&S.psc[S.psDirtyLo*4],pixel->literalMask,
        [](uint32_t first,uint32_t count,const float* values){xsdk_gpu_set_pixel_constants(first,values,count);g_uniformGroups++;});
    S.vsDirtyLo=S.psDirtyLo=256;S.vsDirtyHi=S.psDirtyHi=-1;
}

void applyLiterals(XenonShader* sh, bool vertex) {
    const XenonShaderSource* src=sh->src;
    for(int i=0;i<src->literalCount;i++) {
        const XenonLiteral& l=src->literals[i];if(l.reg>=256)continue;
        if(vertex) {
            g_vertexConstants.upload(l.reg,1,l.v,nullptr,[](uint32_t first,uint32_t count,const float* values){xsdk_gpu_set_vertex_constants(first,values,count);g_literalGroups++;});

        } else {
            g_pixelConstants.upload(l.reg,1,l.v,nullptr,[](uint32_t first,uint32_t count,const float* values){xsdk_gpu_set_pixel_constants(first,values,count);g_literalGroups++;});

        }
    }
}

void applyTextures(XenonShader* ps) {
    if (!ps) return;
    // A shader may sample a disabled layer before selecting its final colour.
    // Null D3D bindings must not leave a previous pass's fetch descriptor active.
    static XsdkTexture empty{};
    static bool emptyReady = false;
    if (!emptyReady) {
        static const uint32_t black[32 * 32] = {};
        if (xsdk_texture_create(&empty, XSDK_FORMAT_A8R8G8B8, 32, 32, 1, true) < 0) {
            XLOG("d3d9: cannot allocate null sampler texture");
            std::abort();
        }
        xsdk_texture_upload(&empty, 0, black, 32 * 4);
        xsdk_gpu_invalidate(empty.address, empty.size_bytes);
        emptyReady = true;
    }
    for (size_t i = 0; i < ps->samplers.size(); i++) {
        int stage = ps->samplers[i].stage;
        IDirect3DTexture9* t = stage >= 0 && stage < 16 ? S.tex[stage] : nullptr;
        Sampler& sm = S.samp[stage];
        if(!sm.gpuValid) {
            auto addr=[](DWORD a){return a==D3DTADDRESS_CLAMP?XSDK_ADDRESS_CLAMP:a==D3DTADDRESS_MIRROR?XSDK_ADDRESS_MIRROR:XSDK_ADDRESS_WRAP;};
            auto filt=[](DWORD f){return f==D3DTEXF_POINT || f==D3DTEXF_NONE?XSDK_FILTER_POINT:XSDK_FILTER_LINEAR;};
            XsdkSampler sampler{};
            sampler.mag_filter=filt(sm.mag);sampler.min_filter=filt(sm.min);sampler.mip_filter=filt(sm.mip);
            sampler.address_u=addr(sm.addrU);sampler.address_v=addr(sm.addrV);
            sampler.max_anisotropy=sm.min==D3DTEXF_ANISOTROPIC?std::min<DWORD>(sm.aniso,4):0;
            xsdk_texture_sampler_state(&sm.gpu,&sampler);sm.gpuValid=true;g_samplerBuilds++;
        }
        const XsdkSamplerState& ss=sm.gpu;
        const XsdkTexture* texture=t && t->tex ? &t->tex->t : &empty;
        const uint32_t slot=ps->samplers[i].fetch;
        uint32_t words[6];
        for(int w=0;w<6;w++)words[w]=texture->fetch[w]|ss.fetch[w];
        if(!g_textureFetchValid[slot] || memcmp(words,g_textureFetchWords[slot],sizeof words)) {
            xsdk_gpu_set_texture(slot,texture,&ss);g_textureBinds++;
            memcpy(g_textureFetchWords[slot],words,sizeof words);g_textureFetchValid[slot]=true;
        }
        if (t && t->tex) t->tex->serial = g_gpuEpochs.current;
    }
}

// The vertex layout for the current declaration and streams; per-instance streams have a stride of 0.
std::vector<XsdkVertexElement> currentLayout(uint32_t strides[4]) {
    std::vector<XsdkVertexElement> out;
    for (int s = 0; s < 4; s++)strides[s]=0;
    if (!S.decl) return out;
    for (UINT i = 0; i < S.decl->count; i++) {
        const D3DVERTEXELEMENT9& e = S.decl->el[i];
        if(e.Stream>=4)continue;
        strides[e.Stream]=(S.streams[e.Stream].freq&D3DSTREAMSOURCE_INSTANCEDATA)?0:S.streams[e.Stream].stride;
        XsdkVertexElement x{};
        x.stream = e.Stream, x.offset_bytes = e.Offset;
        switch (e.Usage) {
            case D3DDECLUSAGE_POSITION: x.usage = XSDK_USAGE_POSITION, x.usage_index = 0; break;
            case D3DDECLUSAGE_COLOR: x.usage = XSDK_USAGE_COLOR, x.usage_index = e.UsageIndex; break;
            case D3DDECLUSAGE_NORMAL: x.usage = XSDK_USAGE_TEXCOORD, x.usage_index = 8; break;  // GLSL location 10
            default: x.usage = XSDK_USAGE_TEXCOORD, x.usage_index = e.UsageIndex; break;
        }
        switch (e.Type) {
            case D3DDECLTYPE_FLOAT1: x.format = XSDK_VERTEX_FLOAT1; break;
            case D3DDECLTYPE_FLOAT2: x.format = XSDK_VERTEX_FLOAT2; break;
            case D3DDECLTYPE_FLOAT3: x.format = XSDK_VERTEX_FLOAT3; break;
            case D3DDECLTYPE_FLOAT4: x.format = XSDK_VERTEX_FLOAT4; break;
            case D3DDECLTYPE_D3DCOLOR: case D3DDECLTYPE_UBYTE4N: x.format = XSDK_VERTEX_UBYTE4N; break;
            case D3DDECLTYPE_UBYTE4: x.format = XSDK_VERTEX_UBYTE4; break;
            case D3DDECLTYPE_SHORT2: x.format = XSDK_VERTEX_SHORT2; break;
            case D3DDECLTYPE_SHORT4: x.format = XSDK_VERTEX_SHORT4; break;
            case D3DDECLTYPE_SHORT2N: x.format = XSDK_VERTEX_SHORT2N; break;
            case D3DDECLTYPE_SHORT4N: x.format = XSDK_VERTEX_SHORT4N; break;
            default: x.format = XSDK_VERTEX_FLOAT4; break;
        }
        out.push_back(x);
    }
    return out;
}

// Sets everything for a draw; false when the draw can't happen (missing shader).
bool prepareDraw(bool indexed=false) {
    g_xStage = "prepare draw";
    if (!S.vs || !S.ps || !S.vs->sh || !S.ps->sh) return false;
    bindTarget();
    // Engine360: games bind exactly the shaders they created (the Fortnite360 build swapped in specialised variants here).
    XenonShader* pixel=S.ps->sh;
    XenonShader* vertex=S.vs->sh;
    // Immutable declarations and stream strides define the patched vertex shader.
    // Most world draws change only buffer addresses, so avoid rebuilding vector
    // keys, allocating and searching the shader layout map on that hot path.
    // PROJECT eight-entry hot layout cache: mapped/unmapped world buckets must
    // not allocate/search a vector key on every alternating material draw.
    struct FastLayout {IDirect3DVertexDeclaration9* decl=nullptr;uint32_t identity=0;XenonShader* shader=nullptr;uint32_t strides[4]{};bool used[4]{};const XsdkShader* vs=nullptr;};
    static FastLayout layouts[8]{};
    static unsigned nextLayout=0;
    uint32_t strides[4]{};
    if(S.decl)for(UINT i=0;i<S.decl->count;i++) {
        uint32_t stream=S.decl->el[i].Stream;
        if(stream<4)strides[stream]=(S.streams[stream].freq&D3DSTREAMSOURCE_INSTANCEDATA)?0:S.streams[stream].stride;
    }
    FastLayout* cached=nullptr;
    uint32_t identity=S.decl?S.decl->identity:0;
    for(auto& entry:layouts)if(entry.decl==S.decl && entry.identity==identity && entry.shader==vertex && !memcmp(entry.strides,strides,sizeof strides)){cached=&entry;break;}
    if(!cached) {
        cached=&layouts[nextLayout++%8];
        std::vector<XsdkVertexElement> layout=currentLayout(strides);
        cached->vs=xenonVertexShaderFor(vertex,layout.data(),uint32_t(layout.size()),strides);
        cached->decl=S.decl;cached->identity=identity;cached->shader=vertex;memcpy(cached->strides,strides,sizeof strides);
        memset(cached->used,0,sizeof cached->used);
        for(const XsdkVertexElement& element:layout)if(element.stream<4)cached->used[element.stream]=true;
        g_layoutMisses++;
    } else g_layoutHits++;
    const XsdkShader* vs=cached->vs;
    if(!vs)return false;
    g_xStage = "set shaders";
    if(g_boundVertex!=vs || g_boundPixel!=&pixel->base) {
        xsdk_gpu_set_shaders(vs,&pixel->base);g_boundVertex=vs;g_boundPixel=&pixel->base;g_shaderBinds++;
    }
    g_xStage = "states";
    applyStates();
    bool vertexChanged=g_vertexLiteralOwner.transition(vertex->literalMask,S.vsDirtyLo,S.vsDirtyHi);
    bool pixelChanged=g_pixelLiteralOwner.transition(pixel->literalMask,S.psDirtyLo,S.psDirtyHi);
    applyConstants(vertex,pixel);
    if(vertexChanged)applyLiterals(vertex,true);
    if(pixelChanged)applyLiterals(pixel,false);
    g_xStage = "textures";
    applyTextures(pixel);
    g_xStage = "vertices";
    for (int s = 0; s < 4; s++) {
        const Stream& st = S.streams[s];
        if (cached->used[s] && st.vb && st.vb->mem) {
            // Each instance fetch is bound to its exact row in DrawIndexedPrimitive.
            // Rebinding the full stream here would defeat that descriptor cache.
            if(!(st.freq&D3DSTREAMSOURCE_INSTANCEDATA))
                setVertices(s, st.vb->mem->gpu() + st.offset, st.vb->mem->size - st.offset);
            st.vb->mem->serial = g_gpuEpochs.current;
        }
    }
    fnx::markIndexUse(indexed,S.ib,g_gpuEpochs.current);
    return true;
}

uint32_t primType(D3DPRIMITIVETYPE t) {
    switch (t) {
        case D3DPT_POINTLIST: return XSDK_PRIMITIVE_POINT_LIST;
        case D3DPT_LINELIST: return XSDK_PRIMITIVE_LINE_LIST;
        case D3DPT_LINESTRIP: return XSDK_PRIMITIVE_LINE_STRIP;
        case D3DPT_TRIANGLESTRIP: return XSDK_PRIMITIVE_TRIANGLE_STRIP;
        case D3DPT_TRIANGLEFAN: return XSDK_PRIMITIVE_TRIANGLE_FAN;
        default: return XSDK_PRIMITIVE_TRIANGLE_LIST;
    }
}
uint32_t vertexCount(D3DPRIMITIVETYPE t, UINT prims) {
    switch (t) {
        case D3DPT_POINTLIST: return prims;
        case D3DPT_LINELIST: return prims * 2;
        case D3DPT_LINESTRIP: return prims + 1;
        case D3DPT_TRIANGLESTRIP: case D3DPT_TRIANGLEFAN: return prims + 2;
        default: return prims * 3;
    }
}

void drawIndexedChunks(uint32_t prim, uint32_t indexAddr, uint32_t count, bool is32) {
    const uint32_t kMax = prim == XSDK_PRIMITIVE_TRIANGLE_LIST ? 65535 - 65535 % 3 : 65535;
    for (uint32_t done = 0; done < count;) {
        uint32_t n = std::min(kMax, count - done);
        g_xStage = "draw indexed";
        xsdk_gpu_draw_indexed(prim, indexAddr + done * (is32 ? 4 : 2), n, is32);
        g_xDraws++;
        xtrace("indexed", S.vs && S.vs->sh ? S.vs->sh->src->name : 0, S.ps && S.ps->sh ? S.ps->sh->src->name : 0, prim, n, indexAddr);
        done += n;
    }
}
}  // namespace

// ---------------------------------------------------------------- device
HRESULT IDirect3DDevice9::CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL, IDirect3DTexture9** out, HANDLE*) {
    uint32_t xf, bb;
    bool block;
    if (!mapFormat(fmt, xf, bb, block)) {
        XLOG("d3d9: unsupported texture format %u", (unsigned)fmt);
        return E_INVALIDARG;
    }
    if (usage & D3DUSAGE_RENDERTARGET) {  // resolves need 32-bit RGBA and sides over 16 texels
        xf = XSDK_FORMAT_A8R8G8B8, w = std::max(w, 32u), h = std::max(h, 32u), levels = 1;
    }
    UINT maxLevels = 1;
    while ((std::max(w, h) >> maxLevels) > 0) maxLevels++;
    if (!levels || levels > maxLevels) levels = maxLevels;
    IDirect3DTexture9* t = new IDirect3DTexture9();
    t->tex = new XenonTexture();
    t->width = w, t->height = h, t->levels = levels, t->format = (usage & D3DUSAGE_RENDERTARGET) ? D3DFMT_A8R8G8B8 : fmt, t->usage = usage;
    if (xsdk_texture_init(&t->tex->t, xf, w, h, levels, true) < 0 ||
        !arenaAlloc(t->tex->t.size_bytes, 4096, t->tex->arena, t->tex->offset)) {
        delete t;
        return E_OUTOFMEMORY;
    }
    xsdk_texture_attach(&t->tex->t, t->tex->arena->base + t->tex->offset / 4);
    if (fmt == D3DFMT_A8L8 && !(usage & D3DUSAGE_RENDERTARGET)) {
        // D3D A8L8 returns (L,L,L,A). Native R8G8 defaults to (R,G,0,1):
        // without this mapping every .ra normal-map read has Y=1, not its data.
        const uint32_t channels[4] = {0,0,0,1};
        xsdk_texture_swizzle(&t->tex->t, channels);
    }
    *out = t;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateVertexBuffer(UINT len, DWORD usage, DWORD, D3DPOOL, IDirect3DVertexBuffer9** out, HANDLE*) {
    IDirect3DVertexBuffer9* b = new IDirect3DVertexBuffer9();
    b->length = len, b->mem = newBuffer(len);
    if (!b->mem) { delete b; return E_OUTOFMEMORY; }
    b->mem->retainStaging=(usage&D3DUSAGE_DYNAMIC)!=0;
    *out = b;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateIndexBuffer(UINT len, DWORD, D3DFORMAT fmt, D3DPOOL, IDirect3DIndexBuffer9** out, HANDLE*) {
    IDirect3DIndexBuffer9* b = new IDirect3DIndexBuffer9();
    b->length = len, b->is32 = fmt == D3DFMT_INDEX32, b->mem = newBuffer(len);
    if (!b->mem) { delete b; return E_OUTOFMEMORY; }
    *out = b;
    return S_OK;
}
static uint32_t g_declarationIdentity=0; // cache identity survives allocator address reuse
HRESULT IDirect3DDevice9::CreateVertexDeclaration(const D3DVERTEXELEMENT9* el, IDirect3DVertexDeclaration9** out) {
    IDirect3DVertexDeclaration9* d = new IDirect3DVertexDeclaration9();
    d->identity=++g_declarationIdentity;
    while (el[d->count].Stream != 0xFF && d->count < 16) d->el[d->count] = el[d->count], d->count++;
    *out = d;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateVertexShader(const DWORD* code, IDirect3DVertexShader9** out) {
    IDirect3DVertexShader9* s = new IDirect3DVertexShader9();
    s->sh = *(XenonShader* const*)code;
    *out = s;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreatePixelShader(const DWORD* code, IDirect3DPixelShader9** out) {
    IDirect3DPixelShader9* s = new IDirect3DPixelShader9();
    s->sh = *(XenonShader* const*)code;
    *out = s;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateDepthStencilSurface(UINT w, UINT h, D3DFORMAT fmt, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9** out, HANDLE*) {
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->width = w, s->height = h, s->format = fmt, s->depth = true;
    *out = s;
    return S_OK;
}
HRESULT IDirect3DDevice9::CreateOffscreenPlainSurface(UINT w, UINT h, D3DFORMAT fmt, D3DPOOL, IDirect3DSurface9** out, HANDLE*) {
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->width = w, s->height = h, s->format = fmt, s->cpu = calloc((size_t)w * h, 4);
    *out = s;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetRenderTarget(DWORD index, IDirect3DSurface9* s) {
    if (index != 0 || s == S.rt) return S_OK;
    g_xTargets++;
    resolveTarget();
    if (s) s->AddRef();
    if (S.rt) S.rt->Release();
    S.rt = s;
    S.vp = {0, 0, s ? s->width : 1280, s ? s->height : 720, 0, 1};
    return S_OK;
}
HRESULT IDirect3DDevice9::GetRenderTarget(DWORD, IDirect3DSurface9** s) {
    *s = S.rt ? S.rt : g_backbuffer;
    (*s)->AddRef();
    return S_OK;
}
HRESULT IDirect3DDevice9::SetDepthStencilSurface(IDirect3DSurface9* s) {
    S.depth = s;
    return S_OK;
}
HRESULT IDirect3DDevice9::GetDepthStencilSurface(IDirect3DSurface9** s) {
    *s = S.depth ? S.depth : g_autoDepth;
    (*s)->AddRef();
    return S_OK;
}
HRESULT IDirect3DDevice9::GetBackBuffer(UINT, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9** s) {
    *s = g_backbuffer;
    g_backbuffer->AddRef();
    return S_OK;
}
HRESULT IDirect3DDevice9::GetRenderTargetData(IDirect3DSurface9*, IDirect3DSurface9*) { return E_FAIL; }  // no screenshots
HRESULT IDirect3DDevice9::SetViewport(const D3DVIEWPORT9* vp) {
    S.vp = *vp;
    return S_OK;
}
HRESULT IDirect3DDevice9::Clear(DWORD, const void*, DWORD flags, D3DCOLOR color, float z, DWORD) {
    // A full-screen triangle at depth z with the colour, depth test off, writing what was asked.
    bindTarget();
    if (!g_clearVS || !g_clearPS) return S_OK;
    float c[4] = {((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f, (color & 255) / 255.0f, (color >> 24) / 255.0f};
    float zc[4] = {z, 0, 0, 0};
    static XenonBuffer* tri = nullptr;  // a triangle covering the screen, positions in clip space
    if (!tri) {
        static const float v[12] = {-1, -1, 0, 1, 3, -1, 0, 1, -1, 3, 0, 1};
        tri = newBuffer(sizeof v);
        if (!tri) return S_OK;
        writeWords(tri->cpu(), v, sizeof v);
        xsdk_gpu_invalidate(tri->gpu(), sizeof v);
    }
    uint32_t strides[4] = {16, 0, 0, 0};
    XsdkVertexElement pos{XSDK_USAGE_POSITION, 0, XSDK_VERTEX_FLOAT4, 0, 0};
    const XsdkShader* vs = xenonVertexShaderFor(g_clearVS, &pos, 1, strides);
    if (!vs) return S_OK;
    setVertices(0, tri->gpu(), tri->size);
    invalidateSubmission();
    xsdk_gpu_set_shaders(vs, &g_clearPS->base);
    XsdkDepthStencil ds{};
    ds.depth_test = (flags & D3DCLEAR_ZBUFFER) != 0, ds.depth_write = ds.depth_test, ds.depth_compare = XSDK_COMPARE_ALWAYS;
    XsdkDepthStencilState dss;
    xsdk_gpu_depth_stencil_state(&dss, &ds);
    xsdk_gpu_set_depth_stencil(&dss);
    XsdkBlend b{XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD, XSDK_BLEND_ONE, XSDK_BLEND_ZERO, XSDK_BLEND_OP_ADD,
                (flags & D3DCLEAR_TARGET) ? (uint32_t)XSDK_WRITE_ALL : 0u};
    XsdkBlendState bs;
    xsdk_gpu_blend_state(&bs, &b);
    xsdk_gpu_set_blend(&bs);
    XsdkRaster r{};
    XsdkRasterState rs;
    xsdk_gpu_raster_state(&rs, &r);
    xsdk_gpu_set_raster(&rs);
    UINT w = S.rt ? S.rt->width : 1280, h = S.rt ? S.rt->height : 720;
    xsdk_gpu_set_viewport(0, 0, (float)w, (float)h, 0, 1);
    xsdk_gpu_set_vertex_constants(0, zc, 1);
    xsdk_gpu_set_pixel_constants(0, c, 1);
    applyLiterals(g_clearVS, true);
    applyLiterals(g_clearPS, false);
    g_xStage = "clear draw";
    xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, 3);
    g_xClears++;
    xtrace("clear", 0, 0, flags, w, h);
    invalidateSubmission();
    S.vsDirtyLo = 0, S.vsDirtyHi = 255, S.psDirtyLo = 0, S.psDirtyHi = 255;
    return S_OK;
}
HRESULT IDirect3DDevice9::BeginScene() { return S_OK; }
HRESULT IDirect3DDevice9::EndScene() { return S_OK; }
// Live21 (Made by Claude): GPU time per render pass on one frame in 150, so the next optimization works from console
// numbers. Waits for each pass in order; a pass already done on arrival reads 0, because the CPU never saw it finish.
static struct {uint32_t fence[8];const char* name[8];int count=0;bool on=false;} g_gpuMarks;
void xboxGpuMark(const char* pass){
    if(g_gpuMarks.on&&g_gpuMarks.count<8){g_gpuMarks.name[g_gpuMarks.count]=pass;g_gpuMarks.fence[g_gpuMarks.count++]=xsdk_gpu_fence();}
}
void xboxSnapshotScene(IDirect3DTexture9* dst) {
    if (!dst || !dst->tex || !S.targetSet) return;
    g_xStage = "snapshot scene";
    dst->tex->serial = g_gpuEpochs.current;
    xsdk_gpu_set_resolve_clears(false, false);
    xsdk_gpu_resolve_texture(&dst->tex->t, 0xFF000000);
    xsdk_gpu_set_resolve_clears(true, false);
    g_xResolves++;
    S.targetSet = false;
    bindTarget();
}
static void reportGpuMarks(){
    if(!g_gpuMarks.on||g_gpuMarks.count<2)return;
    char line[160];int used=0;uint64_t previous=0,deadline=timestampNs()+200000000ull;
    for(int i=0;i<g_gpuMarks.count;i++){
        while(!xsdk_gpu_fence_done(g_gpuMarks.fence[i])&&timestampNs()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        uint64_t done=timestampNs();
        if(i)used+=snprintf(line+used,sizeof line-used," %s=%.1f",g_gpuMarks.name[i],(done-previous)/1e6);
        previous=done;
    }
    XLOG("gpu passes ms:%s",line);
}
HRESULT IDirect3DDevice9::Present(const RECT*, const RECT*, HWND, const void*) {
    uint64_t presentStarted=timestampNs();
    reportGpuMarks();
    // The back buffer's eDRAM goes to the next front buffer.
    if (S.rt && S.rt != g_backbuffer) resolveTarget();
    if (g_xGpuCapture && g_xFrames == 12 && g_presentOpen && g_captureScene && S.targetSet) {
        // Preserve eDRAM so the normal presentation resolve still shows this
        // frame. Reuse the scene image only after its final sampling is done.
        xsdk_gpu_set_resolve_clears(false, false);
        xsdk_gpu_resolve_texture(g_captureScene, 0xFF000000);
        S.targetSet = false;
        gpuSync("post diagnostic readback");
        captureTiled(g_xSceneCheck ? "game:\\scenecheck_post.ppm" : "game:\\post_resolve.ppm",
                     g_captureScene->texels, 1280, 720, g_captureScene->pitch, false);
        xsdk_gpu_set_resolve_clears(true, false);
    }
    if (g_xGpuCapture && g_xFrames == 12 && !g_captureScene) {
        // Engine360: games that draw straight to the back buffer have no resolved scene texture; resolve the back
        // buffer once into a capture texture (eDRAM kept, so the normal present still shows this frame).
        static XsdkTexture frame{};
        if (xsdk_texture_create(&frame, XSDK_FORMAT_A8R8G8B8, 1280, 720, 1, true) >= 0) {
            bindTarget();
            xsdk_gpu_set_resolve_clears(false, false);
            xsdk_gpu_resolve_texture(&frame, 0xFF000000);
            S.targetSet = false;
            gpuSync("engine360 frame capture");
            captureTiled("game:\\e360_frame.ppm", frame.texels, 1280, 720, frame.pitch, false);
            xsdk_gpu_set_resolve_clears(true, false);
        }
    }
    uint32_t address = 0;
    g_xStage = "present begin";
    uint64_t acquireStarted=timestampNs();
    NTSTATUS pb = g_presentOpen ? xsdk_present_begin(&address, 1000) : 0;
    uint64_t acquireNs=timestampNs()-acquireStarted,queueNs=0;
    if (!g_presentOpen) {  // no display: finish the frame's GPU work so the next one starts clean
        bindTarget();
        if (g_xGpuCapture && g_xFrames == 12 && g_captureScene) {
            // Reuse the already-captured scene texture after all its sampling.
            // This gives emulator diagnostics without another full-size target.
            xsdk_gpu_resolve_texture(g_captureScene, 0xFF000000);
            gpuSync("emulator final diagnostic readback");
            captureTiled(g_xSceneCheck ? "game:\\scenecheck_final.ppm" : "game:\\screen_final.ppm",
                         g_captureScene->texels, 1280, 720, g_captureScene->pitch, false);
        }
        S.targetSet = false;
        // The same bounded frame-fence queue protects no-display emulator runs.
    } else if (pb >= 0) {
        bindTarget();
        g_xStage = "present resolve";
        if(g_fallbackResolve){
            // The SDK allocated the scanout buffers at the returned kernel dimensions, not at 720p.
            // Resolve into a full-size scratch first; never let the GPU overrun the smaller scanout buffer.
            xsdk_gpu_resolve(xsdk_gpu_address(g_fallbackResolve),1280,720,0xFF000000);
            gpuSync("fallback display resample");
            if(!g_presentationScale.copy(xsdk_present_pixels(address),xsdk_gpu_resolve_bytes(g_presentWidth,g_presentHeight)/4,
                                       g_fallbackResolve,xsdk_gpu_resolve_bytes(1280,720)/4,xsdk_tiled_2d))return E_FAIL;
            __asm__ volatile("sync" ::: "memory");
        }else xsdk_gpu_resolve(address, 1280, 720, 0xFF000000);
        S.targetSet = false;
        g_xStage = "present end";
        uint64_t queueStarted=timestampNs();
        xsdk_present_end();queueNs=timestampNs()-queueStarted;
    } else if (g_xFrames < 5) XLOG("d3d9: present_begin failed 0x%08X", (unsigned)pb);
    xtrace("present", 0, 0, g_xFrames, 0, 0);
    g_xStage = "frame sync";
    uint64_t endStarted=timestampNs();
    finishGpuFrame();
    uint64_t endSyncNs=timestampNs()-endStarted;
    if(g_xGpuCapture && g_xFrames==12 && g_presentOpen && pb>=0){
        gpuSync("final display diagnostic readback");
        captureTiled(g_xSceneCheck ? "game:\\scenecheck_final.ppm" : "game:\\screen_final.ppm",
                     xsdk_present_pixels(address), 1280, 720, 1280, true);
    }
    recordFrameTiming(presentStarted,endSyncNs,acquireNs,queueNs);
    g_frameSyncNs=0;
    g_xFrames++;
    g_gpuMarks.on=g_xFrames%150==0;g_gpuMarks.count=0;
    if (g_xFrames <= 3) XLOG("d3d9: frame %u presented (%u draws so far)", g_xFrames, g_xDraws);
    g_xStage = "game frame";
    g_upUsed = 0;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetRenderState(D3DRENDERSTATETYPE st, DWORD v) {
    switch (st) {
        case D3DRS_ZENABLE: S.zenable = v; break;
        case D3DRS_ZWRITEENABLE: S.zwrite = v; break;
        case D3DRS_ALPHABLENDENABLE: S.blend = v; break;
        case D3DRS_SRCBLEND: S.src = v; break;
        case D3DRS_DESTBLEND: S.dst = v; break;
        case D3DRS_CULLMODE: S.cull = v; break;
        default: break;  // fill mode (wireframe is a PC debug key)
    }
    return S_OK;
}
HRESULT IDirect3DDevice9::SetSamplerState(DWORD i, D3DSAMPLERSTATETYPE t, DWORD v) {
    if (i >= 16) return S_OK;
    Sampler& s=S.samp[i];DWORD* value=nullptr;
    switch(t) {
        case D3DSAMP_ADDRESSU:value=&s.addrU;break;
        case D3DSAMP_ADDRESSV:value=&s.addrV;break;
        case D3DSAMP_MAGFILTER:value=&s.mag;break;
        case D3DSAMP_MINFILTER:value=&s.min;break;
        case D3DSAMP_MIPFILTER:value=&s.mip;break;
        case D3DSAMP_MAXANISOTROPY:value=&s.aniso;break;
        default:break; // sRGB conversion is performed by the shaders.
    }
    if(value && *value!=v){*value=v;s.gpuValid=false;}
    return S_OK;
}
HRESULT IDirect3DDevice9::SetTexture(DWORD stage, IDirect3DTexture9* t) {
    if (stage < 16) {
        if (t && S.rt && S.rt->owner == t) resolveTarget();  // sampling the target: resolve it first
        S.tex[stage] = t;
    }
    return S_OK;
}
HRESULT IDirect3DDevice9::SetVertexShader(IDirect3DVertexShader9* vs) { S.vs = vs; return S_OK; }
HRESULT IDirect3DDevice9::SetPixelShader(IDirect3DPixelShader9* ps) { S.ps = ps; return S_OK; }
HRESULT IDirect3DDevice9::SetVertexShaderConstantF(UINT reg, const float* d, UINT n) {
    if (reg + n > 256) return E_INVALIDARG;
    if(!memcmp(&S.vsc[reg*4],d,n*16))return S_OK;
    memcpy(&S.vsc[reg * 4], d, n * 16);
    S.vsDirtyLo = std::min<int>(S.vsDirtyLo, reg), S.vsDirtyHi = std::max<int>(S.vsDirtyHi, reg + n - 1);
    return S_OK;
}
HRESULT IDirect3DDevice9::SetPixelShaderConstantF(UINT reg, const float* d, UINT n) {
    if (reg + n > 256) return E_INVALIDARG;
    if(!memcmp(&S.psc[reg*4],d,n*16))return S_OK;
    memcpy(&S.psc[reg * 4], d, n * 16);
    S.psDirtyLo = std::min<int>(S.psDirtyLo, reg), S.psDirtyHi = std::max<int>(S.psDirtyHi, reg + n - 1);
    return S_OK;
}
HRESULT IDirect3DDevice9::SetVertexDeclaration(IDirect3DVertexDeclaration9* d) { S.decl = d; return S_OK; }
HRESULT IDirect3DDevice9::SetFVF(DWORD fvf) {
    // The fixed-function vertex formats the engine uses: position (XYZW float4), optional diffuse, one uv set.
    static std::map<DWORD, IDirect3DVertexDeclaration9*> decls;
    IDirect3DVertexDeclaration9*& d = decls[fvf];
    if (!d) {
        d = new IDirect3DVertexDeclaration9();
        d->identity=++g_declarationIdentity;
        WORD off = 0;
        d->el[d->count++] = {0, off, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0};
        off += 16;
        if (fvf & D3DFVF_DIFFUSE) d->el[d->count++] = {0, off, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0}, off += 4;
        if (fvf & D3DFVF_TEX1) d->el[d->count++] = {0, off, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0}, off += 8;
    }
    S.decl = d;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetStreamSource(UINT s, IDirect3DVertexBuffer9* vb, UINT off, UINT stride) {
    if (s < 4) S.streams[s].vb = vb, S.streams[s].offset = off, S.streams[s].stride = stride;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetStreamSourceFreq(UINT s, UINT setting) {
    if (s < 4) S.streams[s].freq = setting;
    return S_OK;
}
HRESULT IDirect3DDevice9::SetIndices(IDirect3DIndexBuffer9* ib) { S.ib = ib; return S_OK; }
HRESULT IDirect3DDevice9::DrawPrimitive(D3DPRIMITIVETYPE type, UINT start, UINT count) {
    const Stream& st = S.streams[0];
    if(!st.vb || !st.vb->mem || !prepareDraw())return S_OK; // retired/unbound VB must not reuse an old GPU fetch
    if (st.vb && st.vb->mem) setVertices(0, st.vb->mem->gpu() + st.offset + start * st.stride, st.vb->mem->size - st.offset - start * st.stride);
    g_xStage = "draw";
    xsdk_gpu_draw(primType(type), vertexCount(type, count));
    g_xDraws++;
    xtrace("draw", S.vs->sh->src->name, S.ps->sh->src->name, primType(type), vertexCount(type, count), 0);
    return S_OK;
}
HRESULT IDirect3DDevice9::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT baseVertex, UINT, UINT, UINT startIndex, UINT primCount) {
    if (!S.ib || !S.ib->mem || !prepareDraw(true)) return S_OK;
    const Stream& s0 = S.streams[0];
    if (!s0.vb || !s0.vb->mem) return S_OK;
    uint32_t vbase = s0.vb->mem->gpu() + s0.offset + baseVertex * s0.stride;
    setVertices(0, vbase, s0.vb->mem->size - s0.offset - baseVertex * s0.stride);
    uint32_t prim = primType(type), count = vertexCount(type, primCount);
    uint32_t ia = S.ib->mem->gpu() + startIndex * (S.ib->is32 ? 4 : 2);
    bool instanced = (s0.freq & D3DSTREAMSOURCE_INDEXEDDATA) != 0;
    if (!instanced) {
        drawIndexedChunks(prim, ia, count, S.ib->is32);
        return S_OK;
    }
    uint32_t instances = s0.freq & 0x3FFFFFFF;
    for (int s = 1; s < 4; s++) {
        const Stream& st = S.streams[s];
        if (!(st.freq & D3DSTREAMSOURCE_INSTANCEDATA) || !st.vb || !st.vb->mem) continue;
        for (uint32_t i = 0; i < instances; i++) {
            uint32_t off = st.offset + i * st.stride;
            setVertices(s, st.vb->mem->gpu() + off, st.stride);
            drawIndexedChunks(prim, ia, count, S.ib->is32);
        }
        return S_OK;
    }
    drawIndexedChunks(prim, ia, count, S.ib->is32);
    return S_OK;
}
HRESULT IDirect3DDevice9::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT primCount, const void* data, UINT stride) {
    uint32_t verts = vertexCount(type, primCount), bytes = verts * stride;
    const uint32_t kRing = 8u << 20;
    if (!g_upRing) g_upRing = newBuffer(kRing);
    if (!g_upRing || bytes > kRing) return S_OK;
    if(g_upUsed==0 && resourcePending(g_upRing->serial) && !renameBuffer(g_upRing)){
        ++g_renameFallbacks;gpuSync("UP first write / rename fallback");
    }
    if (g_upUsed + bytes > kRing) {  // wraps within a frame only when a frame draws over 8 MB of UP data
        if(!renameBuffer(g_upRing)){++g_renameFallbacks;gpuSync("UP ring wrap / rename fallback");}
        g_upUsed = 0;
    }
    writeWords(g_upRing->cpu() + g_upUsed / 4, data, bytes);
    xsdk_gpu_invalidate(g_upRing->gpu() + g_upUsed, bytes);
    Stream saved = S.streams[0];
    S.streams[0].vb = nullptr, S.streams[0].stride = stride, S.streams[0].freq = 1;
    if (prepareDraw()) {
        setVertices(0, g_upRing->gpu() + g_upUsed, bytes);
        g_xStage = "draw UP";
        g_upRing->serial=g_gpuEpochs.current;
        xsdk_gpu_draw(primType(type), verts);
        g_xDraws++;
        xtrace("UP", S.vs->sh->src->name, S.ps->sh->src->name, primType(type), verts, stride);
    }
    S.streams[0] = saved;
    g_upUsed += (bytes + 63) & ~63u;
    return S_OK;
}

HRESULT IDirect3D9::CreateDevice(UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    if (!g_opened) {
        if (xsdk_gpu_open() < 0) return E_FAIL;
        // Engine presents its source-backed loading UI before loading the world.
        uint32_t w = 0, h = 0;
        g_presentOpen = xsdk_present_open(XSDK_DISPLAY_720P, 2, 1, &w, &h) >= 0;
        if(g_presentOpen){
            g_presentWidth=w;g_presentHeight=h;
            XLOG("d3d9: scanout %ux%u; internal frame 1280x720",unsigned(w),unsigned(h));
            if(w!=1280||h!=720){
                if(!g_presentationScale.configure(1280,720,w,h))return E_FAIL;
                g_fallbackResolve=xsdk_gpu_alloc(xsdk_gpu_resolve_bytes(1280,720));
                if(!g_fallbackResolve)return E_FAIL;
                XLOG("d3d9: fallback scanout resamples the complete frame with a GPU wait; hardware performance unmeasured");
            }
        }
        // Xenia compiles newly changed host shaders on its first frame. That
        // can exceed a real console's hang timeout while GPU fences progress.
        if (!g_presentOpen) g_gpuWaitMs = 60000;
        if (!g_presentOpen) XLOG("d3d9: no 720p display (emulator?)");
        xsdk_gpu_set_resolve_clears(true, false);  // depth is cleared by Clear(), and survives resolves in between
        g_opened = true;
    }
    g_backbuffer = new IDirect3DSurface9();
    g_backbuffer->width = 1280, g_backbuffer->height = 720, g_backbuffer->backbuffer = true, g_backbuffer->format = D3DFMT_X8R8G8B8;
    g_autoDepth = new IDirect3DSurface9();
    g_autoDepth->width = 1280, g_autoDepth->height = 720, g_autoDepth->depth = true, g_autoDepth->format = D3DFMT_D24S8;
    S.rt = g_backbuffer;
    g_backbuffer->AddRef();
    g_clearVS = xenonClearShader(true), g_clearPS = xenonClearShader(false);
    if (pp) pp->BackBufferWidth = 1280, pp->BackBufferHeight = 720;
    *out = new IDirect3DDevice9();
    return S_OK;
}
HRESULT IDirect3D9::GetAdapterIdentifier(UINT, DWORD, D3DADAPTER_IDENTIFIER9* id) {
    memset(id, 0, sizeof *id);
    strcpy(id->Description, "Xbox 360 Xenos (xsdk)");
    return S_OK;
}
IDirect3D9* Direct3DCreate9(UINT) { return new IDirect3D9(); }

extern "C" void xenonDrainGpu(){if(g_opened)gpuSync("title shutdown");}
