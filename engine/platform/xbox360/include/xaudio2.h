// Engine360 Xbox 360 backend (origin: Fortnite360, see docs/PROVENANCE.md): the XAudio2 slice audio.inc uses, as a small software mixer (xbox360/audio.cpp) that feeds
// the console's audio driver 256-sample, 48 kHz, 5.1 frames. Sources: 16-bit PCM (little-endian, as packed), mono or
// stereo, with volume, an output matrix to L/R, a frequency ratio and loops.
#pragma once
#include <windows.h>

typedef uint32_t UINT32;
typedef uint64_t UINT64;
#define WAVE_FORMAT_PCM 1
#define XAUDIO2_DEFAULT_PROCESSOR 1
#define XAUDIO2_END_OF_STREAM 0x0040
#define XAUDIO2_LOOP_INFINITE 255
#define XAUDIO2_COMMIT_NOW 0

typedef struct {
    WORD wFormatTag, nChannels;
    DWORD nSamplesPerSec, nAvgBytesPerSec;
    WORD nBlockAlign, wBitsPerSample, cbSize;
} WAVEFORMATEX;
typedef struct {
    UINT32 Flags, AudioBytes;
    const BYTE* pAudioData;
    UINT32 PlayBegin, PlayLength, LoopBegin, LoopLength, LoopCount;
    void* pContext;
} XAUDIO2_BUFFER;
typedef struct { UINT32 CreationFlags, ActiveFlags, InputChannels, InputSampleRate; } XAUDIO2_VOICE_DETAILS;
typedef struct { void* pCurrentBufferContext; UINT32 BuffersQueued; UINT64 SamplesPlayed; } XAUDIO2_VOICE_STATE;
struct IXAudio2Voice {
    virtual HRESULT SetVolume(float volume, UINT32 operationSet = 0) = 0;
    virtual void GetVoiceDetails(XAUDIO2_VOICE_DETAILS* d) = 0;
    virtual HRESULT SetOutputMatrix(IXAudio2Voice* dest, UINT32 srcChannels, UINT32 dstChannels, const float* levels,
                                    UINT32 operationSet = 0) = 0;
    virtual void DestroyVoice() = 0;
    virtual ~IXAudio2Voice() {}
};
struct IXAudio2MasteringVoice : IXAudio2Voice {};
struct IXAudio2SourceVoice : IXAudio2Voice {
    virtual HRESULT Start(UINT32 flags = 0, UINT32 operationSet = 0) = 0;
    virtual HRESULT Stop(UINT32 flags = 0, UINT32 operationSet = 0) = 0;
    virtual HRESULT SubmitSourceBuffer(const XAUDIO2_BUFFER* buffer, const void* wma = nullptr) = 0;
    virtual void GetState(XAUDIO2_VOICE_STATE* state, UINT32 flags = 0) = 0;
    virtual HRESULT SetFrequencyRatio(float ratio, UINT32 operationSet = 0) = 0;
};
struct IXAudio2 {
    virtual HRESULT CreateSourceVoice(IXAudio2SourceVoice** voice, const WAVEFORMATEX* fmt, UINT32 flags = 0,
                                      float maxRatio = 2.0f, void* callback = nullptr, const void* sends = nullptr,
                                      const void* effects = nullptr) = 0;
    virtual HRESULT CreateMasteringVoice(IXAudio2MasteringVoice** voice, UINT32 channels = 0, UINT32 rate = 0,
                                         UINT32 flags = 0, LPCSTR device = nullptr, const void* effects = nullptr,
                                         int category = 0) = 0;
    virtual ULONG Release() = 0;
    virtual ~IXAudio2() {}
};
HRESULT XAudio2Create(IXAudio2** engine, UINT32 flags, UINT32 processor);
