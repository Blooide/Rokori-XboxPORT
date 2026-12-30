#include "audio.h"
#include <windows.h>
#include <string>
#include <audioclient.h>
#include <mmreg.h>
#include <ksmedia.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>
#include "guest/rx.h"
namespace rx {
IAudioClient* (*activate_audio)(bool, long&); bool (*has_microphone)(); int (*microphone_access)(bool);
}
namespace {
struct Lock { SRWLOCK& l; explicit Lock(SRWLOCK& x) : l(x) { AcquireSRWLockExclusive(&l); } ~Lock() { ReleaseSRWLockExclusive(&l); } };
enum Sample { None, F32, S16, S24, S32 };
struct Stream {
    IAudioClient* client = nullptr; IAudioRenderClient* render = nullptr; IAudioCaptureClient* capture = nullptr; HANDLE ev = nullptr;
    UINT32 rate = 0, channels = 0, buffer = 0; Sample sample = None; bool started = false, lost = false; SRWLOCK lock = SRWLOCK_INIT;
    UINT32 want = 0; double phase = 0; float last = 0; std::vector<short> fifo; long long dropped = 0; // capture: mono at the rate asked for
    ~Stream() { if (client && started) client->Stop(); if (render) render->Release(); if (capture) capture->Release(); if (client) client->Release(); if (ev) CloseHandle(ev); }
};
std::map<long long, std::shared_ptr<Stream>> g_streams; long long g_next = 1; SRWLOCK g_lock = SRWLOCK_INIT;
std::shared_ptr<Stream> get(long long id) { Lock l(g_lock); auto it = g_streams.find(id); return it == g_streams.end() ? nullptr : it->second; }
Sample kind(const WAVEFORMATEX* f) {
    WORD tag = f->wFormatTag; if (tag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22) tag = WORD(reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f)->SubFormat.Data1);
    if (tag == WAVE_FORMAT_IEEE_FLOAT) return f->wBitsPerSample == 32 ? F32 : None;
    if (tag != WAVE_FORMAT_PCM) return None; return f->wBitsPerSample == 16 ? S16 : f->wBitsPerSample == 24 ? S24 : f->wBitsPerSample == 32 ? S32 : None;
}
int bytes(Sample s) { return s == S16 ? 2 : s == S24 ? 3 : 4; }
void put(BYTE*& p, Sample k, float v) {
    v = (std::min)(1.0f, (std::max)(-1.0f, v));
    if (k == F32) { memcpy(p, &v, 4); p += 4; } else if (k == S16) { short s = short(v * 32767); memcpy(p, &s, 2); p += 2; }
    else { int s = int(double(v) * 2147483647.0); if (k == S24) { s >>= 8; memcpy(p, &s, 3); p += 3; } else { memcpy(p, &s, 4); p += 4; } }
}
float take(const BYTE*& p, Sample k) {
    if (k == F32) { float v; memcpy(&v, p, 4); p += 4; return v; } if (k == S16) { short s; memcpy(&s, p, 2); p += 2; return s / 32768.0f; }
    int s = 0; if (k == S24) { memcpy(reinterpret_cast<BYTE*>(&s) + 1, p, 3); p += 3; } else { memcpy(&s, p, 4); p += 4; } return float(s / 2147483648.0);
}
std::string g_note; // why a microphone stopped, until it is logged
void com() { static thread_local bool done; if (!done) { done = true; CoInitializeEx(nullptr, COINIT_MULTITHREADED); } }
void tell(void (*log)(const char*), const char* what, long hr) { char b[120]; snprintf(b, sizeof b, "sound: %s, 0x%08lx", what, (unsigned long)hr); log(b); }
long long open(bool mic, rx_audio* info, void (*log)(const char*)) {
    com(); if (!rx::activate_audio) return -1; auto s = std::make_shared<Stream>(); long hr = 0; s->client = rx::activate_audio(mic, hr);
    if (!s->client) { tell(log, mic ? "no microphone" : "no output device", hr); return -1; }
    IAudioClient2* c2 = nullptr; if (SUCCEEDED(s->client->QueryInterface(__uuidof(IAudioClient2), reinterpret_cast<void**>(&c2)))) { // lets the system treat game sound and chat as such; not essential
        AudioClientProperties p{}; p.cbSize = sizeof p; p.eCategory = mic ? AudioCategory_GameChat : AudioCategory_GameMedia; c2->SetClientProperties(&p); c2->Release(); }
    WAVEFORMATEX* f = nullptr; if (FAILED(hr = s->client->GetMixFormat(&f)) || !f) { tell(log, "no format", hr); return -1; }
    s->rate = f->nSamplesPerSec; s->channels = f->nChannels; s->sample = kind(f);
    // The device's own format is used as it is, so nothing depends on Windows converting; the few steps needed are done here.
    if (s->sample != None && s->rate && s->channels) hr = s->client->Initialize(AUDCLNT_SHAREMODE_SHARED, mic ? 0 : AUDCLNT_STREAMFLAGS_EVENTCALLBACK, mic ? 2000000 : 300000, 0, f, nullptr); else hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
    CoTaskMemFree(f); if (FAILED(hr)) { tell(log, mic ? "microphone did not open" : "output did not open", hr); return -1; }
    s->client->GetBufferSize(&s->buffer);
    if (mic) { hr = s->client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&s->capture)); s->want = UINT32(info->rate); }
    else { s->ev = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS); hr = s->client->SetEventHandle(s->ev); if (SUCCEEDED(hr)) hr = s->client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&s->render)); }
    if (SUCCEEDED(hr) && mic) { hr = s->client->Start(); s->started = SUCCEEDED(hr); }
    if (FAILED(hr)) { tell(log, "stream did not start", hr); return -1; }
    info->device_rate = int(s->rate); info->device_channels = int(s->channels); if (!mic) { info->rate = int(s->rate); info->burst = int(s->rate / 100); }
    Lock l(g_lock); g_streams[g_next] = s; return g_next++;
}
long long wait_out(Stream& s) { // frames that can be written now, in whole bursts
    if (s.lost) return -1; if (s.started) WaitForSingleObject(s.ev, 200); UINT32 pad = 0; if (FAILED(s.client->GetCurrentPadding(&pad))) { s.lost = true; return -1; }
    const UINT32 burst = s.rate / 100; return pad < s.buffer ? (s.buffer - pad) / burst * burst : 0;
}
long long write_out(Stream& s, const float* in, UINT32 n) {
    BYTE* p = nullptr; if (s.lost || FAILED(s.render->GetBuffer(n, &p))) { s.lost = true; return -1; }
    for (UINT32 i = 0; i < n; ++i, in += 2) { if (s.channels == 1) put(p, s.sample, (in[0] + in[1]) / 2); else for (UINT32 c = 0; c < s.channels; ++c) put(p, s.sample, c < 2 ? in[c] : 0.0f); }
    if (FAILED(s.render->ReleaseBuffer(n, 0))) { s.lost = true; return -1; } if (!s.started) { s.started = true; if (FAILED(s.client->Start())) { s.lost = true; return -1; } } return n;
}
long long read_in(Stream& s, short* out, size_t frames) {
    Lock l(s.lock); UINT32 next = 0; HRESULT hr = s.lost ? E_FAIL : S_OK; if (rx::lose_microphone) { rx::lose_microphone = false; hr = AUDCLNT_E_DEVICE_INVALIDATED; } const double stepBy = double(s.rate) / s.want;
    while (SUCCEEDED(hr) && SUCCEEDED(hr = s.capture->GetNextPacketSize(&next)) && next) {
        BYTE* d = nullptr; UINT32 n = 0; DWORD fl = 0; if (FAILED(hr = s.capture->GetBuffer(&d, &n, &fl, nullptr, nullptr))) break; const BYTE* p = d;
        for (UINT32 i = 0; i < n; ++i) { float v = 0; for (UINT32 c = 0; c < s.channels; ++c) v += take(p, s.sample); v = fl & AUDCLNT_BUFFERFLAGS_SILENT ? 0 : v / s.channels;
            for (; s.phase < 1; s.phase += stepBy) s.fifo.push_back(short((std::min)(1.0, (std::max)(-1.0, s.last + (v - s.last) * s.phase)) * 32767)); s.phase -= 1; s.last = v; }
        hr = s.capture->ReleaseBuffer(n);
    }
    if (FAILED(hr)) { if (!s.lost) { char b[80]; snprintf(b, sizeof b, "sound: the microphone stopped, 0x%08lx", (unsigned long)hr); g_note = b; } s.lost = true; return -1; } const size_t most = s.want / 2; // half a second; older sound is of no use to a conversation
    if (s.fifo.size() > most) { s.dropped += (long long)(s.fifo.size() - most); s.fifo.erase(s.fifo.begin(), s.fifo.end() - (std::ptrdiff_t)most); }
    const size_t k = (std::min)(frames, s.fifo.size()); memcpy(out, s.fifo.data(), k * 2); s.fifo.erase(s.fifo.begin(), s.fifo.begin() + (std::ptrdiff_t)k); return (long long)k;
}
}
volatile bool rx::lose_microphone;
long long rx::audio_call(long long op, long long a, long long b, long long c, void (*log)(const char*)) {
    if (op == RXA_OPEN_OUT || op == RXA_OPEN_IN) return open(op == RXA_OPEN_IN, reinterpret_cast<rx_audio*>(a), log);
    if (op == RXA_HAS_OUT) { static int known = -1; Lock l(*[] { static SRWLOCK m = SRWLOCK_INIT; return &m; }()); if (known < 0) { com(); long hr = 0; IAudioClient* p = activate_audio ? activate_audio(false, hr) : nullptr; known = p != nullptr; if (p) p->Release(); else tell(log, "no output device", hr); } return known; }
    if (op == RXA_MAY_LISTEN || op == RXA_ASK_MIC) return microphone_access ? microphone_access(op == RXA_ASK_MIC) : 1;
    if (op == RXA_HAS_IN) { com(); } if (op == RXA_HAS_IN) return activate_audio && (!has_microphone || has_microphone());
    auto s = get(a); if (!s) return -1; com();
    switch (op) {
        case RXA_WAIT: return s->render ? wait_out(*s) : -1;
        case RXA_WRITE: return s->render ? write_out(*s, reinterpret_cast<const float*>(b), UINT32(c)) : -1;
        case RXA_READ: { if (!s->capture) return -1; const long long n = read_in(*s, reinterpret_cast<short*>(b), size_t(c)); if (n < 0) { Lock l(g_lock); if (!g_note.empty()) { log(g_note.c_str()); g_note.clear(); } } return n; }
        case RXA_DROPPED: return s->dropped;
        case RXA_CLOSE: { Lock l(g_lock); g_streams.erase(a); return 0; }
    }
    return -1;
}
