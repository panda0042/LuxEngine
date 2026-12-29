#pragma once

#include <algorithm>
#include <array>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>

namespace Cove {

class RowJobs {
public:
    explicit RowJobs(unsigned lanes = std::thread::hardware_concurrency() / 2) {
        for (unsigned i = 1; i < std::min(lanes, MaxLanes); ++i) {
            try {
                workers_[i - 1] = std::thread([this] {
                    std::unique_lock lock(mutex_);
                    for (;;) {
                        ready_.wait(lock, [this] { return stopping_ || next_ < end_; });
                        if (stopping_)
                            return;
                        Process(lock);
                    }
                });
            } catch (const std::exception&) {
                break;
            }
        }
    }

    ~RowJobs() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_all();
        for (auto& worker : workers_)
            if (worker.joinable())
                worker.join();
    }

    void Run(int first, int end, const std::function<void(int, int)>& work) {
        if (first >= end)
            return;
        if (end - first < 32 || !workers_.front().joinable()) {
            work(first, end);
            return;
        }
        std::unique_lock lock(mutex_);
        task_ = &work;
        error_ = nullptr;
        next_ = first;
        end_ = end;
        ready_.notify_all();
        Process(lock);
        done_.wait(lock, [&] { return running_ == 0; });
        task_ = nullptr;
        if (error_)
            std::rethrow_exception(error_);
    }

private:
    void Process(std::unique_lock<std::mutex>& lock) {
        ++running_;
        while (next_ < end_) {
            const int start = next_;
            const int stop = next_ = std::min(end_, start + 12);
            lock.unlock();
            try {
                (*task_)(start, stop);
            } catch (...) {
                lock.lock();
                if (!error_)
                    error_ = std::current_exception();
                next_ = end_;
                break;
            }
            lock.lock();
        }
        if (--running_ == 0)
            done_.notify_one();
    }

    static constexpr unsigned MaxLanes = 4;
    std::mutex mutex_;
    std::condition_variable ready_, done_;
    bool stopping_ = false;
    int next_ = 0, end_ = 0, running_ = 0;
    const std::function<void(int, int)>* task_ = nullptr;
    std::exception_ptr error_;
    std::array<std::thread, MaxLanes - 1> workers_;
};

} // namespace Cove
