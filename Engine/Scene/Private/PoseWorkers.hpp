#pragma once

#include <algorithm>
#include <array>
#include <condition_variable>
#include <mutex>
#include <span>
#include <thread>

namespace LuxEngine {

template <typename Task> class PoseWorkers {
public:
    PoseWorkers() {
        const auto lanes = std::clamp(std::thread::hardware_concurrency() / 2, 1u, MaxLanes);
        for (unsigned i = 1; i < lanes; ++i) {
            try {
                workers_[i - 1] = std::thread([this] { Worker(); });
            } catch (const std::exception&) {
                break;
            }
        }
    }

    ~PoseWorkers() {
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_all();
        for (auto& worker : workers_)
            if (worker.joinable())
                worker.join();
    }

    void Run(std::span<Task*> tasks) {
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (!lock || busy_ || !workers_[0].joinable())
            return;
        busy_ = true;
        pending_ = tasks;
        ready_.notify_all();
        while (!pending_.empty())
            Consume(lock);
        done_.wait(lock, [this] { return active_ == 0; });
        pending_ = {};
        busy_ = false;
    }

private:
    void Consume(std::unique_lock<std::mutex>& lock) {
        auto* task = pending_.front();
        pending_ = pending_.subspan(1);
        ++active_;
        lock.unlock();
        task->Compute();
        lock.lock();
        if (--active_ == 0 && pending_.empty())
            done_.notify_one();
    }

    void Worker() {
        std::unique_lock lock(mutex_);
        for (;;) {
            ready_.wait(lock, [this] { return stopping_ || !pending_.empty(); });
            if (stopping_)
                return;
            Consume(lock);
        }
    }

    static constexpr unsigned MaxLanes = 6;
    std::array<std::thread, MaxLanes - 1> workers_;
    std::mutex mutex_;
    std::condition_variable ready_, done_;
    std::span<Task*> pending_;
    unsigned active_ = 0;
    bool busy_ = false, stopping_ = false;
};

} // namespace LuxEngine
