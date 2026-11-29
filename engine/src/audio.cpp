// Engine360 audio: 16-bit PCM sounds played on a small pool of XAudio2 source voices. XAudio2 is real on PC; the
// Xbox 360 and browser backends implement the same slice (engine/platform/*/audio.cpp).
#include "e360/e360.h"
#include <xaudio2.h>
#include <string.h>
#include <vector>
#if defined(E360_PC)
#include <objbase.h>
#endif

namespace e360 {

struct Sound {
    WAVEFORMATEX format{};
    std::vector<uint8_t> pcm;
};

namespace {
IXAudio2* g_audio = nullptr;
IXAudio2MasteringVoice* g_master = nullptr;
struct Voice { IXAudio2SourceVoice* voice = nullptr; int channels = 0, rate = 0; };
Voice g_voices[24];

bool busy(IXAudio2SourceVoice* v) {
    XAUDIO2_VOICE_STATE s{};
    v->GetState(&s, 0);
    return s.BuffersQueued > 0;
}
}  // namespace

void audioInit() {
#if defined(E360_PC)
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // the mastering voice needs COM on Windows
#endif
    if (FAILED(XAudio2Create(&g_audio, 0, XAUDIO2_DEFAULT_PROCESSOR)) || !g_audio) {
        log("audio: XAudio2 unavailable; sounds are silent");
        g_audio = nullptr;
        return;
    }
    if (FAILED(g_audio->CreateMasteringVoice(&g_master))) {
        log("audio: no output device; sounds are silent");
        g_audio->Release();
        g_audio = nullptr;
        return;
    }
    log("audio: ready");
}

void audioShutdown() {
    for (Voice& v : g_voices)
        if (v.voice) v.voice->DestroyVoice(), v.voice = nullptr;
    if (g_master) g_master->DestroyVoice(), g_master = nullptr;
    if (g_audio) g_audio->Release(), g_audio = nullptr;
}

Sound* makeSound(const int16_t* samples, size_t frames, int channels, int sampleRate) {
    if (channels < 1 || channels > 2 || sampleRate <= 0) return nullptr;
    Sound* s = new Sound();
    s->format.wFormatTag = WAVE_FORMAT_PCM;
    s->format.nChannels = WORD(channels);
    s->format.nSamplesPerSec = DWORD(sampleRate);
    s->format.wBitsPerSample = 16;
    s->format.nBlockAlign = WORD(2 * channels);
    s->format.nAvgBytesPerSec = DWORD(sampleRate * 2 * channels);
    // Sample data is little-endian on every platform (the Xbox 360 mixer reads it as packed on PC).
    s->pcm.resize(frames * channels * 2);
    for (size_t i = 0; i < frames * channels; i++) {
        uint16_t v = uint16_t(samples[i]);
        s->pcm[i * 2] = uint8_t(v), s->pcm[i * 2 + 1] = uint8_t(v >> 8);
    }
    return s;
}

static uint32_t le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24); }
static uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }

Sound* loadWav(const char* relative) {
    std::vector<uint8_t> f;
    if (!readFile(relative, f) || f.size() < 12 || memcmp(f.data(), "RIFF", 4) || memcmp(f.data() + 8, "WAVE", 4)) {
        log("audio: %s is missing or not a WAV file", relative);
        return nullptr;
    }
    int channels = 0, rate = 0, bits = 0, tag = 0;
    const uint8_t* data = nullptr;
    size_t bytes = 0;
    for (size_t at = 12; at + 8 <= f.size();) {
        uint32_t size = le32(&f[at + 4]);
        const uint8_t* body = &f[at + 8];
        if (at + 8 + size > f.size()) break;
        if (!memcmp(&f[at], "fmt ", 4) && size >= 16)
            tag = le16(body), channels = le16(body + 2), rate = int(le32(body + 4)), bits = le16(body + 14);
        else if (!memcmp(&f[at], "data", 4))
            data = body, bytes = size;
        at += 8 + size + (size & 1);
    }
    if (tag != WAVE_FORMAT_PCM || bits != 16 || !data || channels < 1 || channels > 2) {
        log("audio: %s must be 16-bit PCM mono/stereo", relative);
        return nullptr;
    }
    Sound* s = new Sound();
    s->format.wFormatTag = WAVE_FORMAT_PCM;
    s->format.nChannels = WORD(channels);
    s->format.nSamplesPerSec = DWORD(rate);
    s->format.wBitsPerSample = 16;
    s->format.nBlockAlign = WORD(2 * channels);
    s->format.nAvgBytesPerSec = DWORD(rate * 2 * channels);
    s->pcm.assign(data, data + bytes);
    return s;
}

void play(Sound* sound, float volume, float pitch) {
    if (!g_audio || !sound || sound->pcm.empty()) return;
    Voice* slot = nullptr;
    for (Voice& v : g_voices)  // reuse an idle voice of the same format, else take an empty slot
        if (v.voice && v.channels == sound->format.nChannels && v.rate == int(sound->format.nSamplesPerSec) && !busy(v.voice)) {
            slot = &v;
            break;
        }
    if (!slot)
        for (Voice& v : g_voices)
            if (!v.voice) { slot = &v; break; }
    if (!slot)
        for (Voice& v : g_voices)
            if (!busy(v.voice)) { v.voice->DestroyVoice(); v.voice = nullptr; slot = &v; break; }
    if (!slot) return;  // all voices busy: drop the sound
    if (!slot->voice) {
        if (FAILED(g_audio->CreateSourceVoice(&slot->voice, &sound->format, 0, 2.0f, nullptr, nullptr, nullptr))) {
            slot->voice = nullptr;
            return;
        }
        slot->channels = sound->format.nChannels, slot->rate = int(sound->format.nSamplesPerSec);
    }
    XAUDIO2_BUFFER b{};
    b.Flags = XAUDIO2_END_OF_STREAM;
    b.AudioBytes = UINT32(sound->pcm.size());
    b.pAudioData = sound->pcm.data();
    slot->voice->SetVolume(volume < 0 ? 0 : volume, 0);
    slot->voice->SetFrequencyRatio(pitch < 0.25f ? 0.25f : pitch > 2.0f ? 2.0f : pitch, 0);
    slot->voice->SubmitSourceBuffer(&b, nullptr);
    slot->voice->Start(0, 0);
}

void setMasterVolume(float volume) {
    if (g_master) g_master->SetVolume(volume < 0 ? 0 : volume, 0);
}

}  // namespace e360
