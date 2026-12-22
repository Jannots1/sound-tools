#pragma once
// One line that stays alive while a file is processed: bar, percentage, time elapsed and time left.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iosfwd>
#include <mutex>
#include <string>
#include <thread>

namespace epe {

class ProgressBar {
public:
    // label: shown in the window title (Windows), next to the percentage.
    ProgressBar(std::ostream &out, bool visible, std::string label);
    ~ProgressBar();                          // stops without claiming success (an error, for example)
    void set(double fraction);               // thread safe; never goes back
    void finish();                           // 100 %, and the time it took

private:
    void draw(bool last);
    std::ostream &out_;
    bool visible_, stop_ = false;
    std::string label_;
    std::atomic<double> fraction_{0.0};
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::size_t width_ = 0;
    int ticks_ = 0;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
};

std::string duration(double seconds);        // "8 s", "2 min 05 s"
void setWindowTitle(const std::string &utf8);
bool outputIsWindow();                       // false when the output goes to a file or another program

} // namespace epe
