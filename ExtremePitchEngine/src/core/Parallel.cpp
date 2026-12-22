#include "core/Parallel.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace epe {
namespace {

thread_local bool insideLoop = false;

class Pool {
public:
    Pool() {
        const unsigned n = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
        for (unsigned i = 1; i < n; ++i) threads_.emplace_back([this] { serve(); });
    }
    ~Pool() {
        { std::lock_guard<std::mutex> l(m_); quit_ = true; }
        wake_.notify_all();
        for (auto &t : threads_) t.join();
    }
    unsigned size() const { return unsigned(threads_.size()) + 1; }

    void run(std::size_t count, std::size_t chunk, const std::function<void(std::size_t, std::size_t)> &body) {
        std::lock_guard<std::mutex> oneLoopAtATime(caller_);
        {
            std::lock_guard<std::mutex> l(m_);
            body_ = &body; count_ = count; chunk_ = chunk; next_ = 0; error_ = nullptr;
            busy_ = unsigned(threads_.size()); ++job_;
        }
        wake_.notify_all();
        work();
        std::unique_lock<std::mutex> l(m_);
        idle_.wait(l, [this] { return busy_ == 0; });
        body_ = nullptr;
        if (error_) std::rethrow_exception(error_);
    }

private:
    void work() {
        insideLoop = true;
        try {
            for (std::size_t a; (a = next_.fetch_add(chunk_)) < count_;) (*body_)(a, std::min(count_, a + chunk_));
        } catch (...) {
            next_ = count_;
            std::lock_guard<std::mutex> l(m_);
            if (!error_) error_ = std::current_exception();
        }
        insideLoop = false;
    }
    void serve() {
        unsigned long seen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> l(m_);
                wake_.wait(l, [&] { return quit_ || job_ != seen; });
                if (quit_) return;
                seen = job_;
            }
            work();
            std::lock_guard<std::mutex> l(m_);
            if (--busy_ == 0) idle_.notify_one();
        }
    }
    std::vector<std::thread> threads_;
    std::mutex caller_, m_;
    std::condition_variable wake_, idle_;
    const std::function<void(std::size_t, std::size_t)> *body_ = nullptr;
    std::size_t count_ = 0, chunk_ = 1;
    std::atomic<std::size_t> next_{0};
    std::exception_ptr error_;
    unsigned busy_ = 0;
    unsigned long job_ = 0;
    bool quit_ = false;
};

Pool &pool() { static Pool p; return p; }

} // namespace

unsigned parallelWorkers() { return pool().size(); }

void parallelFor(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)> &body) {
    if (count == 0) return;
    grain = std::max<std::size_t>(1, grain);
    if (insideLoop || count <= grain || pool().size() == 1) { body(0, count); return; }
    pool().run(count, std::max(grain, count / (std::size_t(pool().size()) * 4)), body);
}

} // namespace epe
