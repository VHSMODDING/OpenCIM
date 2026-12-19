// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Parallel.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace ocim {
namespace {

class Pool {
public:
    Pool() {
        const unsigned cores = std::thread::hardware_concurrency();
        const unsigned count = cores > 1 ? std::min(cores - 1, 6u) : 0u;
        for (unsigned i = 0; i < count; ++i) threads_.emplace_back([this] { loop(); });
    }
    ~Pool() {
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : threads_) t.join();
    }
    std::size_t helpers() const { return threads_.size(); }

    void run(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& work) {
        const std::lock_guard caller(running_); // one loop at a time
        {
            const std::lock_guard lock(mutex_);
            work_ = &work;
            count_ = count;
            grain_ = grain;
            next_.store(0);
            busy_ = threads_.size();
            ++generation_;
        }
        wake_.notify_all();
        pieces();
        std::unique_lock lock(mutex_);
        done_.wait(lock, [&] { return busy_ == 0; });
        work_ = nullptr;
    }

private:
    void pieces() {
        for (;;) {
            const std::size_t begin = next_.fetch_add(grain_);
            if (begin >= count_) return;
            (*work_)(begin, std::min(count_, begin + grain_));
        }
    }
    void loop() {
        std::uint64_t seen = 0;
        for (;;) {
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || generation_ != seen; });
                if (stopping_) return;
                seen = generation_;
            }
            pieces();
            const std::lock_guard lock(mutex_);
            if (--busy_ == 0) done_.notify_one();
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_, running_;
    std::condition_variable wake_, done_;
    const std::function<void(std::size_t, std::size_t)>* work_ = nullptr;
    std::size_t count_ = 0, grain_ = 1, busy_ = 0;
    std::atomic<std::size_t> next_{0};
    std::uint64_t generation_ = 0;
    bool stopping_ = false;
};

Pool& pool() {
    static Pool p;
    return p;
}

} // namespace

struct Batch::State {
    std::function<void(std::size_t)> work;
    std::size_t count = 0;
    std::atomic<std::size_t> next{0};
    std::size_t left = 0; // guarded by the queue's mutex
    /// Works on items until none are left to take; true if it did the last.
    bool help(std::mutex& mutex) {
        bool last = false;
        for (std::size_t i = next.fetch_add(1); i < count; i = next.fetch_add(1)) {
            work(i);
            const std::lock_guard lock(mutex);
            last = --left == 0;
        }
        return last;
    }
};

namespace {

class Queue {
public:
    Queue() {
        const unsigned cores = std::thread::hardware_concurrency();
        const unsigned count = cores > 1 ? std::min(cores - 1, 6u) : 0u;
        for (unsigned i = 0; i < count; ++i) threads_.emplace_back([this] { loop(); });
    }
    ~Queue() {
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : threads_) t.join();
    }
    void add(const std::shared_ptr<Batch::State>& batch) {
        {
            const std::lock_guard lock(mutex_);
            batches_.push_back(batch);
        }
        wake_.notify_all();
    }
    void finish(Batch::State& batch) {
        if (batch.help(mutex_)) done_.notify_all();
        std::unique_lock lock(mutex_);
        done_.wait(lock, [&] { return batch.left == 0; });
        std::erase_if(batches_, [&](const auto& b) { return b.get() == &batch; });
    }
    std::mutex& mutex() { return mutex_; }

private:
    void loop() {
        for (;;) {
            std::shared_ptr<Batch::State> batch;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] {
                    std::erase_if(batches_, [](const auto& b) { return b->next.load() >= b->count; });
                    return stopping_ || !batches_.empty();
                });
                if (stopping_) return;
                batch = batches_.front();
            }
            if (batch->help(mutex_)) done_.notify_all();
        }
    }

    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    std::deque<std::shared_ptr<Batch::State>> batches_;
    bool stopping_ = false;
};

Queue& queue() {
    static Queue q;
    return q;
}

} // namespace

void Batch::start(std::size_t count, std::function<void(std::size_t)> work) {
    finish();
    if (count == 0) return;
    state_ = std::make_shared<State>();
    state_->work = std::move(work);
    state_->count = count;
    state_->left = count;
    running_ = true;
    queue().add(state_);
}

void Batch::finish() {
    if (!running_) return;
    queue().finish(*state_);
    state_.reset();
    running_ = false;
}

void parallelFor(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& work) {
    grain = std::max<std::size_t>(1, grain);
    if (count <= grain || pool().helpers() == 0) {
        if (count) work(0, count);
        return;
    }
    pool().run(count, grain, work);
}

} // namespace ocim
