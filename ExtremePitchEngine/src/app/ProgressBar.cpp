#include "app/ProgressBar.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ostream>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace epe {

std::string duration(double seconds) {
    const long s = long(std::max(0.0, std::ceil(seconds)));
    char t[40];
    if (s < 60) std::snprintf(t, sizeof t, "%ld s", s);
    else std::snprintf(t, sizeof t, "%ld min %02ld s", s / 60, s % 60);
    return t;
}

void setWindowTitle(const std::string &utf8) {
#ifdef _WIN32
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    std::wstring w(std::size_t(std::max(1, n)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), n);
    SetConsoleTitleW(w.c_str());
#else
    (void)utf8;
#endif
}

bool outputIsWindow() {
#ifdef _WIN32
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(fileno(stdout)) != 0;
#endif
}

ProgressBar::ProgressBar(std::ostream &out, bool visible, std::string label) : out_(out), visible_(visible), label_(std::move(label)) {
    if (!visible_) return;
    draw(false);
    thread_ = std::thread([this] {           // redraws on its own, so the clock keeps moving during a long stage
        std::unique_lock<std::mutex> lock(mutex_);
        while (!wake_.wait_for(lock, std::chrono::milliseconds(250), [this] { return stop_; })) draw(false);
    });
}

ProgressBar::~ProgressBar() {
    if (!thread_.joinable()) return;
    { std::lock_guard<std::mutex> lock(mutex_); stop_ = true; }
    wake_.notify_all();
    thread_.join();
    out_ << "\n" << std::flush;
}

void ProgressBar::set(double f) {
    double now = fraction_.load();
    f = std::clamp(f, 0.0, 1.0);
    while (f > now && !fraction_.compare_exchange_weak(now, f)) {}
}

void ProgressBar::finish() {
    if (!thread_.joinable()) return;
    { std::lock_guard<std::mutex> lock(mutex_); stop_ = true; }
    wake_.notify_all();
    thread_.join();
    fraction_ = 1.0;
    draw(true);
    out_ << "\n" << std::flush;
}

void ProgressBar::draw(bool last) {
    constexpr int CELLS = 30;
    const double f = last ? 1.0 : std::min(0.99, fraction_.load());     // 100 % only when the file is written
    const double spent = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count();
    const int full = int(f * CELLS), percent = int(f * 100);
    std::string line = "  [";
    for (int i = 0; i < CELLS; ++i) line += i < full ? '#' : i == full && !last ? "|/-\\"[ticks_ % 4] : '.';
    ++ticks_;
    char t[16];
    std::snprintf(t, sizeof t, "] %3d%%  ", percent);
    line += t;
    if (last) line += "finished in " + duration(spent);
    else {
        line += duration(std::floor(spent));
        if (spent > 2 && f > 0.03) line += ", about " + duration(spent * (1 - f) / f) + " left";
    }
    const std::size_t w = line.size();
    if (w < width_) line.append(width_ - w, ' ');
    width_ = w;
    out_ << "\r" << line << std::flush;
    setWindowTitle(last ? "FINISHED - " + label_ : std::to_string(percent) + "% - " + label_);
}

} // namespace epe
