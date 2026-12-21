// Portable helpers (formatting, logging ring, jobs, toasts).
#include "common.h"
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <deque>
#include <thread>
#include <algorithm>

namespace sp {

std::string Fmt(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char stackBuf[512];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(stackBuf, sizeof(stackBuf), fmt, ap);
    va_end(ap);
    if (n < 0) { va_end(ap2); return std::string(); }
    if (n < (int)sizeof(stackBuf)) { va_end(ap2); return std::string(stackBuf, (size_t)n); }
    std::string out((size_t)n + 1, '\0');
    vsnprintf(&out[0], out.size(), fmt, ap2);
    va_end(ap2);
    out.resize((size_t)n);
    return out;
}

std::string FormatBytes(uint64_t b) {
    const double kb = 1024.0, mb = kb * 1024.0, gb = mb * 1024.0, tb = gb * 1024.0;
    double d = (double)b;
    if (d >= tb) return Fmt("%.2f TB", d / tb);
    if (d >= gb) return Fmt("%.1f GB", d / gb);
    if (d >= mb) return Fmt("%.0f MB", d / mb);
    if (d >= kb) return Fmt("%.0f KB", d / kb);
    return Fmt("%llu bytes", (unsigned long long)b);
}

std::string FormatMhz(int mhz) {
    if (mhz <= 0) return "?";
    if (mhz >= 1000) return Fmt("%.2f GHz", mhz / 1000.0);
    return Fmt("%d MHz", mhz);
}

std::string ToLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
bool IEquals(const std::string& a, const std::string& b) { return ToLower(a) == ToLower(b); }
bool IContains(const std::string& hay, const std::string& needle) {
    return ToLower(hay).find(ToLower(needle)) != std::string::npos;
}
bool IStartsWith(const std::string& s, const std::string& prefix) {
    if (prefix.size() > s.size()) return false;
    return ToLower(s.substr(0, prefix.size())) == ToLower(prefix);
}
std::string Trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) a++;
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) { out.push_back(cur); cur.clear(); }
        else cur.push_back(c);
    }
    out.push_back(cur);
    return out;
}
std::string Join(const std::vector<std::string>& v, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < v.size(); i++) { if (i) out += sep; out += v[i]; }
    return out;
}

// ------------------------------------------------------------------ log
static std::mutex g_logMutex;
static std::deque<std::string> g_log;

void Log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::string line = ClockTime(UnixNow()) + "  " + buf;
    {
        std::lock_guard<std::mutex> lk(g_logMutex);
        g_log.push_back(line);
        while (g_log.size() > 2000) g_log.pop_front();
    }
    AppendLogLine(line);
}

std::vector<std::string> LogLines(size_t maxLines) {
    std::lock_guard<std::mutex> lk(g_logMutex);
    size_t start = g_log.size() > maxLines ? g_log.size() - maxLines : 0;
    return std::vector<std::string>(g_log.begin() + (long)start, g_log.end());
}

// ------------------------------------------------------------------ jobs
bool Job::Start(std::function<void(Job&)> fn) {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) return false;
    finished_.store(false);
    cancel_.store(false);
    ok_.store(true);
    progress_.store(-1.f);
    {
        std::lock_guard<std::mutex> lk(m_);
        status_.clear();
        lines_.clear();
    }
    std::thread([this, fn]() {
        fn(*this);
        finished_.store(true);
        running_.store(false);
        RequestRedraw();
    }).detach();
    RequestRedraw();
    return true;
}
void Job::SetStatus(const std::string& s) {
    { std::lock_guard<std::mutex> lk(m_); status_ = s; }
    RequestRedraw();
}
std::string Job::Status() const { std::lock_guard<std::mutex> lk(m_); return status_; }
void Job::AddLine(const std::string& s) {
    { std::lock_guard<std::mutex> lk(m_); lines_.push_back(s); }
    RequestRedraw();
}
std::vector<std::string> Job::Lines() const { std::lock_guard<std::mutex> lk(m_); return lines_; }

// ------------------------------------------------------------------ toasts
static std::mutex g_toastMutex;
static std::vector<ToastMsg> g_toasts;

void Toast(Severity s, const std::string& text) {
    {
        std::lock_guard<std::mutex> lk(g_toastMutex);
        g_toasts.push_back({s, text, NowSeconds()});
        if (g_toasts.size() > 4) g_toasts.erase(g_toasts.begin());
    }
    RequestRedraw();
}

std::vector<ToastMsg> ActiveToasts() {
    std::lock_guard<std::mutex> lk(g_toastMutex);
    double now = NowSeconds();
    g_toasts.erase(std::remove_if(g_toasts.begin(), g_toasts.end(),
                                  [&](const ToastMsg& t) { return now - t.born > 5.0; }),
                   g_toasts.end());
    return g_toasts;
}

// ---------------------------------------------------------------- app picture
static const unsigned char kLogoRgba128[] = {
#include "../../res/logo_rgba.inc"
};

// Shrinks the 128x128 picture with exact area averaging, so it stays sharp at the size it's shown.
std::vector<unsigned char> LogoPixels(int size) {
    const int sw = 128;
    if (size <= 0) size = 1;
    if (size > sw) size = sw;
    double scale = (double)sw / size;
    // horizontal pass: sw x sw -> size x sw
    std::vector<double> tmp((size_t)size * sw * 4, 0.0);
    for (int y = 0; y < sw; y++)
        for (int x = 0; x < size; x++) {
            double a = x * scale, b = (x + 1) * scale, acc[4] = {0, 0, 0, 0};
            for (int i = (int)a; i < (int)std::ceil(b) && i < sw; i++) {
                double w = std::min(b, (double)i + 1) - std::max(a, (double)i);
                if (w <= 0) continue;
                for (int c = 0; c < 4; c++) acc[c] += w * kLogoRgba128[((size_t)y * sw + i) * 4 + c];
            }
            for (int c = 0; c < 4; c++) tmp[((size_t)y * size + x) * 4 + c] = acc[c] / scale;
        }
    // vertical pass: size x sw -> size x size
    std::vector<unsigned char> out((size_t)size * size * 4);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            double a = y * scale, b = (y + 1) * scale, acc[4] = {0, 0, 0, 0};
            for (int j = (int)a; j < (int)std::ceil(b) && j < sw; j++) {
                double w = std::min(b, (double)j + 1) - std::max(a, (double)j);
                if (w <= 0) continue;
                for (int c = 0; c < 4; c++) acc[c] += w * tmp[((size_t)j * size + x) * 4 + c];
            }
            for (int c = 0; c < 4; c++) {
                double v = acc[c] / scale + 0.5;
                out[((size_t)y * size + x) * 4 + c] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
            }
        }
    return out;
}

} // namespace sp
