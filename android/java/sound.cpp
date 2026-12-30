// The sound devices behind Cordial's AAudio, AudioTrack and AudioRecord, over the app's RX_AUDIO service.
// The engine's callbacks run on Android threads made here. The microphone is opened by CaptureStream::open and by nothing else.
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <sys/resource.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
#include "../guest/rx.h"
#include "aaudio.h"
#include "aaudio_input_callback.h"
#include "pipewire_backend.h"
extern "C" { long syscall(long, ...); int __android_log_print(int, const char*, const char*, ...); struct CordialAAudioSymbol { const char* name; void* address; }; const CordialAAudioSymbol* cordial_aaudio_symbols(size_t*); }
#define LOGI(...) __android_log_print(4, "sound", __VA_ARGS__)
static long host(long op, long a = 0, long b = 0, long c = 0) { return syscall(RX_AUDIO, op, a, b, c); }
namespace cordial::audio {
bool host_backend_available() { return host(RXA_HAS_OUT) > 0; }
const char* host_backend_name() { return "xbox"; } const char* effective_backend_name() { return "xbox"; }
std::string configured_output_device() { return {}; } std::string configured_input_device() { return {}; } std::string resolve_input_target(const std::string& s) { return s; }
std::vector<DeviceInfo> enumerate_devices() { // Windows' defaults, which follow the player's own choice; listing them opens nothing
    std::vector<DeviceInfo> v; DeviceInfo d; if (host_backend_available()) { d.id = 1; d.node_name = "xbox-output"; d.description = d.nick = "Xbox"; d.is_default = true; v.push_back(d); }
    if (host(RXA_HAS_IN) > 0) { d.id = 2; d.node_name = "xbox-input"; d.description = d.nick = "Xbox microphone"; d.is_source = d.is_default = true; v.push_back(d); } return v;
}

// Pulls stereo float from fill() at the device's pace. A lost device is opened again; meanwhile the engine is still asked for sound, on time, so it never stalls.
class Output {
public:
    using Fill = std::function<void(float*, uint32_t)>;
    bool open(Fill f) {
        close(); fill_ = std::move(f); static std::mutex m; std::lock_guard<std::mutex> l(m); static rx_audio known{};
        if (!known.rate) { rx_audio a{}; long id = host(RXA_OPEN_OUT, (long)&a); if (id < 0) return false; host(RXA_CLOSE, id); known = a; LOGI("the output: %d Hz, %d channels on the device", a.device_rate, a.device_channels); }
        rate = known.rate; burst = known.burst; return true;
    }
    // The device itself is opened only when sound is to come, and by the thread that plays it. The engine opens a stream every few seconds just to see what
    // the output is like and closes it again; with the device that took 40 ms each time, on a thread that had better things to do.
    void start() { if (thread_.joinable()) return; quit_ = false; thread_ = std::thread([this] { run(); }); }
    void close() { quit_ = true; if (thread_.joinable()) { if (thread_.get_id() == std::this_thread::get_id()) thread_.detach(); else thread_.join(); } if (id_ >= 0) host(RXA_CLOSE, id_); id_ = -1; }
    ~Output() { close(); }
    uint32_t rate = 0, burst = 0;
private:
    void run() {
        pthread_setname_np(pthread_self(), "sound out"); setpriority(PRIO_PROCESS, 0, -19); std::vector<float> b(size_t(burst) * 2); int away = 98;
        { rx_audio a{}; long id = host(RXA_OPEN_OUT, (long)&a); if (id >= 0 && uint32_t(a.rate) != rate) { host(RXA_CLOSE, id); id = -1; } if (id >= 0) { id_ = id; away = 0; LOGI("output open"); } else LOGI("output not there yet"); }
        while (!quit_) {
            long n = host(RXA_WAIT, id_); if (n >= 0) { for (away = 0; n >= long(burst) && !quit_; n -= burst) { fill_(b.data(), burst); if (host(RXA_WRITE, id_, (long)b.data(), burst) < 0) break; } continue; }
            fill_(b.data(), burst); usleep(10000); if (++away % 100) continue; // about once a second
            rx_audio a{}; long id = host(RXA_OPEN_OUT, (long)&a); if (id < 0) continue; if (uint32_t(a.rate) != rate) { host(RXA_CLOSE, id); continue; } // the engine was promised one rate
            if (id_ >= 0) host(RXA_CLOSE, id_); id_ = id; LOGI("output is back");
        }
    }
    long id_ = -1; std::atomic<bool> quit_{true}; std::thread thread_; Fill fill_;
};

class XboxStream : public OutputStream { // AAudio's view
public:
    ~XboxStream() override { close(); }
    bool open(uint32_t bits, bool isFloat, const char*, const char*, FillCallback cb, void* user) override {
        if (bits && !(bits == 32 && isFloat) && !(bits == 16 && !isFloat)) return false; s16_ = bits == 16; cb_ = cb; user_ = user;
        open_ = out_.open([this](float* d, uint32_t n) {
            if (running_ && s16_) { pcm_.resize(size_t(n) * 2); memset(pcm_.data(), 0, size_t(n) * 4); if (!cb_(pcm_.data(), n, user_)) running_ = false; for (size_t i = 0; i < size_t(n) * 2; ++i) d[i] = pcm_[i] / 32768.0f; return; }
            memset(d, 0, size_t(n) * 8); if (running_) { if (!cb_(d, n, user_)) running_ = false; } else ++silent_;
        }); return open_;
    }
    void close() override { running_ = false; out_.close(); open_ = false; }
    bool is_open() const override { return open_; } void set_running(bool r) override { running_ = r; if (r && open_) out_.start(); } bool is_running() const override { return running_; }
    uint32_t rate_hz() const override { return out_.rate; } uint32_t channels() const override { return 2; } uint32_t sample_bits() const override { return s16_ ? 16 : 32; } bool sample_is_float() const override { return !s16_; }
    uint32_t burst_frames() const override { return out_.burst; } uint64_t silence_cycles() const override { return silent_; }
private:
    Output out_; FillCallback cb_ = nullptr; void* user_ = nullptr; bool s16_ = false, open_ = false; std::atomic<bool> running_{false}; std::atomic<uint64_t> silent_{0}; std::vector<int16_t> pcm_;
};
std::unique_ptr<OutputStream> make_output_stream() { return std::make_unique<XboxStream>(); }

struct PlaybackStream::Impl { // a queue of 16-bit buffers, brought to the device's rate
    struct Buf { const int16_t* p; uint32_t frames, at; void* ctx; };
    mutable std::mutex m; std::deque<Buf> q; uint32_t rate = 0, ch = 0, max = 0, count = 0; DrainCallback cb = nullptr; void* user = nullptr; std::atomic<bool> active{false}, mute{false}; std::atomic<float> volume{1}; double phase = 1; float a[2]{}, b[2]{}; Output out;
    bool next() { // one source frame into b
        for (;;) {
            DrainCallback f = nullptr; void *c = nullptr, *u = nullptr;
            { std::lock_guard<std::mutex> l(m); if (q.empty()) return false; auto& x = q.front(); if (x.at < x.frames) { const int16_t* s = x.p + size_t(x.at++) * ch; b[0] = s[0] / 32768.0f; b[1] = s[ch > 1] / 32768.0f; return true; } f = cb; u = user; c = x.ctx; q.pop_front(); }
            if (f) f(c, u); // with no lock held: it usually queues the next buffer
        }
    }
    void fill(float* d, uint32_t n) {
        const double step = double(rate) / out.rate; const float v = mute ? 0 : volume.load();
        for (uint32_t i = 0; i < n; ++i, d += 2) { bool have = active; while (have && phase >= 1) { memcpy(a, b, sizeof a); if (!next()) { have = false; b[0] = b[1] = 0; break; } phase -= 1; }
            if (!have) { d[0] = d[1] = 0; continue; } for (int c = 0; c < 2; ++c) d[c] = (a[c] + (b[c] - a[c]) * float(phase)) * v; phase += step; }
    }
};
PlaybackStream::PlaybackStream() : impl_(new Impl) {} PlaybackStream::~PlaybackStream() { close(); delete impl_; }
bool PlaybackStream::open(uint32_t rate, uint32_t ch, uint32_t bits, uint32_t box, bool big, uint32_t max, const std::string&) {
    close(); if (!rate || !ch || bits != 16 || box != 16 || big) return false; impl_->rate = rate; impl_->ch = ch; impl_->max = max ? max : 4; impl_->count = 0; impl_->phase = 1; return impl_->out.open([i = impl_](float* d, uint32_t n) { i->fill(d, n); });
}
void PlaybackStream::close() { impl_->active = false; impl_->out.close(); clear(); }
bool PlaybackStream::enqueue(const void* p, uint32_t size, void* ctx) { std::lock_guard<std::mutex> l(impl_->m); if (!impl_->ch || impl_->q.size() >= impl_->max) return false; impl_->q.push_back({static_cast<const int16_t*>(p), size / 2 / impl_->ch, 0, ctx}); ++impl_->count; return true; }
void PlaybackStream::clear() { std::lock_guard<std::mutex> l(impl_->m); impl_->q.clear(); impl_->count = 0; }
void PlaybackStream::set_drain_callback(DrainCallback cb, void* user) { std::lock_guard<std::mutex> l(impl_->m); impl_->cb = cb; impl_->user = user; }
void PlaybackStream::set_active(bool a) { impl_->active = a; if (a && impl_->rate) impl_->out.start(); } void PlaybackStream::set_volume_linear(float v) { impl_->volume = v; } void PlaybackStream::set_mute(bool m) { impl_->mute = m; }
PlaybackStream::QueueState PlaybackStream::state() const { std::lock_guard<std::mutex> l(impl_->m); return {uint32_t(impl_->q.size()), impl_->count}; }

static std::atomic<uint32_t> g_capturing{0}; uint32_t active_capture_streams() { return g_capturing; }
// A microphone that goes away for a moment (a headset that loses its connection) is opened again, as the output is. Until then there is silence, on time:
// voice chat gives up on a microphone that says nothing at all.
struct CaptureStream::Impl { std::mutex m; long id = -1; uint32_t ch = 1, rate = 0; bool open = false; std::vector<int16_t> mono; long long lost = 0, tried = 0, given = 0;
    static long long now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000ll + t.tv_nsec / 1000000; }
    long take(int16_t* d, uint32_t want) { // mono frames
        if (id >= 0) { const long n = host(RXA_READ, id, (long)d, want); if (n >= 0) return n; host(RXA_CLOSE, id); id = -1; lost = tried = now(); given = 0; LOGI("microphone lost"); }
        const long long t = now(); if (t - tried >= 1000) { tried = t; rx_audio a{}; a.rate = int(rate); id = host(RXA_OPEN_IN, (long)&a); if (id >= 0) { LOGI("microphone is back after %lld ms", t - lost); return 0; } }
        const long long due = (t - lost) * rate / 1000 - given; const uint32_t n = due <= 0 ? 0 : due < want ? uint32_t(due) : want; memset(d, 0, size_t(n) * 2); given += n; return n;
    }
};
CaptureStream::CaptureStream() : impl_(new Impl) {} CaptureStream::~CaptureStream() { close(); delete impl_; }
bool CaptureStream::open(uint32_t rate, uint32_t ch, const std::string&) {
    close(); std::lock_guard<std::mutex> l(impl_->m); if (!rate || !ch) return false; rx_audio a{}; a.rate = int(rate); impl_->id = host(RXA_OPEN_IN, (long)&a); impl_->ch = ch; impl_->rate = rate; if (impl_->id < 0) return false; impl_->open = true;
    ++g_capturing; LOGI("microphone open: %d Hz, %d channels on the device", a.device_rate, a.device_channels); return true;
}
void CaptureStream::close() { std::lock_guard<std::mutex> l(impl_->m); if (!impl_->open) return; impl_->open = false; if (impl_->id >= 0) host(RXA_CLOSE, impl_->id); impl_->id = -1; --g_capturing; LOGI("microphone closed"); }
bool CaptureStream::is_open() const { std::lock_guard<std::mutex> l(impl_->m); return impl_->open; } bool CaptureStream::failed() const { return false; }
uint32_t CaptureStream::read(void* dst, uint32_t size) {
    std::lock_guard<std::mutex> l(impl_->m); if (!impl_->open) return 0; const uint32_t ch = impl_->ch, want = size / 2 / ch; auto* d = static_cast<int16_t*>(dst);
    if (ch == 1) { const long n = impl_->take(d, want); return n > 0 ? uint32_t(n) * 2 : 0; }
    impl_->mono.resize(want); const long n = impl_->take(impl_->mono.data(), want); for (long i = 0; i < n; ++i) for (uint32_t c = 0; c < ch; ++c) *d++ = impl_->mono[size_t(i)]; return uint32_t(n) * 2 * ch;
}
uint64_t CaptureStream::dropped_bytes() const { std::lock_guard<std::mutex> l(impl_->m); long n = impl_->id < 0 ? 0 : host(RXA_DROPPED, impl_->id); return n > 0 ? uint64_t(n) * 2 * impl_->ch : 0; }

struct InputCallbackDriver::Impl { std::thread t; std::atomic<bool> quit{true}, running{false}; std::atomic<std::thread::id> id{}; };
InputCallbackDriver::InputCallbackDriver() : impl_(new Impl) {} InputCallbackDriver::~InputCallbackDriver() { cancel(); if (!is_callback_thread()) join(); else impl_->t.detach(); }
bool InputCallbackDriver::start(void* source, ReadCallback read, uint32_t frameBytes, uint32_t frames, DataCallback cb, ExitCallback exited, void* user) {
    if (is_callback_thread()) return false; cancel(); join(); impl_->quit = false; impl_->running = true;
    impl_->t = std::thread([=, i = impl_.get()] {
        i->id = std::this_thread::get_id(); pthread_setname_np(pthread_self(), "sound in"); setpriority(PRIO_PROCESS, 0, -19); std::vector<uint8_t> b(size_t(frameBytes) * frames); size_t have = 0; bool stopped = false;
        while (!i->quit) { uint32_t n = read(source, b.data() + have, uint32_t(b.size() - have)); have += n; if (have == b.size()) { have = 0; if (!cb(b.data(), frames, user)) { stopped = true; break; } } else if (!n) usleep(5000); }
        i->running = false; if (exited) exited(stopped, user);
    }); return true;
}
void InputCallbackDriver::cancel() { impl_->quit = true; } void InputCallbackDriver::join() { if (impl_->t.joinable() && !is_callback_thread()) { impl_->t.join(); impl_->id = std::thread::id(); } }
bool InputCallbackDriver::is_callback_thread() const { return impl_->id.load() == std::this_thread::get_id(); } bool InputCallbackDriver::is_running() const { return impl_->running; }
} // namespace cordial::audio

extern "C" void* rxj_aaudio(const char* name) { size_t n = 0; auto* s = cordial_aaudio_symbols(&n); for (size_t i = 0; i < n; ++i) if (!strcmp(s[i].name, name)) return s[i].address; return nullptr; }

// ---- a test through the same Android calls the engine makes: a soft tone, and the microphone's level ----
struct Tone { double at = 0; float rate = 48000; std::atomic<long> calls{0}, frames{0}; }; struct Ear { std::atomic<long> calls{0}, frames{0}; std::atomic<int> peak{0}; double sum = 0; };
static int tone_cb(void*, void* u, void* d, int n) { auto* t = static_cast<Tone*>(u); auto* f = static_cast<float*>(d); for (int i = 0; i < n; ++i) { float v = 0.15f * float(sin(t->at)); t->at += 6.283185307179586 * 440 / t->rate; *f++ = v; *f++ = v; } ++t->calls; t->frames += n; return 0; }
static int ear_cb(void*, void* u, void* d, int n) { auto* e = static_cast<Ear*>(u); auto* p = static_cast<int16_t*>(d); int k = e->peak; for (int i = 0; i < n; ++i) k = std::max(k, abs(int(p[i]))); e->peak = k; ++e->calls; e->frames += n; return 0; }
template <class R, class... A> static R aa(const char* n, A... a) { return reinterpret_cast<R (*)(A...)>(rxj_aaudio(n))(a...); }
extern "C" int rxj_sound_test(int seconds) { // bit 0: sound went out; bit 1: the microphone delivered; bit 2: the queue failed
    using V = void*; V b = nullptr, out = nullptr, in = nullptr; Tone t; Ear e; int r = 0; if (!cordial::audio::host_backend_available()) LOGI("no output device");
    aa<int>("AAudio_createStreamBuilder", &b); aa<void>("AAudioStreamBuilder_setFormat", b, 2); aa<void>("AAudioStreamBuilder_setDataCallback", b, (V)tone_cb, (V)&t); int x = aa<int>("AAudioStreamBuilder_openStream", b, &out); aa<int>("AAudioStreamBuilder_delete", b);
    if (!x) { t.rate = float(aa<int>("AAudioStream_getSampleRate", out)); x = aa<int>("AAudioStream_requestStart", out); } if (x) LOGI("output refused: %d", x);
    b = nullptr; aa<int>("AAudio_createStreamBuilder", &b); aa<void>("AAudioStreamBuilder_setDirection", b, 1); aa<void>("AAudioStreamBuilder_setDataCallback", b, (V)ear_cb, (V)&e); int y = aa<int>("AAudioStreamBuilder_openStream", b, &in); aa<int>("AAudioStreamBuilder_delete", b);
    if (!y) y = aa<int>("AAudioStream_requestStart", in); if (y) LOGI("microphone refused: %d", y);
    usleep(1000000); // devices may take a moment to get going
    const long t0 = t.frames, e0 = e.frames; usleep(useconds_t(seconds) * 1000000); const long tn = t.frames - t0, en = e.frames - e0;
    if (in) { aa<int>("AAudioStream_requestStop", in); aa<int>("AAudioStream_close", in); } if (out) { aa<int>("AAudioStream_requestStop", out); aa<int>("AAudioStream_close", out); }
    { // the other way sound goes out, used by voice chat: a queue of buffers at another rate
        static int16_t q[2][441]; static double at; static std::atomic<int> done; done = 0; at = 0; auto make = [](int16_t* p) { for (int i = 0; i < 441; ++i) { p[i] = int16_t(4000 * sin(at)); at += 6.283185307179586 * 880 / 44100; } };
        cordial::audio::PlaybackStream s; if (s.open(44100, 1, 16, 16, false, 2, {})) {
            s.set_drain_callback([](void* c, void* u) { ++done; auto* p = static_cast<int16_t*>(c); (*static_cast<decltype(make)*>(u))(p); }, &make); // refilled here, queued again below
            make(q[0]); make(q[1]); s.enqueue(q[0], 882, q[0]); s.enqueue(q[1], 882, q[1]); s.set_active(true); int sent = 2; for (int i = 0; i < 3000 && sent < 50; ++i) { if (done > sent - 2 && s.enqueue(q[sent & 1], 882, q[sent & 1])) ++sent; else usleep(1000); }
            usleep(100000); LOGI("queued sound: %d of %d buffers played", done.load(), sent); if (done < 45) r |= 4; s.close(); } else r |= 4; }
    if (!x && tn > t.rate * seconds * .8) r |= 1; if (!y && en > 48000 * seconds * .8) r |= 2;
    LOGI("tone: %ld frames in %d s at %.0f Hz; microphone: %ld frames, loudest %d%%; microphones still open: %u", tn, seconds, t.rate, en, e.peak * 100 / 32768, cordial::audio::active_capture_streams()); return r;
}

// A game that ends shuts its sound down at any moment. Opens, starts, stops and closes streams again and again while their callbacks run.
extern "C" int rxj_sound_stress(int rounds) {
    using V = void*; int good = 0; for (int i = 0; i < rounds; ++i) { V b = nullptr, out = nullptr, in = nullptr; Tone t; Ear e; aa<int>("AAudio_createStreamBuilder", &b); aa<void>("AAudioStreamBuilder_setFormat", b, 2); aa<void>("AAudioStreamBuilder_setDataCallback", b, (V)tone_cb, (V)&t); int x = aa<int>("AAudioStreamBuilder_openStream", b, &out); aa<int>("AAudioStreamBuilder_delete", b); if (!x) x = aa<int>("AAudioStream_requestStart", out);
        b = nullptr; aa<int>("AAudio_createStreamBuilder", &b); aa<void>("AAudioStreamBuilder_setDirection", b, 1); aa<void>("AAudioStreamBuilder_setDataCallback", b, (V)ear_cb, (V)&e); int y = aa<int>("AAudioStreamBuilder_openStream", b, &in); aa<int>("AAudioStreamBuilder_delete", b); if (!y && i % 3) y = aa<int>("AAudioStream_requestStart", in);
        usleep((i * 7919) % 40000); if (i % 2 && out) aa<int>("AAudioStream_requestStop", out); if (out) aa<int>("AAudioStream_close", out); if (in) aa<int>("AAudioStream_close", in); good += !x && !y; }
    LOGI("stress: %d of %d rounds, microphones still open: %u", good, rounds, cordial::audio::active_capture_streams()); return good;
}
