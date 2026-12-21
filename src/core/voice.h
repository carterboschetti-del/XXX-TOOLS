// XXX-TOOLS - Voice Changer (Tools > Voice Changer).
//
// Changes your voice live: pitch (in semitones) and reverb (amount + room size).
// The microphone is read with WASAPI, run through VoiceFx and sent to an output device. Windows can't give an app
// its own microphone without a driver, so to use the changed voice in Discord or a game the output is a virtual
// cable (VB-CABLE, free from vb-audio.com): XXX-TOOLS plays into "CABLE Input" and the app picks "CABLE Output" as
// its microphone. "Hear myself" also plays it to your headphones.
#pragma once
#include "common.h"

namespace sp {

// ------------------------------------------------------------------ effects (platform-neutral)
// Character effects on top of pitch/formant (2.7.2).
enum VoiceEffect { VFX_NONE = 0, VFX_ROBOT, VFX_RADIO, VFX_ALIEN, VFX_PHONE, VFX_MEGAPHONE, VFX_WHISPER, VFX_COUNT };

struct VoicePreset {
    const char* name;
    const char* category;   // "Human", "Fun", "Monsters", "Devices", "Places"
    float pitch;    // semitones
    int reverb;     // 0-100
    int room;       // 0-100
    float formant;  // voice size: 1 = keep yours, below 1 = bigger/deeper body, above 1 = smaller (girl, kid)
    int effect;     // VoiceEffect
    int bass, mid, treble;   // 0-100, 50 = flat
    unsigned color; // circle colour on the voice grid (0xRRGGBB)
    const char* blurb;
};
const char* const kVoiceCategories[] = {"All", "Favorites", "Human", "Fun", "Monsters", "Devices", "Places"};
const std::vector<VoicePreset>& VoicePresets();
// Per-voice hotkeys kept as "Deep=vk,mods;Girl=vk,mods" (vk 0 = none).
bool VoiceKeyGet(const std::string& keys, const std::string& name, int& vk, int& mods);
std::string VoiceKeySet(const std::string& keys, const std::string& name, int vk, int mods);

// Low-latency pitch shifter: two read heads sweep through a ~50 ms delay line and cross-fade (sin^2 windows that
// always add up to 1), so there's no click where a head jumps back. About 25 ms of delay.
class PitchShifter {
public:
    void Init(int sampleRate);
    float Process(float x, float ratio);   // ratio 2 = an octave up, 0.5 = an octave down
private:
    std::vector<float> buf_;
    int mask_ = 0, w_ = 0;
    float win_ = 2400.f, d_ = 0.f;
};

// Natural-sounding pitch shifter (2.7.2). A phase vocoder (FFT 1024, 4x overlap) that moves the pitch but keeps the
// voice's spectral envelope (its formants, found by cepstral smoothing) where it was, so a lower or higher voice
// still sounds like a person instead of a robot or a chipmunk. The envelope can be scaled on its own (formant) to
// make the voice sound bigger or smaller. Delay: 768 samples (16 ms at 48 kHz).
class NaturalShifter {
public:
    void Init(int sampleRate);
    float Process(float x, float pitchRatio, float formantRatio);
    int Latency() const { return n_ - hop_; }
private:
    void Frame();
    int n_ = 1024, hop_ = 256, osamp_ = 4, rover_ = 0, lifter_ = 48;
    float pitch_ = 1, formant_ = 1, gain_ = 1;
    std::vector<float> inF_, outF_, accum_, win_, lastPh_, sumPh_, mag_, freq_, sMag_, sFreq_, logEnv_;
    std::vector<float> re_, im_, cre_, cim_;
};

// Freeverb-style reverb (8 damped comb filters + 4 all-pass filters per side, Jezar's public-domain design).
class Reverb {
public:
    void Init(int sampleRate);
    void SetRoom(float room01);                    // 0 small and dry .. 1 big and long
    void Process(float in, float* left, float* right);
private:
    struct Comb {
        std::vector<float> b;
        int i = 0;
        float store = 0;
    };
    struct Allpass {
        std::vector<float> b;
        int i = 0;
    };
    Comb combL_[8], combR_[8];
    Allpass apL_[4], apR_[4];
    float feedback_ = 0.84f, damp1_ = 0.2f, damp2_ = 0.8f;
};

// The whole chain: mono microphone in, interleaved stereo out.
class VoiceFx {
public:
    void Init(int sampleRate);
    void SetParams(float semitones, float reverb01, float room01, float volume, float formant = 1.f, int effect = 0,
                   int bass = 50, int mid = 50, int treble = 50);
    void Process(const float* in, float* outStereo, int frames);
private:
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        float Run(float x) {
            float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
    void Design();
    float Effect(float v);
    int rate_ = 48000, effect_ = 0, bass_ = 50, mid_ = 50, treble_ = 50;
    Biquad eq_[3], fxA_, fxB_;
    float phase_ = 0, phase2_ = 0, envW_ = 0;
    unsigned noise_ = 12345u;
    NaturalShifter pitch_;
    std::vector<float> dry_;   // the plain voice delayed like the shifted one, so cross-fades don't comb
    int dryW_ = 0;
    float formant_ = 1, formantNow_ = 1;
    float envIn_ = 0, envOut_ = 0, makeup_ = 1;
    Reverb reverb_;
    float semis_ = 0, ratio_ = 1, targetRatio_ = 1;
    float wet_ = 0, targetWet_ = 0, room_ = -1, volume_ = 1;
    float pitchMix_ = 0;   // 0 = dry voice, 1 = pitch-shifted (cross-faded, so turning pitch on/off doesn't click)
};

// ------------------------------------------------------------------ audio engine (Windows)
struct AudioDevice {
    std::string id;           // Windows endpoint id ("" never used)
    std::string name;         // e.g. "Microphone (USB Audio)"
    bool cable = false;       // VB-CABLE's "CABLE Input" (outputs) or "CABLE Output" (inputs)
    bool isDefault = false;
};
std::vector<AudioDevice> ListMicrophones();
std::vector<AudioDevice> ListSpeakers();

struct VoiceStatus {
    bool running = false;
    std::string error;        // why it stopped or couldn't start, in plain words
    float level = 0;          // microphone level 0-1 (for the meter)
    std::string mic, out, monitor;   // device names in use
    bool cableInstalled = false;   // not filled in by GetVoiceStatus (see ListSpeakers)
    int latencyMs = 0;
};

void VoiceStart();            // with the devices and effects in Cfg()
void VoiceStop();
void VoiceRestart();          // devices changed
void VoiceParamsChanged();    // pitch/reverb/volume changed (no restart needed)
VoiceStatus GetVoiceStatus();
void StartVoiceAtLaunch();
void ApplyVoicePreset(int index);   // sets Cfg() to that voice and applies it (UI and hotkeys)
void VoiceHotkeyToggle();          // on/off hotkey    // turns it back on if it was on when XXX-TOOLS closed

} // namespace sp
