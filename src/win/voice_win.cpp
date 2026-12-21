// Voice Changer audio engine (see core/voice.h).
//
// One audio thread ("Pro Audio" priority through MMCSS):
//   microphone (WASAPI shared, event-driven, 48 kHz float mono via AUTOCONVERTPCM)
//     -> VoiceFx (pitch + reverb, core/voice_dsp.cpp)
//     -> "send to" output (normally VB-CABLE's "CABLE Input") and, with "Hear myself", the headphones
//        (WASAPI shared, 48 kHz float stereo; Windows converts to each device's own format).
// Outputs are filled straight from each microphone packet. Different devices run on slightly different clocks,
// so each output's queue is kept between ~10 and ~60 ms: extra audio is dropped, and silence is added when it runs dry.
#include "winutil.h"
#include "../core/voice.h"
#include "../core/settings.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <pmmintrin.h>
#include <functional>
#include <thread>
#include <cmath>
#include <algorithm>

namespace sp {
using namespace win;

namespace {
const int kRate = 48000;
// PKEY_Device_FriendlyName
const PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};

struct ComInit {
    bool ok;
    ComInit() { ok = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }   // fails harmlessly on an STA thread
    ~ComInit() { if (ok) CoUninitialize(); }
};
template <class T> void Release(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

IMMDeviceEnumerator* Enumerator() {
    IMMDeviceEnumerator* e = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&e);
    return e;
}

std::string DeviceId(IMMDevice* d) {
    LPWSTR id = nullptr;
    std::string s;
    if (SUCCEEDED(d->GetId(&id)) && id) { s = U(id); CoTaskMemFree(id); }
    return s;
}
std::string DeviceName(IMMDevice* d) {
    IPropertyStore* ps = nullptr;
    std::string s;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR) s = U(v.pwszVal);
        PropVariantClear(&v);
        ps->Release();
    }
    return s.empty() ? std::string("Unknown device") : s;
}
bool IsCable(const std::string& name) {
    std::string n = ToLower(name);
    return n.find("cable input") != std::string::npos || n.find("cable output") != std::string::npos ||
           n.find("vb-audio virtual cable") != std::string::npos;
}

std::vector<AudioDevice> List(EDataFlow flow) {
    ComInit com;
    std::vector<AudioDevice> out;
    IMMDeviceEnumerator* e = Enumerator();
    if (!e) return out;
    std::string def;
    IMMDevice* d = nullptr;
    if (SUCCEEDED(e->GetDefaultAudioEndpoint(flow, eConsole, &d))) { def = DeviceId(d); Release(d); }
    IMMDeviceCollection* c = nullptr;
    if (SUCCEEDED(e->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &c))) {
        UINT n = 0;
        c->GetCount(&n);
        for (UINT i = 0; i < n; i++) {
            IMMDevice* dev = nullptr;
            if (FAILED(c->Item(i, &dev))) continue;
            AudioDevice a;
            a.id = DeviceId(dev);
            a.name = DeviceName(dev);
            a.cable = IsCable(a.name);
            a.isDefault = a.id == def;
            out.push_back(a);
            Release(dev);
        }
        Release(c);
    }
    Release(e);
    std::stable_sort(out.begin(), out.end(), [](const AudioDevice& a, const AudioDevice& b) { return a.isDefault > b.isDefault; });
    return out;
}

// Device lists are read at most every 2 seconds (the page asks every frame).
std::mutex g_listM;
std::vector<AudioDevice> g_mics, g_speakers;
double g_listAt = -100;
void RefreshLists() {
    std::lock_guard<std::mutex> lk(g_listM);
    if (NowSeconds() - g_listAt < 2) return;
    g_listAt = NowSeconds();
    g_mics = List(eCapture);
    g_speakers = List(eRender);
}

// ------------------------------------------------------------------ engine state
std::mutex g_m;              // guards g_status and g_thread
VoiceStatus g_status;
std::thread g_thread;
HANDLE g_stopEvent = nullptr;
std::atomic<bool> g_stop{false};
std::atomic<float> g_level{0.f};
std::atomic<float> a_pitch{0.f}, a_reverb{0.f}, a_room{0.5f}, a_volume{1.f}, a_formant{1.f};
std::atomic<int> a_effect{0}, a_bass{50}, a_mid{50}, a_treble{50};
std::atomic<int> g_paramGen{0};

void LoadParams() {
    Settings c = CfgSnapshot();
    a_pitch = c.voicePitch;
    a_reverb = c.voiceReverb / 100.f;
    a_room = c.voiceRoom / 100.f;
    a_volume = c.voiceVolume / 100.f;
    a_formant = c.voiceFormant;
    a_effect = c.voiceEffect;
    a_bass = c.voiceBass;
    a_mid = c.voiceMid;
    a_treble = c.voiceTreble;
    g_paramGen++;
}

std::string ExplainError(HRESULT hr, bool mic) {
    if (hr == E_ACCESSDENIED)
        return mic ? "Windows is blocking the microphone. Turn on Settings > Privacy & security > Microphone > "
                     "\"Let desktop apps access your microphone\"."
                   : "Windows didn't allow XXX-TOOLS to play sound on that device.";
    if (hr == AUDCLNT_E_DEVICE_IN_USE) return mic ? "Another app is using the microphone on its own (exclusive mode)." : "Another app is using that output on its own (exclusive mode).";
    if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        return mic ? "The microphone was unplugged or turned off." : "The output device was unplugged or turned off.";
    return Fmt("%s didn't start (error 0x%08lX).", mic ? "The microphone" : "The output", (unsigned long)hr);
}

struct Output {
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    UINT32 bufFrames = 0;
    std::string name;
    void Close() {
        if (client) client->Stop();
        Release(render);
        Release(client);
    }
};

HRESULT OpenOutput(IMMDeviceEnumerator* e, const std::string& id, Output* o) {
    IMMDevice* dev = nullptr;
    HRESULT hr = id.empty() ? e->GetDefaultAudioEndpoint(eRender, eConsole, &dev) : e->GetDevice(W(id).c_str(), &dev);
    if (FAILED(hr)) return hr;
    o->name = DeviceName(dev);
    hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&o->client);
    Release(dev);
    if (FAILED(hr)) return hr;
    WAVEFORMATEX wf{};
    wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    wf.nChannels = 2;
    wf.nSamplesPerSec = kRate;
    wf.wBitsPerSample = 32;
    wf.nBlockAlign = 8;
    wf.nAvgBytesPerSec = kRate * 8;
    hr = o->client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                               1000000 /* 100 ms of room */, 0, &wf, nullptr);
    if (FAILED(hr)) return hr;
    o->client->GetBufferSize(&o->bufFrames);
    hr = o->client->GetService(__uuidof(IAudioRenderClient), (void**)&o->render);
    if (FAILED(hr)) return hr;
    BYTE* p = nullptr;   // start with ~15 ms of silence queued, so the first packets have something to follow
    UINT32 pre = std::min<UINT32>(o->bufFrames, kRate * 15 / 1000);
    if (SUCCEEDED(o->render->GetBuffer(pre, &p))) o->render->ReleaseBuffer(pre, AUDCLNT_BUFFERFLAGS_SILENT);
    return o->client->Start();
}

// Queue frames on an output, keeping its queue between ~10 and ~60 ms.
HRESULT Feed(Output& o, const float* stereo, UINT32 frames) {
    UINT32 pad = 0;
    HRESULT hr = o.client->GetCurrentPadding(&pad);
    if (FAILED(hr)) return hr;
    const UINT32 low = kRate / 100, high = kRate * 60 / 1000;
    BYTE* p = nullptr;
    if (pad < low) {   // ran dry (this device's clock is faster): add a little silence first
        UINT32 add = std::min(low - pad, o.bufFrames - pad);
        if (add && SUCCEEDED(o.render->GetBuffer(add, &p))) o.render->ReleaseBuffer(add, AUDCLNT_BUFFERFLAGS_SILENT);
        pad += add;
    }
    if (pad >= high) return S_OK;   // too far behind (slower clock): skip this packet
    UINT32 n = std::min(frames, o.bufFrames - pad);
    if (!n) return S_OK;
    hr = o.render->GetBuffer(n, &p);
    if (FAILED(hr)) return hr;
    memcpy(p, stereo, n * 8);
    return o.render->ReleaseBuffer(n, 0);
}

void SetStatus(const std::function<void(VoiceStatus&)>& f) {
    {
        std::lock_guard<std::mutex> lk(g_m);
        f(g_status);
    }
    RequestRedraw();
}

void Run(Settings cfg) {
    ComInit com;
    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);   // reverb tails fade into tiny numbers that are slow on x86
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);

    IMMDeviceEnumerator* e = Enumerator();
    IAudioClient* cap = nullptr;
    IAudioCaptureClient* capture = nullptr;
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Output outs[2];
    int nOuts = 0;
    std::string err, micName;
    HRESULT hr = e ? S_OK : E_FAIL;

    // ---- microphone
    IMMDevice* dev = nullptr;
    if (SUCCEEDED(hr)) hr = cfg.voiceMic.empty() ? e->GetDefaultAudioEndpoint(eCapture, eConsole, &dev) : e->GetDevice(W(cfg.voiceMic).c_str(), &dev);
    if (SUCCEEDED(hr)) {
        micName = DeviceName(dev);
        hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cap);
    }
    Release(dev);
    if (SUCCEEDED(hr)) {
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        wf.nChannels = 1;
        wf.nSamplesPerSec = kRate;
        wf.wBitsPerSample = 32;
        wf.nBlockAlign = 4;
        wf.nAvgBytesPerSec = kRate * 4;
        hr = cap->Initialize(AUDCLNT_SHAREMODE_SHARED,
                             AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                             100000 /* 10 ms */, 0, &wf, nullptr);
    }
    if (SUCCEEDED(hr)) hr = cap->SetEventHandle(ready);
    if (SUCCEEDED(hr)) hr = cap->GetService(__uuidof(IAudioCaptureClient), (void**)&capture);
    if (FAILED(hr)) err = cfg.voiceMic.empty() && hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ? "No microphone found." : ExplainError(hr, true);

    // ---- outputs: "send to" (VB-CABLE unless something else was picked) and, with Hear myself, the headphones
    std::string sendId = cfg.voiceOut;
    if (sendId.empty())
        for (auto& s : List(eRender)) if (s.cable) { sendId = s.id; break; }
    std::string outName, monName;
    if (err.empty() && !sendId.empty()) {
        hr = OpenOutput(e, sendId, &outs[nOuts]);
        if (SUCCEEDED(hr)) outName = outs[nOuts++].name;
        else { outs[nOuts].Close(); err = ExplainError(hr, false); }
    }
    if (err.empty() && cfg.voiceMonitor && (cfg.voiceMonitorDev != sendId || sendId.empty())) {
        hr = OpenOutput(e, cfg.voiceMonitorDev, &outs[nOuts]);
        if (SUCCEEDED(hr)) monName = outs[nOuts++].name;
        else { outs[nOuts].Close(); err = ExplainError(hr, false); }
    } else if (cfg.voiceMonitor) {
        monName = outName;
    }
    if (err.empty()) hr = cap->Start();
    if (err.empty() && FAILED(hr)) err = ExplainError(hr, true);

    if (err.empty()) {
        Log("Voice Changer: on (mic \"%s\", to \"%s\"%s)", micName.c_str(), outName.empty() ? "nothing" : outName.c_str(),
            monName.empty() ? "" : (", hearing it on \"" + monName + "\"").c_str());
        SetStatus([&](VoiceStatus& s) {
            s.running = true;
            s.error.clear();
            s.mic = micName;
            s.out = outName;
            s.monitor = monName;
            s.latencyMs = 10 + 15 + 16 + 5;   // capture, render, the natural pitch engine, mixing
        });
        VoiceFx fx;
        fx.Init(kRate);
        int gen = -1;
        std::vector<float> mono, stereo;
        float level = 0;
        HANDLE waits[2] = {ready, g_stopEvent};
        while (!g_stop) {
            DWORD w = WaitForMultipleObjects(2, waits, FALSE, 500);
            if (g_stop || w == WAIT_OBJECT_0 + 1) break;
            if (gen != g_paramGen) {
                gen = g_paramGen;
                fx.SetParams(a_pitch, a_reverb, a_room, a_volume, a_formant, a_effect, a_bass, a_mid, a_treble);
            }
            for (;;) {
                UINT32 frames = 0, packet = 0;
                hr = capture->GetNextPacketSize(&packet);
                if (FAILED(hr) || !packet) break;
                BYTE* data = nullptr;
                DWORD flags = 0;
                hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (FAILED(hr)) break;
                mono.resize(frames);
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT) std::fill(mono.begin(), mono.end(), 0.f);
                else memcpy(mono.data(), data, frames * sizeof(float));
                capture->ReleaseBuffer(frames);
                float pk = 0;
                for (float s : mono) pk = std::max(pk, std::fabs(s));
                level = std::max(pk, level * 0.85f);   // meter falls back smoothly
                g_level = level;
                stereo.resize(frames * 2);
                fx.Process(mono.data(), stereo.data(), (int)frames);
                for (int i = 0; i < nOuts && SUCCEEDED(hr); i++) hr = Feed(outs[i], stereo.data(), frames);
            }
            if (FAILED(hr)) {
                err = hr == AUDCLNT_E_DEVICE_INVALIDATED ? std::string("A sound device was unplugged or turned off, so the Voice Changer stopped.")
                                                         : ExplainError(hr, false);
                break;
            }
        }
        Log("Voice Changer: off%s", err.empty() ? "" : (" (" + err + ")").c_str());
    } else {
        Log("Voice Changer: couldn't start: %s", err.c_str());
    }

    if (cap) cap->Stop();
    Release(capture);
    Release(cap);
    for (int i = 0; i < 2; i++) outs[i].Close();
    Release(e);
    CloseHandle(ready);
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    g_level = 0;
    SetStatus([&](VoiceStatus& s) {
        s.running = false;
        s.error = err;
    });
}

} // namespace

// ================================================================== public
std::vector<AudioDevice> ListMicrophones() {
    RefreshLists();
    std::lock_guard<std::mutex> lk(g_listM);
    return g_mics;
}
std::vector<AudioDevice> ListSpeakers() {
    RefreshLists();
    std::lock_guard<std::mutex> lk(g_listM);
    return g_speakers;
}

void VoiceStop() {
    std::thread t;
    {
        std::lock_guard<std::mutex> lk(g_m);
        if (!g_thread.joinable()) return;
        g_stop = true;
        if (g_stopEvent) SetEvent(g_stopEvent);
        t = std::move(g_thread);
    }
    t.join();
}

void VoiceStart() {
    VoiceStop();
    if (!g_stopEvent) g_stopEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ResetEvent(g_stopEvent);
    g_stop = false;
    LoadParams();
    Settings c = CfgSnapshot();
    std::lock_guard<std::mutex> lk(g_m);
    g_status.error.clear();
    g_thread = std::thread(Run, c);
}

void VoiceRestart() {
    bool running;
    {
        std::lock_guard<std::mutex> lk(g_m);
        running = g_thread.joinable() && g_status.running;
    }
    if (running) VoiceStart();
}

void VoiceParamsChanged() { LoadParams(); }

VoiceStatus GetVoiceStatus() {
    VoiceStatus s;
    {
        std::lock_guard<std::mutex> lk(g_m);
        s = g_status;
    }
    s.level = g_level;   // cableInstalled is filled in by the page from ListSpeakers()
    return s;
}

void StartVoiceAtLaunch() {
    if (CfgSnapshot().voiceOn) VoiceStart();
}

} // namespace sp

namespace sp {
void ApplyVoicePreset(int index) {
    const auto& ps = VoicePresets();
    if (index < 0 || index >= (int)ps.size()) return;
    const VoicePreset& p = ps[index];
    {
        std::lock_guard<std::recursive_mutex> lk(CfgMutex());
        Settings& c = Cfg();
        c.voicePitch = p.pitch;
        c.voiceReverb = p.reverb;
        c.voiceRoom = p.room;
        c.voiceFormant = p.formant;
        c.voiceEffect = p.effect;
        c.voiceBass = p.bass;
        c.voiceMid = p.mid;
        c.voiceTreble = p.treble;
        c.voicePreset = p.name;
        MarkSettingsDirty();
    }
    VoiceParamsChanged();
}

void VoiceHotkeyToggle() {
    bool on;
    {
        std::lock_guard<std::recursive_mutex> lk(CfgMutex());
        Settings& c = Cfg();
        c.voiceOn = !GetVoiceStatus().running;
        on = c.voiceOn;
        MarkSettingsDirty();
    }
    if (on) VoiceStart(); else VoiceStop();
}
} // namespace sp
