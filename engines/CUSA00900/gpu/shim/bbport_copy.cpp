// SPDX-License-Identifier: GPL-2.0-or-later
#include "bbport_copy.h"
#include "bbport_threads.h"

#include <algorithm>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "bbport_toggles.h"
#include "common/thread.h"

namespace BbCopy {
namespace {

thread_local bool in_copy_thread = false;

// Count observations of otherwise invisible work. These record overlap, not
// proof that either caller subsequently consumed the same data.
using Counter = unsigned long long;
struct Observation {
    std::atomic<Counter> count{0}, last_us{0};
    void Note() {
        static const bool enabled=[] {
            const char* p=std::getenv("BB_FLICKER_DETECT");
            return p && p[0]=='2';
        }();
        if (!enabled) return;
        last_us.store(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count(),std::memory_order_relaxed);
        count.fetch_add(1,std::memory_order_release);
    }
};
Observation signal_overlap, wait_overlap;

extern "C" void bb_report_copy_overlaps() {
    const auto signals=signal_overlap.count.exchange(0,std::memory_order_acquire);
    const auto waits=wait_overlap.count.exchange(0,std::memory_order_acquire);
    if (signals || waits) {
        std::printf("Copy overlap: signals=%llu last_signal_us=%llu waits=%llu last_wait_us=%llu\n",
            signals,signal_overlap.last_us.load(std::memory_order_relaxed),
            waits,wait_overlap.last_us.load(std::memory_order_relaxed));
    }
}

class Pool {
public:
    Pool() {
        // Copies are on the critical path (fences wait for them): normal priority, a quarter
        // of the hardware threads available to the process (Steam Deck 2).
        unsigned count = std::clamp(BbThreads::Available() / 4, 1u, 4u);
        if (const char* env = std::getenv("BB_COPY_THREADS")) {
            count = static_cast<unsigned>(std::clamp(std::atoi(env), 0, 16));
        }
        epochs.emplace_back();
        for (unsigned i = 0; i < count; ++i) {
            threads.emplace_back([this, i] { Loop(i); });
        }
    }
    ~Pool() {
        {
            std::scoped_lock lk{mutex};
            stop = true;
        }
        cv.notify_all();
        for (auto& thread : threads) {
            thread.join();
        }
    }

    bool Enabled() const {
        return !threads.empty();
    }

    // Publish a caller-run batch in the same epoch as worker-run copies.
    // batch_mutex is still held here, closing the gap between removing the
    // queued work and making it visible to a concurrent fence or waiter.
    Counter BeginInline() {
        std::scoped_lock lk{mutex};
        ++epochs.back().pending;
        ++pending;
        ++inline_pending;
        return epoch_base + epochs.size() - 1;
    }
    void EndInline(Counter epoch) {
        Complete(epoch, true);
    }

    void Async(std::function<void()> task) {
        {
            std::scoped_lock lk{mutex};
            const u64 epoch = epoch_base + epochs.size() - 1;
            ++epochs.back().pending;
            ++pending;
            async_tasks.push_back({std::move(task), epoch});
        }
        cv.notify_one();
    }

    /// Registers `callback` to run after every copy issued so far; returns false (callback
    /// untouched) when nothing is pending, so the caller runs it after releasing its own locks.
    bool DeferAfterCopies(std::function<void()>& callback) {
        std::unique_lock lk{mutex};
        if (inline_pending && inline_pending==pending && epochs.size()==1 && !draining)
            signal_overlap.Note();
        if (epochs.size() > 1 || epochs.back().pending != 0 || draining) {
            epochs.back().callbacks.push_back(std::move(callback));
            epochs.emplace_back();
            return true;
        }
        return false;
    }
    void AfterCopies(std::function<void()> callback) {
        {
            std::unique_lock lk{mutex};
            if (epochs.size() > 1 || epochs.back().pending != 0 || draining) {
                // Runs once every copy issued so far is done, in order with earlier ones.
                epochs.back().callbacks.push_back(std::move(callback));
                epochs.emplace_back();
                return;
            }
        }
        callback();
    }

    void WaitAll() {
        // The waiting thread helps instead of only spinning.
        bool observed=false;
        while (true) {
            Task task;
            {
                std::scoped_lock lk{mutex};
                if (pending == 0 && epochs.size() == 1 && !draining) {
                    return;
                }
                if (!observed && inline_pending && inline_pending==pending && epochs.size()==1 && !draining) {
                    observed=true;
                    wait_overlap.Note();
                }
                if (!async_tasks.empty()) {
                    task = std::move(async_tasks.front());
                    async_tasks.pop_front();
                }
            }
            if (task.run) {
                RunAsync(task);
            } else {
                std::this_thread::yield();
            }
        }
    }

    void Run(std::size_t count, const std::function<void(std::size_t)>& task) {
        auto job = std::make_shared<Job>();
        job->task = &task;
        job->count = count;
        {
            std::scoped_lock lk{mutex};
            current = job;
            ++generation;
        }
        cv.notify_all();
        Work(*job);
        // Workers only call the task for indices below count, all done before this returns.
        while (job->done.load(std::memory_order_acquire) < count) {
            std::this_thread::yield();
        }
        std::scoped_lock lk{mutex};
        if (current == job) {
            current.reset();
        }
    }

private:
    using u64 = unsigned long long;
    struct Task {
        std::function<void()> run;
        u64 epoch{};
    };
    /// Copies issued between two AfterCopies() calls, and the callbacks waiting for them.
    struct Epoch {
        std::size_t pending = 0;
        std::vector<std::function<void()>> callbacks;
    };
    struct Job {
        const std::function<void(std::size_t)>* task{};
        std::size_t count{};
        std::atomic<std::size_t> next{0};
        std::atomic<std::size_t> done{0};
    };

    void RunAsync(Task& task) {
        const bool was = in_copy_thread;
        in_copy_thread = true;
        task.run();
        in_copy_thread = was;
        Complete(task.epoch);
    }

    /// Retires a task and runs the callbacks of epochs with nothing left, oldest first. One
    /// thread drains at a time so the callbacks keep their order.
    void Complete(u64 epoch, bool caller_run=false) {
        std::unique_lock lk{mutex};
        if (caller_run) --inline_pending;
        --epochs[epoch - epoch_base].pending;
        --pending;
        if (draining) {
            return;
        }
        draining = true;
        while (true) {
            std::vector<std::function<void()>> ready;
            while (epochs.size() > 1 && epochs.front().pending == 0) {
                for (auto& callback : epochs.front().callbacks) {
                    ready.push_back(std::move(callback));
                }
                epochs.pop_front();
                ++epoch_base;
            }
            if (ready.empty()) {
                break;
            }
            lk.unlock();
            for (auto& callback : ready) {
                callback();
            }
            lk.lock();
        }
        draining = false;
    }

    static void Work(Job& job) {
        const bool was = in_copy_thread;
        in_copy_thread = true;
        for (std::size_t i; (i = job.next.fetch_add(1, std::memory_order_relaxed)) < job.count;) {
            (*job.task)(i);
            job.done.fetch_add(1, std::memory_order_release);
        }
        in_copy_thread = was;
    }

    void Loop(unsigned index) {
        Common::SetCurrentThreadName(("bb:Copy" + std::to_string(index)).c_str());
        u64 seen = 0;
        std::unique_lock lk{mutex};
        while (true) {
            cv.wait(lk, [&] {
                return stop || !async_tasks.empty() || (generation != seen && current);
            });
            if (stop) {
                return;
            }
            if (!async_tasks.empty()) {
                Task task = std::move(async_tasks.front());
                async_tasks.pop_front();
                lk.unlock();
                RunAsync(task);
                lk.lock();
                continue;
            }
            seen = generation;
            const auto job = current;
            lk.unlock();
            Work(*job);
            lk.lock();
        }
    }

    std::vector<std::thread> threads;
    std::mutex mutex;
    std::condition_variable cv;
    std::shared_ptr<Job> current;
    u64 generation = 0;
    bool stop = false;
    std::deque<Task> async_tasks;
    std::deque<Epoch> epochs; ///< back() is open for new copies
    u64 epoch_base = 0;       ///< epoch number of epochs.front()
    std::size_t pending = 0;
    std::size_t inline_pending = 0;
    bool draining = false;
};

Pool& GetPool() {
    static Pool pool;
    return pool;
}

struct Batch {
    std::vector<Item> items;
    unsigned long long bytes = 0;
    unsigned queuers = 0; ///< bit per queuing thread slot since the last flush
};
// bbport (Xbox, 2026-10-28): one batch shared by all threads (was thread_local: a flush or fence
// on one thread did not cover copies another thread had queued but not started).
std::mutex batch_mutex;
Batch batch;
std::atomic<unsigned> next_slot{0};
thread_local unsigned thread_slot = 0;
std::atomic<unsigned long long> flushes{0}, cross_flushes{0};
unsigned Slot() {
    if (!thread_slot) {
        thread_slot = next_slot.fetch_add(1, std::memory_order_relaxed) % 31 + 1;
    }
    return thread_slot;
}
/// With batch_mutex held: takes the batch (null when empty) and counts cross-thread flushes.
std::shared_ptr<std::vector<Item>> TakeBatchLocked() {
    if (batch.items.empty()) {
        return nullptr;
    }
    const auto n = flushes.fetch_add(1, std::memory_order_relaxed) + 1;
    if (batch.queuers & ~(1u << Slot())) {
        cross_flushes.fetch_add(1, std::memory_order_relaxed);
    }
    if ((n & 65535) == 0) { // audit 2026-12-05: was every 2048 (several lines a second, under the lock)
        std::printf("Copy batches: %llu flushed, %llu carried copies queued by another thread\n",
                    n, cross_flushes.load(std::memory_order_relaxed));
    }
    auto items = std::make_shared<std::vector<Item>>(std::move(batch.items));
    batch.items = {};
    batch.items.reserve(256);
    batch.bytes = 0;
    batch.queuers = 0;
    return items;
}
/// With batch_mutex held: hands the batch to the pool (so a later flush/fence orders after it).
void StartBatchLocked() {
    if (auto items = TakeBatchLocked()) {
        GetPool().Async([items] {
            for (const auto& item : *items) {
                item.run(item);
            }
        });
    }
}

} // namespace

bool Enabled() {
    return GetPool().Enabled() && !BbToggle::Disabled(BbToggle::ParallelCopies);
}

void Async(std::function<void()> task) {
    if (!Enabled()) {
        task();
        return;
    }
    GetPool().Async(std::move(task));
}

void FlushBatch() {
    std::scoped_lock lk{batch_mutex};
    StartBatchLocked();
}

void QueueCopy(const Item& item) {
    if (!Enabled()) {
        item.run(item);
        return;
    }
    // Smaller batches (32 items / 64 KiB, done before the next fence) measured slower.
    std::scoped_lock lk{batch_mutex};
    batch.items.push_back(item);
    batch.bytes += item.size;
    batch.queuers |= 1u << Slot();
    if (batch.bytes >= 512 * 1024 || batch.items.size() >= 256) {
        StartBatchLocked();
    }
}

void AfterCopies(std::function<void()> callback) {
    if (!Enabled()) {
        callback();
        return;
    }
    bool deferred;
    {
        std::scoped_lock lk{batch_mutex};
        StartBatchLocked();
        deferred = GetPool().DeferAfterCopies(callback);
    }
    if (!deferred) {
        callback();
    }
}

void WaitAsync() {
    // Keep the fast inline path. Neither copies nor callbacks may run under
    // batch_mutex. Publish completion only after the final write and flush.
    std::shared_ptr<std::vector<Item>> items;
    Counter epoch{};
    {
        std::scoped_lock lk{batch_mutex};
        items = TakeBatchLocked();
        if (items) epoch=GetPool().BeginInline();
    }
    if (items) {
        for (const auto& item : *items) {
            item.run(item);
        }
        GetPool().EndInline(epoch);
    }
    GetPool().WaitAll();
}

void ParallelFor(std::size_t count, const std::function<void(std::size_t)>& task) {
    if (count <= 1 || in_copy_thread || !Enabled()) {
        for (std::size_t i = 0; i < count; ++i) {
            task(i);
        }
        return;
    }
    GetPool().Run(count, task);
}

} // namespace BbCopy
