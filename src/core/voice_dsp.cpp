// Voice Changer effects: pitch shifter + reverb (see core/voice.h). No Windows code here.
#include "voice.h"
#include <cmath>
#include <cstdio>
#include <algorithm>

namespace sp {

const std::vector<VoicePreset>& VoicePresets() {
    // name, category, pitch, reverb, room, formant, effect, bass, mid, treble, colour, blurb
    static const std::vector<VoicePreset> p = {
        {"Normal", "Human", 0.f, 0, 50, 1.f, VFX_NONE, 50, 50, 50, 0x6B7A8F, "Your own voice, clean."},
        {"Deep", "Human", -4.f, 4, 40, 0.86f, VFX_NONE, 62, 50, 45, 0x2F5FD0, "A lower, bigger voice that still sounds real."},
        {"Girl", "Human", 5.f, 0, 40, 1.17f, VFX_NONE, 42, 52, 58, 0xE0559B, "A higher, lighter voice with a smaller body."},
        {"Boy", "Human", 3.f, 0, 40, 1.10f, VFX_NONE, 45, 52, 55, 0x3BA3E0, "A younger-sounding voice."},
        {"Man", "Human", -2.f, 0, 40, 0.92f, VFX_NONE, 58, 50, 48, 0x4A6A8A, "A little older and fuller."},
        {"Squeaker", "Fun", 8.f, 0, 30, 1.28f, VFX_NONE, 35, 55, 62, 0xF2B70F, "The classic squeaky kid on the mic."},
        {"Chipmunk", "Fun", 12.f, 0, 30, 1.45f, VFX_NONE, 30, 55, 60, 0xE8892B, "Tiny and super fast-sounding."},
        {"Giant", "Fun", -8.f, 20, 80, 0.72f, VFX_NONE, 70, 48, 40, 0x7A5C3A, "Huge, slow and booming."},
        {"Alien", "Fun", 4.f, 12, 50, 1.2f, VFX_ALIEN, 45, 55, 60, 0x34C46A, "Warbly and from another planet."},
        {"Whisper", "Fun", 0.f, 10, 30, 1.f, VFX_WHISPER, 35, 50, 65, 0x9AA5B4, "A breathy, spooky whisper."},
        {"Monster", "Monsters", -9.f, 25, 75, 0.74f, VFX_NONE, 72, 48, 40, 0x7B2CBF, "A deep creature growl."},
        {"Demon", "Monsters", -7.f, 35, 90, 0.80f, VFX_ROBOT, 70, 50, 45, 0xC0262D, "Dark, doubled and echoing."},
        {"Robot", "Devices", 0.f, 8, 40, 1.f, VFX_ROBOT, 50, 55, 55, 0x8C9BAB, "Metallic and computer-like."},
        {"Radio", "Devices", 0.f, 0, 30, 1.f, VFX_RADIO, 30, 65, 40, 0xB08850, "Walkie-talkie squad comms."},
        {"Phone", "Devices", 0.f, 0, 30, 1.f, VFX_PHONE, 25, 62, 35, 0x5C6B7C, "Like you're calling in."},
        {"Megaphone", "Devices", 0.f, 10, 40, 1.f, VFX_MEGAPHONE, 30, 70, 55, 0xE0603A, "Loud announcer horn."},
        {"Cave", "Places", 0.f, 55, 85, 1.f, VFX_NONE, 55, 50, 45, 0x46505E, "Deep in a cave."},
        {"Arena", "Places", 0.f, 35, 100, 1.f, VFX_NONE, 52, 50, 52, 0x2E8B7A, "Booming across a stadium."},
        {"Bathroom", "Places", 0.f, 30, 25, 1.f, VFX_NONE, 50, 52, 56, 0x58B8C8, "Small tiled room."},
    };
    return p;
}

bool VoiceKeyGet(const std::string& keys, const std::string& name, int& vk, int& mods) {
    vk = mods = 0;
    size_t i = 0;
    while (i < keys.size()) {
        size_t e = keys.find(';', i);
        if (e == std::string::npos) e = keys.size();
        std::string item = keys.substr(i, e - i);
        size_t eq = item.find('=');
        if (eq != std::string::npos && item.substr(0, eq) == name) {
            if (sscanf(item.c_str() + eq + 1, "%d,%d", &vk, &mods) < 1) vk = 0;
            return vk != 0;
        }
        i = e + 1;
    }
    return false;
}

std::string VoiceKeySet(const std::string& keys, const std::string& name, int vk, int mods) {
    std::string out;
    size_t i = 0;
    while (i < keys.size()) {
        size_t e = keys.find(';', i);
        if (e == std::string::npos) e = keys.size();
        std::string item = keys.substr(i, e - i);
        size_t eq = item.find('=');
        if (!item.empty() && (eq == std::string::npos || item.substr(0, eq) != name)) out += (out.empty() ? "" : ";") + item;
        i = e + 1;
    }
    if (vk) out += (out.empty() ? "" : ";") + name + "=" + std::to_string(vk) + "," + std::to_string(mods);
    return out;
}

// ------------------------------------------------------------------ pitch
void PitchShifter::Init(int sampleRate) {
    win_ = std::max(256.f, sampleRate * 0.05f);   // 50 ms window
    int n = 1;
    while (n < (int)win_ * 2 + 8) n <<= 1;
    buf_.assign(n, 0.f);
    mask_ = n - 1;
    w_ = 0;
    d_ = 0;
}

float PitchShifter::Process(float x, float ratio) {
    buf_[w_ & mask_] = x;
    // The read heads move at `ratio` while writing moves at 1, so the delay changes by (1 - ratio) per sample.
    d_ += 1.f - ratio;
    while (d_ < 0) d_ += win_;
    while (d_ >= win_) d_ -= win_;
    float d2 = d_ + win_ * 0.5f;
    if (d2 >= win_) d2 -= win_;
    auto tap = [&](float d) {
        float pos = (float)w_ - d;
        int i = (int)std::floor(pos);
        float f = pos - (float)i;
        float a = buf_[i & mask_], b = buf_[(i + 1) & mask_];
        float s = std::sin(3.14159265f * d / win_);
        return (a + (b - a) * f) * s * s;   // silent where this head wraps around
    };
    float y = tap(d_) + tap(d2);
    w_++;
    return y;
}


// ------------------------------------------------------------------ natural pitch (phase vocoder + formants)
namespace {
const float kPi = 3.14159265358979f;
// In-place radix-2 FFT. inverse: no 1/n scaling.
void Fft(float* re, float* im, int n, bool inverse) {
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float a = 2 * kPi / len * (inverse ? 1 : -1);
        float wr = std::cos(a), wi = std::sin(a);
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int u = i + k, v = u + len / 2;
                float tr = re[v] * cr - im[v] * ci, ti = re[v] * ci + im[v] * cr;
                re[v] = re[u] - tr; im[v] = im[u] - ti;
                re[u] += tr; im[u] += ti;
                float nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = nr;
            }
        }
    }
}
inline float WrapPi(float x) {
    x = std::fmod(x + kPi, 2 * kPi);
    if (x < 0) x += 2 * kPi;
    return x - kPi;
}
}

void NaturalShifter::Init(int sampleRate) {
    n_ = sampleRate > 64000 ? 2048 : 1024;
    osamp_ = 4;
    hop_ = n_ / osamp_;
    lifter_ = std::max(16, (int)(sampleRate * 0.001f));   // keep quefrencies under 1 ms: the envelope, not the pitch
    for (auto* v : {&inF_, &outF_, &win_, &re_, &im_, &cre_, &cim_}) v->assign(n_, 0.f);
    accum_.assign(2 * n_, 0.f);
    for (auto* v : {&lastPh_, &sumPh_, &mag_, &freq_, &sMag_, &sFreq_, &logEnv_}) v->assign(n_ / 2 + 1, 0.f);
    for (int i = 0; i < n_; i++) win_[i] = 0.5f - 0.5f * std::cos(2 * kPi * i / n_);
    rover_ = Latency();
}

float NaturalShifter::Process(float x, float pitchRatio, float formantRatio) {
    pitch_ = pitchRatio;
    formant_ = formantRatio;
    inF_[rover_] = x;
    float y = outF_[rover_ - Latency()];
    if (++rover_ >= n_) {
        rover_ = Latency();
        Frame();
    }
    return y;
}

void NaturalShifter::Frame() {
    const int half = n_ / 2;
    const float expct = 2 * kPi * hop_ / n_;
    for (int i = 0; i < n_; i++) { re_[i] = inF_[i] * win_[i]; im_[i] = 0; }
    Fft(re_.data(), im_.data(), n_, false);
    // analysis: magnitude + true frequency (in bins) of every bin
    for (int k = 0; k <= half; k++) {
        float m = std::sqrt(re_[k] * re_[k] + im_[k] * im_[k]);
        float ph = std::atan2(im_[k], re_[k]);
        float d = WrapPi(ph - lastPh_[k] - k * expct);
        lastPh_[k] = ph;
        mag_[k] = m;
        freq_[k] = k + d * osamp_ / (2 * kPi);
    }
    // spectral envelope: low quefrencies of the log spectrum (cepstral smoothing)
    for (int k = 0; k < n_; k++) {
        int b = k <= half ? k : n_ - k;
        cre_[k] = std::log(mag_[b] + 1e-6f);
        cim_[k] = 0;
    }
    Fft(cre_.data(), cim_.data(), n_, true);
    for (int k = 0; k < n_; k++) {
        bool keep = k <= lifter_ || k >= n_ - lifter_;
        float g = keep ? 1.f / n_ : 0.f;
        cre_[k] *= g; cim_[k] *= g;
    }
    Fft(cre_.data(), cim_.data(), n_, false);
    for (int k = 0; k <= half; k++) logEnv_[k] = cre_[k];
    auto envAt = [&](float bin) {   // log envelope, linear between bins
        if (bin <= 0) return logEnv_[0];
        if (bin >= half) return logEnv_[half] - 3.f;   // nothing up there: keep it quiet
        int i = (int)bin;
        float f = bin - i;
        return logEnv_[i] + (logEnv_[i + 1] - logEnv_[i]) * f;
    };
    // move the fine structure (the pitch), then put the envelope back where it was (scaled by formant_)
    std::fill(sMag_.begin(), sMag_.end(), 0.f);
    std::fill(sFreq_.begin(), sFreq_.end(), 0.f);
    for (int k = 0; k <= half; k++) {
        int j = (int)(k * pitch_ + 0.5f);
        if (j > half) break;
        float flat = mag_[k] / std::exp(logEnv_[k]);
        sMag_[j] += flat;
        sFreq_[j] = freq_[k] * pitch_;
    }
    for (int j = 0; j <= half; j++) {
        float m = sMag_[j] * std::exp(envAt(j / formant_));
        sumPh_[j] = WrapPi(sumPh_[j] + (sFreq_[j] - j) * 2 * kPi / osamp_ + j * expct);
        re_[j] = m * std::cos(sumPh_[j]);
        im_[j] = m * std::sin(sumPh_[j]);
    }
    for (int j = half + 1; j < n_; j++) { re_[j] = re_[n_ - j]; im_[j] = -im_[n_ - j]; }
    Fft(re_.data(), im_.data(), n_, true);
    const float scale = 1.f / (n_ * osamp_ * 0.375f);   // Hann^2 overlap-add at 4x sums to 1.5 = 4 * 0.375
    for (int i = 0; i < n_; i++) accum_[i] += win_[i] * re_[i] * scale;
    for (int i = 0; i < hop_; i++) outF_[i] = accum_[i];
    std::copy(accum_.begin() + hop_, accum_.begin() + hop_ + n_, accum_.begin());
    for (int i = 0; i < Latency(); i++) inF_[i] = inF_[i + hop_];
}

// ------------------------------------------------------------------ reverb
namespace {
const int kComb[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};   // at 44.1 kHz
const int kAllpass[4] = {556, 441, 341, 225};
const int kSpread = 23;
}

void Reverb::Init(int sampleRate) {
    float k = sampleRate / 44100.f;
    for (int i = 0; i < 8; i++) {
        combL_[i] = Comb();
        combR_[i] = Comb();
        combL_[i].b.assign(std::max(1, (int)(kComb[i] * k)), 0.f);
        combR_[i].b.assign(std::max(1, (int)((kComb[i] + kSpread) * k)), 0.f);
    }
    for (int i = 0; i < 4; i++) {
        apL_[i] = Allpass();
        apR_[i] = Allpass();
        apL_[i].b.assign(std::max(1, (int)(kAllpass[i] * k)), 0.f);
        apR_[i].b.assign(std::max(1, (int)((kAllpass[i] + kSpread) * k)), 0.f);
    }
    SetRoom(0.5f);
}

void Reverb::SetRoom(float room01) {
    room01 = std::max(0.f, std::min(1.f, room01));
    feedback_ = room01 * 0.24f + 0.7f;   // 0.70 .. 0.94 (longest tail ~3 s: longer just smears speech)
    float damp = 0.5f - 0.25f * room01;   // bigger rooms ring brighter
    damp1_ = damp * 0.4f;
    damp2_ = 1.f - damp1_;
}

void Reverb::Process(float in, float* left, float* right) {
    float x = in * 0.015f;   // Freeverb's fixed input gain
    float l = 0, r = 0;
    for (int i = 0; i < 8; i++) {
        Comb& c = combL_[i];
        float o = c.b[c.i];
        c.store = o * damp2_ + c.store * damp1_;
        c.b[c.i] = x + c.store * feedback_;
        if (++c.i >= (int)c.b.size()) c.i = 0;
        l += o;
        Comb& d = combR_[i];
        float o2 = d.b[d.i];
        d.store = o2 * damp2_ + d.store * damp1_;
        d.b[d.i] = x + d.store * feedback_;
        if (++d.i >= (int)d.b.size()) d.i = 0;
        r += o2;
    }
    for (int i = 0; i < 4; i++) {
        Allpass& a = apL_[i];
        float bo = a.b[a.i];
        a.b[a.i] = l + bo * 0.5f;
        l = bo - l;
        if (++a.i >= (int)a.b.size()) a.i = 0;
        Allpass& b = apR_[i];
        float bo2 = b.b[b.i];
        b.b[b.i] = r + bo2 * 0.5f;
        r = bo2 - r;
        if (++b.i >= (int)b.b.size()) b.i = 0;
    }
    *left = l;
    *right = r;
}


// ------------------------------------------------------------------ EQ + character effects
namespace {
// RBJ cookbook filters
void Peak(float* c, float rate, float f, float q, float db) {
    float A = std::pow(10.f, db / 40.f), w = 2 * 3.14159265f * f / rate, al = std::sin(w) / (2 * q), cs = std::cos(w);
    float a0 = 1 + al / A;
    c[0] = (1 + al * A) / a0; c[1] = -2 * cs / a0; c[2] = (1 - al * A) / a0; c[3] = -2 * cs / a0; c[4] = (1 - al / A) / a0;
}
void Shelf(float* c, float rate, float f, float db, bool high) {
    float A = std::pow(10.f, db / 40.f), w = 2 * 3.14159265f * f / rate, cs = std::cos(w);
    float al = std::sin(w) / 2 * std::sqrt(2.f), sa = 2 * std::sqrt(A) * al;
    float s = high ? -1.f : 1.f;
    float b0 = A * ((A + 1) - s * (A - 1) * cs + sa), b1 = 2 * s * A * ((A - 1) - s * (A + 1) * cs),
          b2 = A * ((A + 1) - s * (A - 1) * cs - sa), a0 = (A + 1) + s * (A - 1) * cs + sa,
          a1 = -2 * s * ((A - 1) + s * (A + 1) * cs), a2 = (A + 1) + s * (A - 1) * cs - sa;
    c[0] = b0 / a0; c[1] = b1 / a0; c[2] = b2 / a0; c[3] = a1 / a0; c[4] = a2 / a0;
}
void Band(float* c, float rate, float f, float q) {   // band-pass, 0 dB peak
    float w = 2 * 3.14159265f * f / rate, al = std::sin(w) / (2 * q), a0 = 1 + al;
    c[0] = al / a0; c[1] = 0; c[2] = -al / a0; c[3] = -2 * std::cos(w) / a0; c[4] = (1 - al) / a0;
}
template <class B> void Set(B& b, const float* c) { b.b0 = c[0]; b.b1 = c[1]; b.b2 = c[2]; b.a1 = c[3]; b.a2 = c[4]; }
inline float Db(int v) { return (v - 50) * 0.24f; }   // 0..100 -> -12..+12 dB
}

void VoiceFx::Design() {
    float c[5];
    Shelf(c, (float)rate_, 180.f, Db(bass_), false); Set(eq_[0], c);
    Peak(c, (float)rate_, 1200.f, 0.8f, Db(mid_)); Set(eq_[1], c);
    Shelf(c, (float)rate_, 4500.f, Db(treble_), true); Set(eq_[2], c);
    switch (effect_) {
    case VFX_RADIO: Band(c, (float)rate_, 1600.f, 0.9f); Set(fxA_, c); Band(c, (float)rate_, 1600.f, 0.9f); Set(fxB_, c); break;
    case VFX_PHONE: Band(c, (float)rate_, 1100.f, 0.7f); Set(fxA_, c); Band(c, (float)rate_, 1100.f, 0.7f); Set(fxB_, c); break;
    case VFX_MEGAPHONE: Band(c, (float)rate_, 1800.f, 1.2f); Set(fxA_, c); Peak(c, (float)rate_, 3000.f, 1.f, 6.f); Set(fxB_, c); break;
    case VFX_WHISPER: Shelf(c, (float)rate_, 1500.f, 9.f, true); Set(fxA_, c); Shelf(c, (float)rate_, 300.f, -12.f, false); Set(fxB_, c); break;
    default: break;
    }
}

float VoiceFx::Effect(float v) {
    const float tau = 6.2831853f;
    switch (effect_) {
    case VFX_ROBOT: {   // ring modulator: metallic, a bit doubled
        phase_ += 80.f / rate_; if (phase_ >= 1) phase_ -= 1;
        return 0.35f * v + 0.9f * v * std::sin(tau * phase_);
    }
    case VFX_ALIEN: {   // slow wobble of a fast ring mod
        phase2_ += 5.f / rate_; if (phase2_ >= 1) phase2_ -= 1;
        phase_ += (420.f + 120.f * std::sin(tau * phase2_)) / rate_; if (phase_ >= 1) phase_ -= 1;
        return 0.55f * v + 0.6f * v * std::sin(tau * phase_);
    }
    case VFX_RADIO: {
        float y = fxB_.Run(fxA_.Run(v)) * 2.2f;
        y = std::tanh(y * 2.5f) * 0.55f;   // a bit of crunch
        noise_ = noise_ * 1664525u + 1013904223u;
        return y + ((float)noise_ / 4294967296.f - 0.5f) * 0.004f;
    }
    case VFX_PHONE: return std::tanh(fxB_.Run(fxA_.Run(v)) * 3.f) * 0.5f;
    case VFX_MEGAPHONE: return std::tanh(fxB_.Run(fxA_.Run(v)) * 4.f) * 0.5f;
    case VFX_WHISPER: {   // keep the shape of the voice, swap the buzz for breath
        noise_ = noise_ * 1664525u + 1013904223u;
        float n = (float)noise_ / 4294967296.f - 0.5f;
        envW_ += (std::fabs(v) - envW_) * 0.004f;
        return fxB_.Run(fxA_.Run(n * envW_ * 3.f + v * 0.08f));
    }
    default: return v;
    }
}

// ------------------------------------------------------------------ chain
void VoiceFx::Init(int sampleRate) {
    rate_ = sampleRate;
    Design();
    pitch_.Init(sampleRate);
    dry_.assign(pitch_.Latency() + 1, 0.f);
    dryW_ = 0;
    reverb_.Init(sampleRate);
    room_ = -1;
}

void VoiceFx::SetParams(float semitones, float reverb01, float room01, float volume, float formant, int effect, int bass,
                        int mid, int treble) {
    effect = (effect >= 0 && effect < VFX_COUNT) ? effect : 0;
    auto cl = [](int v) { return std::max(0, std::min(100, v)); };
    if (effect != effect_ || cl(bass) != bass_ || cl(mid) != mid_ || cl(treble) != treble_) {
        bool newFx = effect != effect_;
        effect_ = effect; bass_ = cl(bass); mid_ = cl(mid); treble_ = cl(treble);
        Biquad keep[3] = {eq_[0], eq_[1], eq_[2]};
        Design();
        for (int i = 0; i < 3; i++) { eq_[i].z1 = keep[i].z1; eq_[i].z2 = keep[i].z2; }   // no click when a slider moves
        if (newFx) { fxA_.z1 = fxA_.z2 = fxB_.z1 = fxB_.z2 = 0; }
    }
    formant_ = std::max(0.6f, std::min(1.6f, formant));
    semis_ = std::max(-12.f, std::min(12.f, semitones));
    targetRatio_ = std::pow(2.f, semis_ / 12.f);
    targetWet_ = std::max(0.f, std::min(1.f, reverb01));
    if (std::fabs(room01 - room_) > 1e-4f) {
        room_ = room01;
        reverb_.SetRoom(room01);
    }
    volume_ = std::max(0.f, std::min(2.f, volume));
}

static inline float SoftLimit(float x) {
    // untouched below 0.8, then eases into 1.0 instead of clipping
    float a = std::fabs(x);
    if (a <= 0.8f) return x;
    float y = 0.8f + 0.2f * std::tanh((a - 0.8f) / 0.2f);
    return x < 0 ? -y : y;
}

void VoiceFx::Process(const float* in, float* out, int frames) {
    float wantMix = (std::fabs(semis_) >= 0.05f || std::fabs(formant_ - 1.f) >= 0.005f) ? 1.f : 0.f;
    if (wantMix > 0 && pitchMix_ < 0.001f) formantNow_ = formant_;
    if (wantMix > 0 && pitchMix_ < 0.001f) ratio_ = targetRatio_;   // start at the new pitch, not a glide from 1
    for (int n = 0; n < frames; n++) {
        ratio_ += (targetRatio_ - ratio_) * 0.002f;   // glide when the slider moves (~10 ms)
        wet_ += (targetWet_ - wet_) * 0.002f;
        pitchMix_ += (wantMix - pitchMix_) * 0.002f;
        formantNow_ += (formant_ - formantNow_) * 0.002f;
        float x = in[n];
        float shifted = pitch_.Process(x, ratio_, formantNow_);   // always running, so its buffers are current
        // keep the changed voice as loud as the real one (slow followers, ~0.3 s, so speech isn't pumped)
        envIn_ += (x * x - envIn_) * 0.0001f;
        envOut_ += (shifted * shifted - envOut_) * 0.0001f;
        float want = envOut_ > 1e-9f ? std::sqrt(envIn_ / envOut_) : 1.f;
        want = std::max(0.7f, std::min(2.5f, want));
        makeup_ += (want - makeup_) * 0.0005f;
        shifted *= makeup_;
        // the plain voice, delayed as much as the shifted one
        int dn = (int)dry_.size();
        dry_[dryW_] = in[n];
        x = dry_[(dryW_ + 1) % dn];
        dryW_ = (dryW_ + 1) % dn;
        float v = x + (shifted - x) * pitchMix_;
        v = Effect(v);
        if (bass_ != 50 || mid_ != 50 || treble_ != 50) v = eq_[2].Run(eq_[1].Run(eq_[0].Run(v)));
        float rl = 0, rr = 0;
        reverb_.Process(v, &rl, &rr);   // always run, so turning reverb up has a tail ready
        float dry = 1.f - 0.4f * wet_;
        float wet = wet_ * 1.2f;
        out[2 * n] = SoftLimit((v * dry + rl * wet) * volume_);
        out[2 * n + 1] = SoftLimit((v * dry + rr * wet) * volume_);
    }
}

} // namespace sp
