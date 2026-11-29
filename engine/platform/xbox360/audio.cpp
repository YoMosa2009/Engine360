extern "C" void xenonAssignThread(unsigned,const char*);
// Engine360 Xbox 360 backend (origin: Fortnite360, see docs/PROVENANCE.md): XAudio2 for audio.inc as a software mixer. A mixer thread fills a ring of 5.1 frames
// (256 samples, 48 kHz, planar big-endian floats, the driver's format); the kernel's audio callback only submits the
// next ready frame, or silence.
#include <xaudio2.h>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>
#include <cstring>
#include <time.h>
#include <algorithm>
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "pcm_queue.h"

namespace {
const int kChannels = 6, kSamples = 256, kRate = 48000, kRing = 4;

struct Source;
std::mutex g_lock;
std::vector<Source*> g_sources;
std::atomic<float> g_master{1.0f};
float* g_frames[kRing];
float* g_silence;
std::atomic<uint32_t> g_driver{0}, g_written{0}, g_read{0};
std::atomic<bool> g_run{false};
// Callback does no I/O or locking. Five-second watchdog reports distinguish
// starvation/driver failure from game cue selection. (Made by Codex)
std::atomic<uint32_t> g_callbacks{0},g_underruns{0},g_submitErrors{0},g_mixed{0},g_audible{0};
std::thread g_mixer;

struct Source final : IXAudio2SourceVoice {
    WAVEFORMATEX fmt{};
    XenonPcmQueue queue;
    bool playing=false;
    float ratio = 1, volume = 1;
    float m[2][2] = {{0.7071f, 0.7071f}, {0, 0}};  // [input channel][L, R]
    HRESULT SetVolume(float v, UINT32) override { std::lock_guard<std::mutex> g(g_lock);volume = v; return S_OK; }
    void GetVoiceDetails(XAUDIO2_VOICE_DETAILS* d) override { *d = {0, 0, fmt.nChannels, fmt.nSamplesPerSec}; }
    HRESULT SetOutputMatrix(IXAudio2Voice*, UINT32 src, UINT32 dst, const float* lv, UINT32) override {
        std::lock_guard<std::mutex> g(g_lock);
        for (UINT32 i = 0; i < src && i < 2; i++) {
            m[i][0] = dst > 0 ? lv[i * dst + 0] : 0;
            m[i][1] = dst > 1 ? lv[i * dst + 1] : m[i][0];
        }
        return S_OK;
    }
    HRESULT Start(UINT32, UINT32) override { std::lock_guard<std::mutex> g(g_lock);playing = true; return S_OK; }
    HRESULT Stop(UINT32, UINT32) override { std::lock_guard<std::mutex> g(g_lock);playing = false; return S_OK; }
    HRESULT SubmitSourceBuffer(const XAUDIO2_BUFFER* b, const void*) override {
        std::lock_guard<std::mutex> g(g_lock);
        return b && queue.submit(b->pAudioData,b->AudioBytes,b->LoopCount==XAUDIO2_LOOP_INFINITE,b->pContext,fmt.nChannels)?S_OK:E_FAIL;
    }
    void GetState(XAUDIO2_VOICE_STATE* s, UINT32) override { std::lock_guard<std::mutex> g(g_lock);*s = {queue.count?queue.buffers[queue.head].context:nullptr,queue.count,(UINT64)queue.played}; }
    HRESULT SetFrequencyRatio(float r, UINT32) override { std::lock_guard<std::mutex> g(g_lock);ratio = r; return S_OK; }
    void DestroyVoice() override {
        {
            std::lock_guard<std::mutex> g(g_lock);
            g_sources.erase(std::remove(g_sources.begin(), g_sources.end(), this), g_sources.end());
        }
        delete this;
    }
};

struct Master final : IXAudio2MasteringVoice {
    HRESULT SetVolume(float v, UINT32) override { g_master.store(v,std::memory_order_relaxed); return S_OK; }
    void GetVoiceDetails(XAUDIO2_VOICE_DETAILS* d) override { *d = {0, 0, 2, (UINT32)kRate}; }
    HRESULT SetOutputMatrix(IXAudio2Voice*, UINT32, UINT32, const float*, UINT32) override { return S_OK; }
    void DestroyVoice() override {}
};
Master g_masterVoice;

void mix(float* out) {
    float l[kSamples] = {}, r[kSamples] = {};
    {
        std::lock_guard<std::mutex> g(g_lock);
        for (Source* s : g_sources) {
            if(!s->playing || !s->queue.count)continue;
            unsigned channels=s->fmt.nChannels;
            double step=s->ratio*s->fmt.nSamplesPerSec/kRate;
            for(int i=0;i<kSamples;i++){
                float x,y;if(!s->queue.next(channels,step,x,y))break;
                l[i]+=(x*s->m[0][0]+(channels==2?y*s->m[1][0]:0))*s->volume;
                r[i]+=(x*s->m[0][1]+(channels==2?y*s->m[1][1]:0))*s->volume;
            }
        }
    }
    float mv = g_master.load(std::memory_order_relaxed);
    bool audible=false;
    for (int i = 0; i < kSamples; i++) {
        audible|=fabsf(l[i])+fabsf(r[i])>0.00001f;
        out[0 * kSamples + i] = std::clamp(l[i] * mv, -1.0f, 1.0f);
        out[1 * kSamples + i] = std::clamp(r[i] * mv, -1.0f, 1.0f);
        for (int c = 2; c < kChannels; c++) out[c * kSamples + i] = 0;
    }
    g_mixed.fetch_add(1,std::memory_order_relaxed);
    if(audible)g_audible.fetch_add(1,std::memory_order_relaxed);
}

}  // namespace

extern "C" void xenonAudioCallback(const uint32_t*) {
    uint32_t d = g_driver.load(std::memory_order_acquire);
    if (!d) return;
    g_callbacks.fetch_add(1,std::memory_order_relaxed);
    uint32_t rd = g_read.load(), wr = g_written.load(std::memory_order_acquire);
    if (rd == wr) {  // the mixer fell behind: a frame of silence
        g_underruns.fetch_add(1,std::memory_order_relaxed);
        if(XAudioSubmitRenderDriverFrame(d, g_silence))g_submitErrors.fetch_add(1,std::memory_order_relaxed);
        return;
    }
    if(XAudioSubmitRenderDriverFrame(d, g_frames[rd % kRing]))g_submitErrors.fetch_add(1,std::memory_order_relaxed);
    g_read.store(rd + 1, std::memory_order_release);
}
extern "C" void xenonAudioReport(){
    xsdk_log_write("audio driver: callbacks %u mixed %u nonzero %u underruns %u submit-errors %u master %.2f queued %u",
        g_callbacks.load(),g_mixed.load(),g_audible.load(),g_underruns.load(),g_submitErrors.load(),
        double(g_master.load()),g_written.load()-g_read.load());
}

namespace {
struct Engine final : IXAudio2 {
    HRESULT CreateSourceVoice(IXAudio2SourceVoice** voice, const WAVEFORMATEX* fmt, UINT32, float, void*, const void*,
                              const void*) override {
        if (fmt->wFormatTag != WAVE_FORMAT_PCM || fmt->wBitsPerSample != 16) return E_INVALIDARG;
        Source* s = new Source();
        s->fmt = *fmt;
        // Live19 (Made by Codex): mono gets equal-power pan; unpositioned stereo
        // effects must route BOTH authored channels, like the music voice does.
        if(fmt->nChannels==2){s->m[0][0]=1;s->m[0][1]=0;s->m[1][0]=0;s->m[1][1]=1;}
        {
            std::lock_guard<std::mutex> g(g_lock);
            g_sources.push_back(s);
        }
        *voice = s;
        return S_OK;
    }
    HRESULT CreateMasteringVoice(IXAudio2MasteringVoice** voice, UINT32, UINT32, UINT32, LPCSTR, const void*, int) override {
        if (!g_run.exchange(true)) {
            for (int i = 0; i < kRing; i++) {
                g_frames[i] = (float*)MmAllocatePhysicalMemoryEx(0, kChannels * kSamples * 4, PAGE_READWRITE, 0, UINT32_MAX, 0);
                if (!g_frames[i]) return E_OUTOFMEMORY;
            }
            g_silence = (float*)MmAllocatePhysicalMemoryEx(0, kChannels * kSamples * 4, PAGE_READWRITE, 0, UINT32_MAX, 0);
            if (!g_silence) return E_OUTOFMEMORY;
            memset(g_silence, 0, kChannels * kSamples * 4);
            g_mixer = std::thread([] {
        xenonAssignThread(3,"audio mixer");
                while (g_run.load()) {
                    uint32_t wr = g_written.load(), rd = g_read.load(std::memory_order_acquire);
                    if (wr - rd < (uint32_t)kRing - 1) {
                        mix(g_frames[wr % kRing]);
                        g_written.store(wr + 1, std::memory_order_release);
                    } else {
                        timespec t{0, 1000000};  // 1 ms; a frame is 5.3 ms
                        nanosleep(&t, nullptr);
                    }
                }
            });
            static const XAUDIO_RENDER_DRIVER_CLIENT client = {xenonAudioCallback, 0};
            uint32_t d = 0;
            uint32_t r = XAudioRegisterRenderDriverClient(&client, &d);
            if (r != 0) {
                xsdk_log_write("audio: XAudioRegisterRenderDriverClient failed 0x%08X", (unsigned)r);
                return E_FAIL;
            }
            g_driver.store(d, std::memory_order_release);
        }
        *voice = &g_masterVoice;
        return S_OK;
    }
    ULONG Release() override {
        uint32_t d = g_driver.exchange(0);
        if (d) XAudioUnregisterRenderDriverClient(d);
        if (g_run.exchange(false) && g_mixer.joinable()) g_mixer.join();
        return 0;
    }
};
Engine g_engine;
}  // namespace

HRESULT XAudio2Create(IXAudio2** engine, UINT32, UINT32) {
    *engine = &g_engine;
    return S_OK;
}
