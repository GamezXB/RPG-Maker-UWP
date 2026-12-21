/* XAudio2 output for libretro audio batches: 48 kHz stereo signed 16-bit PCM.
   Buffers are copied into fixed slots and queued without waiting on the audio device. */
#include <windows.h>
#include <xaudio2.h>
#include <stdint.h>
#include <string.h>

#include "host.h"

#define HOST_AUDIO_RATE 48000
#define HOST_AUDIO_CHANNELS 2
#define HOST_AUDIO_SLOTS 12
#define HOST_AUDIO_SLOT_FRAMES 8192

struct AudioSlot {
    int16_t pcm[HOST_AUDIO_SLOT_FRAMES * HOST_AUDIO_CHANNELS];
    volatile LONG in_use;
};

class HostVoiceCallback : public IXAudio2VoiceCallback {
  public:
    void STDMETHODCALLTYPE OnVoiceProcessingPassStart(UINT32) override {}
    void STDMETHODCALLTYPE OnVoiceProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnStreamEnd() override {}
    void STDMETHODCALLTYPE OnBufferStart(void*) override {}
    void STDMETHODCALLTYPE OnBufferEnd(void* ctx) override {
        if (ctx) InterlockedExchange(&((AudioSlot*)ctx)->in_use, 0);
    }
    void STDMETHODCALLTYPE OnLoopEnd(void*) override {}
    void STDMETHODCALLTYPE OnVoiceError(void*, HRESULT) override {}
};

static IXAudio2* g_xaudio = NULL;
static IXAudio2MasteringVoice* g_master = NULL;
static IXAudio2SourceVoice* g_voice = NULL;
static HostVoiceCallback g_voice_cb;
static AudioSlot g_slots[HOST_AUDIO_SLOTS];
static int g_audio_tried = 0;
static int g_audio_ok = 0;
static unsigned g_next_slot = 0;
static int g_drop_logs = 0;

extern "C" int host_audio_init(void) {
    if (g_audio_tried) return g_audio_ok ? 0 : -1;
    g_audio_tried = 1;

    HRESULT hr = XAudio2Create(&g_xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR);
    if (FAILED(hr) || !g_xaudio) {
        host_log("audio: XAudio2Create failed 0x%08lx", (unsigned long)hr);
        g_xaudio = NULL;
        return -1;
    }
    hr = g_xaudio->CreateMasteringVoice(&g_master, HOST_AUDIO_CHANNELS, HOST_AUDIO_RATE, 0, NULL, NULL,
                                        AudioCategory_GameEffects);
    if (FAILED(hr) || !g_master) {
        host_log("audio: CreateMasteringVoice failed 0x%08lx", (unsigned long)hr);
        g_master = NULL;
        return -1;
    }
    WAVEFORMATEX wfx;
    memset(&wfx, 0, sizeof wfx);
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = HOST_AUDIO_CHANNELS;
    wfx.nSamplesPerSec = HOST_AUDIO_RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = HOST_AUDIO_CHANNELS * sizeof(int16_t);
    wfx.nAvgBytesPerSec = HOST_AUDIO_RATE * wfx.nBlockAlign;
    wfx.cbSize = 0;
    hr = g_xaudio->CreateSourceVoice(&g_voice, &wfx, 0, XAUDIO2_DEFAULT_FREQ_RATIO, &g_voice_cb, NULL, NULL);
    if (FAILED(hr) || !g_voice) {
        host_log("audio: CreateSourceVoice failed 0x%08lx", (unsigned long)hr);
        g_voice = NULL;
        return -1;
    }
    for (int i = 0; i < HOST_AUDIO_SLOTS; i++) {
        g_slots[i].in_use = 0;
        memset(g_slots[i].pcm, 0, sizeof g_slots[i].pcm);
    }
    hr = g_voice->Start(0, XAUDIO2_COMMIT_NOW);
    if (FAILED(hr)) {
        host_log("audio: source voice Start failed 0x%08lx", (unsigned long)hr);
        return -1;
    }
    g_audio_ok = 1;
    host_log("audio: XAudio2 ready (%d Hz stereo PCM16, %d slots of %d frames)", HOST_AUDIO_RATE,
             HOST_AUDIO_SLOTS, HOST_AUDIO_SLOT_FRAMES);
    return 0;
}

extern "C" int host_audio_submit(const int16_t* frames, unsigned nframes) {
    if (!g_audio_ok) {
        if (host_audio_init() != 0) return -1;
    }
    if (!frames || nframes == 0) return 0;

    unsigned done = 0;
    while (done < nframes) {
        unsigned chunk = nframes - done;
        if (chunk > HOST_AUDIO_SLOT_FRAMES) chunk = HOST_AUDIO_SLOT_FRAMES;

        AudioSlot* slot = NULL;
        for (unsigned tries = 0; tries < HOST_AUDIO_SLOTS; tries++) {
            unsigned idx = (g_next_slot + tries) % HOST_AUDIO_SLOTS;
            if (InterlockedCompareExchange(&g_slots[idx].in_use, 1, 0) == 0) {
                slot = &g_slots[idx];
                g_next_slot = (idx + 1) % HOST_AUDIO_SLOTS;
                break;
            }
        }
        if (!slot) {
            if (g_drop_logs++ < 4) host_log("audio: all slots busy, dropping %u frames", nframes - done);
            return (int)done;
        }
        memcpy(slot->pcm, frames + (size_t)done * HOST_AUDIO_CHANNELS,
               (size_t)chunk * HOST_AUDIO_CHANNELS * sizeof(int16_t));

        XAUDIO2_BUFFER buf;
        memset(&buf, 0, sizeof buf);
        buf.AudioBytes = chunk * HOST_AUDIO_CHANNELS * (UINT32)sizeof(int16_t);
        buf.pAudioData = (const BYTE*)slot->pcm;
        buf.pContext = slot;
        HRESULT hr = g_voice->SubmitSourceBuffer(&buf, NULL);
        if (FAILED(hr)) {
            InterlockedExchange(&slot->in_use, 0);
            if (g_drop_logs++ < 4) host_log("audio: SubmitSourceBuffer failed 0x%08lx", (unsigned long)hr);
            return (int)done;
        }
        done += chunk;
    }
    return (int)done;
}

extern "C" void host_audio_shutdown(void) {
    if (g_voice) {
        g_voice->Stop(0, 0);
        g_voice->FlushSourceBuffers();
        g_voice->DestroyVoice();
        g_voice = NULL;
    }
    if (g_master) {
        g_master->DestroyVoice();
        g_master = NULL;
    }
    if (g_xaudio) {
        g_xaudio->Release();
        g_xaudio = NULL;
    }
    g_audio_ok = 0;
    g_audio_tried = 0;
}
