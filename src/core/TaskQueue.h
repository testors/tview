#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// Runs jobs on a fixed number of background threads in submission order. The destructor drops
// jobs that have not started and waits for running ones, so jobs may refer to the queue's owner
// as long as the owner destroys the queue first (or declares it last).
class TaskQueue {
public:
    explicit TaskQueue(int threads = 1) {
        for (int i = 0; i < std::max(1, threads); ++i) workers_.emplace_back([this] { run(); });
    }
    ~TaskQueue() { shutdown(); }
    TaskQueue(const TaskQueue &) = delete;
    TaskQueue &operator=(const TaskQueue &) = delete;

    void post(std::function<void()> job) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            jobs_.push_back(std::move(job));
        }
        wake_.notify_one();
    }
    // Drops jobs that have not started.
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        jobs_.clear();
    }
    // Whether no job is queued or running.
    bool idle() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return jobs_.empty() && running_ == 0;
    }
    // Drops queued jobs and waits for running ones; later posts are ignored.
    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_ && workers_.empty()) return;
            stopping_ = true;
            jobs_.clear();
        }
        wake_.notify_all();
        for (std::thread &worker : workers_)
            if (worker.joinable()) worker.join();
        workers_.clear();
    }

private:
    void run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
                if (stopping_ && jobs_.empty()) return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
                ++running_;
            }
            job();
            std::lock_guard<std::mutex> lock(mutex_);
            --running_;
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> jobs_;
    std::vector<std::thread> workers_;
    int running_ = 0;
    bool stopping_ = false;
};

// A flag a job checks to stop early; the owner flips it when the result is no longer wanted.
using CancelToken = std::shared_ptr<std::atomic<bool>>;
inline CancelToken makeToken() { return std::make_shared<std::atomic<bool>>(false); }
