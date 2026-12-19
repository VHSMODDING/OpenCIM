// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <functional>
#include <memory>

namespace ocim {

/// Runs `work(begin, end)` over [0, count) in pieces, on the calling thread
/// and on a few others kept for it (up to six, one less than the cores).
/// Returns once every piece is done. Each index is in exactly one piece, so
/// work that writes only to its own indices gives the same result as a plain
/// loop, whatever the number of cores. Small counts run on the caller alone.
/// Not reentrant: `work` must not call parallelFor.
void parallelFor(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& work);

/// Work handed to threads of its own while the caller goes on: start() returns
/// at once, finish() helps with what is left and returns when all is done.
/// Each index is worked on exactly once, so results written by index are
/// the same whatever the number of cores and whenever finish() is called.
class Batch {
public:
    Batch() = default;
    Batch(const Batch&) = delete;
    Batch& operator=(const Batch&) = delete;
    ~Batch() { finish(); }
    void start(std::size_t count, std::function<void(std::size_t)> work);
    void finish();
    bool running() const { return running_; }

    struct State;

private:
    std::shared_ptr<State> state_;
    bool running_ = false;
};

} // namespace ocim
