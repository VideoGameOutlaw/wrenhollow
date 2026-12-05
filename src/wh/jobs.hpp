// A work-stealing job system. Each worker owns a Chase-Lev deque: the owner
// pushes and pops at the bottom, idle workers steal from the top. The thread
// that constructs the pool takes part as worker 0, so `JobPool(4)` runs on the
// caller plus three background threads.
#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

namespace wh {

struct Job {
    void (*fn)(void* ctx, std::size_t arg) = nullptr;
    void* ctx = nullptr;
    std::size_t arg = 0;
    std::atomic<int>* counter = nullptr;  // decremented after fn returns
};

// Fixed-capacity Chase-Lev deque (Le, Pop, Cohen, Zappa Nardelli 2013),
// written with sequentially consistent atomics instead of standalone fences
// so ThreadSanitizer can reason about it.
class WorkDeque {
public:
    static constexpr std::int64_t kCapacity = 4096;

    bool push(Job* j);   // owner only; false when full
    Job* pop();          // owner only
    Job* steal();        // any thread

private:
    alignas(64) std::atomic<std::int64_t> top_{0};
    alignas(64) std::atomic<std::int64_t> bottom_{0};
    std::unique_ptr<std::atomic<Job*>[]> buf_{new std::atomic<Job*>[kCapacity]};
};

class JobPool {
public:
    explicit JobPool(unsigned threads = 4);
    ~JobPool();
    JobPool(const JobPool&) = delete;
    JobPool& operator=(const JobPool&) = delete;

    unsigned threads() const { return unsigned(deques_.size()); }

    // Queues a job on the calling worker's deque (or runs it inline if the
    // caller is not a worker of this pool or the deque is full).
    void submit(Job* j);
    // Runs and steals jobs until `counter` reaches zero.
    void wait(std::atomic<int>& counter);
    // Runs one queued job on the calling worker if one can be found (popped
    // or stolen). Returns false when no job was available.
    bool try_run_one();
    // Jobs that were queued on a deque and have not finished yet (queued or
    // running). Jobs run inline by submit() are never counted.
    int outstanding() const { return outstanding_.load(std::memory_order_acquire); }

    // Calls f(i) for i in [0, n), in chunks of `grain`, and waits.
    template <class F>
    void parallel_for(std::size_t n, std::size_t grain, F&& f) {
        if (n == 0) return;
        if (grain == 0) grain = 1;
        std::size_t tasks = (n + grain - 1) / grain;
        if (tasks == 1 || threads() == 1) {
            for (std::size_t i = 0; i < n; ++i) f(i);
            return;
        }
        struct Ctx {
            std::remove_reference_t<F>* f;
            std::size_t n, grain;
        } ctx{&f, n, grain};
        std::vector<Job> jobs(tasks);
        std::atomic<int> counter{int(tasks)};
        for (std::size_t t = 0; t < tasks; ++t) {
            jobs[t].fn = [](void* c, std::size_t task) {
                auto* x = static_cast<Ctx*>(c);
                std::size_t end = std::min(x->n, (task + 1) * x->grain);
                for (std::size_t i = task * x->grain; i < end; ++i) (*x->f)(i);
            };
            jobs[t].ctx = &ctx;
            jobs[t].arg = t;
            jobs[t].counter = &counter;
            submit(&jobs[t]);
        }
        wait(counter);
    }

    // Total successful steals since construction (for tests and benchmarks).
    std::uint64_t steals() const { return steals_.load(); }

private:
    void worker_loop(unsigned index);
    Job* find_work(unsigned self);
    static void run(Job* j);
    void run_queued(Job* j);
    int current_index() const;

    std::vector<std::unique_ptr<WorkDeque>> deques_;
    std::vector<std::thread> threads_;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint64_t> epoch_{0};
    std::atomic<std::uint64_t> steals_{0};
    std::atomic<int> outstanding_{0};
    std::mutex mu_;
    std::condition_variable cv_;
};

}  // namespace wh
