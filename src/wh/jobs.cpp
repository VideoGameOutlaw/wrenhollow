#include "jobs.hpp"

#include <algorithm>
#include <chrono>

namespace wh {

namespace {
struct WorkerId {
    const JobPool* pool = nullptr;
    int index = -1;
};
thread_local WorkerId tls_worker;
}  // namespace

bool WorkDeque::push(Job* j) {
    std::int64_t b = bottom_.load(std::memory_order_relaxed);
    std::int64_t t = top_.load(std::memory_order_acquire);
    if (b - t >= kCapacity - 1) return false;
    buf_[std::size_t(b & (kCapacity - 1))].store(j, std::memory_order_relaxed);
    bottom_.store(b + 1, std::memory_order_seq_cst);
    return true;
}

Job* WorkDeque::pop() {
    std::int64_t b = bottom_.load(std::memory_order_relaxed) - 1;
    bottom_.store(b, std::memory_order_seq_cst);
    std::int64_t t = top_.load(std::memory_order_seq_cst);
    if (t > b) {
        bottom_.store(b + 1, std::memory_order_relaxed);
        return nullptr;
    }
    Job* j = buf_[std::size_t(b & (kCapacity - 1))].load(std::memory_order_relaxed);
    if (t == b) {
        // Last element: race the thieves for it.
        if (!top_.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst, std::memory_order_relaxed)) j = nullptr;
        bottom_.store(b + 1, std::memory_order_relaxed);
    }
    return j;
}

Job* WorkDeque::steal() {
    std::int64_t t = top_.load(std::memory_order_seq_cst);
    std::int64_t b = bottom_.load(std::memory_order_seq_cst);
    if (t >= b) return nullptr;
    Job* j = buf_[std::size_t(t & (kCapacity - 1))].load(std::memory_order_relaxed);
    if (!top_.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst, std::memory_order_relaxed)) return nullptr;
    return j;
}

JobPool::JobPool(unsigned threads) {
    threads = std::clamp(threads, 1u, 64u);
    for (unsigned i = 0; i < threads; ++i) deques_.push_back(std::make_unique<WorkDeque>());
    tls_worker = {this, 0};
    for (unsigned i = 1; i < threads; ++i) threads_.emplace_back([this, i] { worker_loop(i); });
}

JobPool::~JobPool() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        stop_.store(true);
        epoch_.fetch_add(1);
    }
    cv_.notify_all();
    for (auto& t : threads_) t.join();
    // Jobs still queued (submitted but never waited for) are run here rather
    // than dropped, so their counters reach zero. A job may submit more jobs;
    // with the workers gone those run inline on this thread.
    threads_.clear();
    if (tls_worker.pool == this) tls_worker = {};
    for (bool found = true; found;) {
        found = false;
        for (auto& dq : deques_)
            while (Job* j = dq->pop()) {
                run_queued(j);
                found = true;
            }
    }
}

int JobPool::current_index() const { return tls_worker.pool == this ? tls_worker.index : -1; }

void JobPool::run(Job* j) {
    std::atomic<int>* counter = j->counter;
    j->fn(j->ctx, j->arg);
    if (counter) counter->fetch_sub(1, std::memory_order_acq_rel);
}

void JobPool::run_queued(Job* j) {
    run(j);
    outstanding_.fetch_sub(1, std::memory_order_acq_rel);
}

bool JobPool::try_run_one() {
    int self = current_index();
    if (self < 0) return false;
    Job* j = find_work(unsigned(self));
    if (!j) return false;
    run_queued(j);
    return true;
}

void JobPool::submit(Job* j) {
    int self = current_index();
    if (self >= 0) outstanding_.fetch_add(1, std::memory_order_acq_rel);
    if (self < 0 || !deques_[std::size_t(self)]->push(j)) {
        if (self >= 0) outstanding_.fetch_sub(1, std::memory_order_acq_rel);
        run(j);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        epoch_.fetch_add(1);
    }
    cv_.notify_all();
}

Job* JobPool::find_work(unsigned self) {
    if (Job* j = deques_[self]->pop()) return j;
    unsigned n = unsigned(deques_.size());
    for (unsigned k = 1; k < n; ++k) {
        unsigned victim = (self + k) % n;
        if (Job* j = deques_[victim]->steal()) {
            steals_.fetch_add(1, std::memory_order_relaxed);
            return j;
        }
    }
    return nullptr;
}

void JobPool::wait(std::atomic<int>& counter) {
    int self = current_index();
    unsigned idx = self < 0 ? 0 : unsigned(self);
    unsigned spins = 0;
    while (counter.load(std::memory_order_acquire) > 0) {
        Job* j = self < 0 ? nullptr : find_work(idx);
        if (j) {
            run_queued(j);
            spins = 0;
        } else if (++spins < 64) {
            std::this_thread::yield();
        } else {
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
    }
}

void JobPool::worker_loop(unsigned index) {
    tls_worker = {this, int(index)};
    unsigned idle = 0;
    while (!stop_.load()) {
        std::uint64_t seen = epoch_.load();
        if (Job* j = find_work(index)) {
            run_queued(j);
            idle = 0;
            continue;
        }
        if (++idle < 32) {
            std::this_thread::yield();
            continue;
        }
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait(lock, [&] { return stop_.load() || epoch_.load() != seen; });
        idle = 0;
    }
}

}  // namespace wh
