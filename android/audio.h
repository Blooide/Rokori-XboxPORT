// Sound for Android code, through Windows' WASAPI. Called through the RX_AUDIO service, on Android threads only.
#pragma once
struct IAudioClient;
namespace rx {
extern volatile bool lose_microphone; // tests only: the next read fails, as when a headset goes away
// How a device is opened differs between the app and the tests, so the program supplies it. Null, with hr set, when there is none.
extern IAudioClient* (*activate_audio)(bool capture, long& hr);
extern int (*microphone_access)(bool ask); // 1 allowed, -1 refused, 0 not decided; null: allowed
extern bool (*has_microphone)(); // may be null; asking never opens the microphone
long long audio_call(long long op, long long a, long long b, long long c, void (*log)(const char*));
}
