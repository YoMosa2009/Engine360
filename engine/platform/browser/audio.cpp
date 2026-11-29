// Browser XAudio2: the slice audio.inc uses (16-bit PCM, mono/stereo, volume, L/R output matrix, frequency ratio,
// loops), played with Web Audio. The game runs on a worker thread and AudioContext exists only on the page's main
// thread, so every voice operation is forwarded there asynchronously and in order. The main thread reads the PCM
// directly from the shared Wasm heap at submit time (the engine keeps decoded waves alive while voices use them).
// "Finished" comes back through a shared slot table that GetState reads, mirroring XAudio2's BuffersQueued.
// Browsers start audio only after a user gesture; the /play page resumes the context on the first click or key.
#include <windows.h>
#include <xaudio2.h>
#include <emscripten/emscripten.h>
#include <emscripten/em_asm.h>
#include <atomic>
#include <cstdint>
#include <cstdlib>

namespace {
constexpr unsigned kSlots = 4096;
std::atomic<int32_t> g_done[kSlots];   // written by the main thread (Atomics) when a voice's buffer ends
std::atomic<uint32_t> g_nextId{1};

struct BrowserMaster final : IXAudio2MasteringVoice {
    HRESULT SetVolume(float volume, UINT32) override {
        MAIN_THREAD_ASYNC_EM_ASM((() => { const a = Module.fnAudio; if (a) { a.master = $0; if (a.gain) a.gain.gain.value = $0; } })(), volume);
        return S_OK;
    }
    void GetVoiceDetails(XAUDIO2_VOICE_DETAILS* d) override { *d = {}; d->InputChannels = 2; d->InputSampleRate = 48000; }
    HRESULT SetOutputMatrix(IXAudio2Voice*, UINT32, UINT32, const float*, UINT32) override { return S_OK; }
    void DestroyVoice() override {}
};

struct BrowserSource final : IXAudio2SourceVoice {
    uint32_t id; unsigned channels, rate; bool queued = false;
    BrowserSource(uint32_t voiceId, unsigned ch, unsigned hz) : id(voiceId), channels(ch), rate(hz) {
        g_done[id % kSlots].store(0);
        MAIN_THREAD_ASYNC_EM_ASM((() => {
            if (!Module.fnAudio) {
                const a = Module.fnAudio = { voices: new Map(), master: 1, ctx: null, gain: null };
                a.context = () => {
                    if (!a.ctx) {
                        const Ctx = globalThis.AudioContext || globalThis.webkitAudioContext; if (!Ctx) return null;
                        a.ctx = new Ctx({ latencyHint: 'interactive' }); a.gain = a.ctx.createGain(); a.gain.gain.value = a.master;
                        a.gain.connect(a.ctx.destination);
                    }
                    return a.ctx;
                };
                Module.fnAudioResume = () => { const c = a.context(); if (c && c.state !== 'running') c.resume().catch(() => {}); };
            }
            Module.fnAudio.voices.set($0, { volume: 1, pan: 0, rate: 1, node: null, buffer: null, loop: false, slot: $1 });
        })(), id, (int)((uintptr_t)&g_done[id % kSlots] >> 2));
    }
    HRESULT SetVolume(float volume, UINT32) override {
        MAIN_THREAD_ASYNC_EM_ASM((() => { const v = Module.fnAudio?.voices.get($0); if (!v) return; v.volume = $1; if (v.gainNode) v.gainNode.gain.value = $1; })(), id, volume);
        return S_OK;
    }
    void GetVoiceDetails(XAUDIO2_VOICE_DETAILS* d) override { *d = {}; d->InputChannels = channels; d->InputSampleRate = rate; }
    HRESULT SetOutputMatrix(IXAudio2Voice*, UINT32 src, UINT32 dst, const float* m, UINT32) override {
        if (src != 1 || dst < 2 || !m) return S_OK;
        float pan = m[1] * m[1] - m[0] * m[0];  // equal-power L/R gains -> stereo pan in [-1, 1]
        MAIN_THREAD_ASYNC_EM_ASM((() => { const v = Module.fnAudio?.voices.get($0); if (!v) return; v.pan = $1; if (v.panNode) v.panNode.pan.value = $1; })(), id, pan);
        return S_OK;
    }
    HRESULT SetFrequencyRatio(float ratio, UINT32) override {
        MAIN_THREAD_ASYNC_EM_ASM((() => { const v = Module.fnAudio?.voices.get($0); if (!v) return; v.rate = $1; if (v.node) v.node.playbackRate.value = $1; })(), id, ratio);
        return S_OK;
    }
    HRESULT SubmitSourceBuffer(const XAUDIO2_BUFFER* b, const void*) override {
        if (!b || !b->pAudioData || b->AudioBytes < 2) return E_INVALIDARG;
        queued = true; g_done[id % kSlots].store(0);
        MAIN_THREAD_ASYNC_EM_ASM((() => {
            const a = Module.fnAudio, v = a?.voices.get($0); if (!v) return;
            const ctx = a.context(); if (!ctx) { Atomics.store(HEAP32, v.slot, 1); return; }
            const channels = $3, frames = Math.floor(($2 >> 1) / channels);
            if (frames < 1) { Atomics.store(HEAP32, v.slot, 1); return; }
            const pcm = HEAP16.subarray($1 >> 1, ($1 >> 1) + frames * channels);
            const buffer = ctx.createBuffer(channels, frames, $4);
            for (let c = 0; c < channels; c++) {
                const out = buffer.getChannelData(c);
                for (let i = 0; i < frames; i++) out[i] = pcm[i * channels + c] / 32768;
            }
            v.buffer = buffer; v.loop = $5 !== 0;
        })(), id, (int)(uintptr_t)b->pAudioData, (int)b->AudioBytes, (int)channels, (int)rate, b->LoopCount == XAUDIO2_LOOP_INFINITE ? 1 : 0);
        return S_OK;
    }
    HRESULT Start(UINT32, UINT32) override {
        MAIN_THREAD_ASYNC_EM_ASM((() => {
            const a = Module.fnAudio, v = a?.voices.get($0); if (!v || !v.buffer || v.node) return;
            const ctx = a.context(); if (!ctx) { Atomics.store(HEAP32, v.slot, 1); return; }
            const node = ctx.createBufferSource(); node.buffer = v.buffer; node.loop = v.loop; node.playbackRate.value = v.rate;
            const gain = ctx.createGain(); gain.gain.value = v.volume;
            let tail = gain;
            if (ctx.createStereoPanner) { const pan = ctx.createStereoPanner(); pan.pan.value = v.pan; gain.connect(pan); tail = pan; v.panNode = pan; }
            node.connect(gain); tail.connect(a.gain);
            node.onended = () => { if (a.voices.get($0) === v) { Atomics.store(HEAP32, v.slot, 1); v.node = null; } };
            v.node = node; v.gainNode = gain;
            // A suspended context (no user gesture yet) would hold one-shots forever: report them finished instead.
            if (ctx.state !== 'running' && !v.loop) { Atomics.store(HEAP32, v.slot, 1); return; }
            node.start();
        })(), id);
        return S_OK;
    }
    HRESULT Stop(UINT32, UINT32) override {
        MAIN_THREAD_ASYNC_EM_ASM((() => { const v = Module.fnAudio?.voices.get($0); if (v?.node) { try { v.node.onended = null; v.node.stop(); } catch (e) {} v.node = null; } })(), id);
        return S_OK;
    }
    void GetState(XAUDIO2_VOICE_STATE* s, UINT32) override {
        *s = {}; s->BuffersQueued = queued && !g_done[id % kSlots].load() ? 1 : 0;
    }
    void DestroyVoice() override {
        MAIN_THREAD_ASYNC_EM_ASM((() => {
            const a = Module.fnAudio, v = a?.voices.get($0); if (!v) return; a.voices.delete($0);
            if (v.node) { try { v.node.onended = null; v.node.stop(); } catch (e) {} }
            try { v.gainNode?.disconnect(); v.panNode?.disconnect(); } catch (e) {}
        })(), id);
        delete this;
    }
};

struct BrowserAudio final : IXAudio2 {
    BrowserMaster master;
    HRESULT CreateSourceVoice(IXAudio2SourceVoice** voice, const WAVEFORMATEX* f, UINT32, float, void*, const void*, const void*) override {
        if (!voice || !f || f->wFormatTag != WAVE_FORMAT_PCM || f->wBitsPerSample != 16 || f->nChannels < 1 || f->nChannels > 2 ||
            f->nSamplesPerSec < 3000 || f->nSamplesPerSec > 192000) return E_INVALIDARG;
        *voice = new BrowserSource(g_nextId.fetch_add(1), f->nChannels, f->nSamplesPerSec);
        return S_OK;
    }
    HRESULT CreateMasteringVoice(IXAudio2MasteringVoice** voice, UINT32, UINT32, UINT32, LPCSTR, const void*, int) override {
        if (!voice) return E_INVALIDARG; *voice = &master; return S_OK;
    }
    ULONG Release() override { delete this; return 0; }
};
}  // namespace

HRESULT XAudio2Create(IXAudio2** engine, UINT32, UINT32) {
    if (!engine) return E_INVALIDARG;
    *engine = new BrowserAudio;
    return S_OK;
}
