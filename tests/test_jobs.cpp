// Job system tests. Run under ThreadSanitizer in CI.
#include <atomic>
#include <thread>
#include <vector>

#include "check.hpp"
#include "wh/jobs.hpp"

using namespace wh;

static void parallel_for_covers_every_index_once() {
    for (unsigned threads : {1u, 2u, 4u}) {
        JobPool pool(threads);
        std::vector<std::atomic<int>> hits(100000);
        for (int round = 0; round < 20; ++round) pool.parallel_for(hits.size(), 64, [&](std::size_t i) { hits[i].fetch_add(1); });
        bool ok = true;
        for (auto& h : hits) ok = ok && h.load() == 20;
        CHECK(ok);
    }
}

static void nested_parallel_for() {
    JobPool pool(4);
    std::atomic<long> total{0};
    pool.parallel_for(64, 1, [&](std::size_t i) {
        pool.parallel_for(100, 7, [&](std::size_t j) { total.fetch_add(long(i * 100 + j)); });
    });
    long n = 6400;
    CHECK_EQ(total.load(), n * (n - 1) / 2);
}

// Raw deque: one owner pushes and pops while three thieves steal. Every job
// must be taken exactly once.
static void deque_stress() {
    WorkDeque dq;
    const int kJobs = int(200000 * std::max(0.05, test_scale()));
    std::vector<Job> jobs(static_cast<std::size_t>(kJobs));
    std::vector<std::atomic<int>> taken(static_cast<std::size_t>(kJobs));
    std::atomic<bool> done{false};
    std::atomic<int> count{0};
    auto take = [&](Job* j) {
        taken[j->arg].fetch_add(1);
        count.fetch_add(1);
    };
    std::vector<std::thread> thieves;
    for (int t = 0; t < 3; ++t)
        thieves.emplace_back([&] {
            while (!done.load()) {
                if (Job* j = dq.steal()) take(j);
            }
        });
    int next = 0;
    while (next < kJobs) {
        for (int k = 0; k < 64 && next < kJobs; ++k, ++next) {
            jobs[std::size_t(next)].arg = std::size_t(next);
            while (!dq.push(&jobs[std::size_t(next)])) {
                if (Job* j = dq.pop()) take(j);
            }
        }
        for (int k = 0; k < 16; ++k)
            if (Job* j = dq.pop()) take(j);
    }
    while (Job* j = dq.pop()) take(j);
    while (count.load() < kJobs) std::this_thread::yield();
    done.store(true);
    for (auto& t : thieves) t.join();
    bool once = true;
    for (auto& t : taken) once = once && t.load() == 1;
    CHECK(once);
    CHECK_EQ(count.load(), kJobs);
}

static void pools_come_and_go() {
    for (int i = 0; i < 50; ++i) {
        JobPool pool(4);
        std::atomic<int> n{0};
        pool.parallel_for(1000, 10, [&](std::size_t) { n.fetch_add(1); });
        CHECK_EQ(n.load(), 1000);
    }
}

// A job submitted and never waited for still runs: the destructor drains
// the deques instead of dropping what is queued.
static void shutdown_runs_pending_jobs() {
    for (unsigned threads : {1u, 4u}) {
        std::atomic<int> ran{0};
        Job job;
        job.fn = [](void* c, std::size_t) { static_cast<std::atomic<int>*>(c)->fetch_add(1); };
        job.ctx = &ran;
        std::atomic<int> counter{1};
        job.counter = &counter;
        {
            JobPool pool(threads);
            pool.submit(&job);
        }
        CHECK_EQ(ran.load(), 1);
        CHECK_EQ(counter.load(), 0);
    }
}

int main() {
    shutdown_runs_pending_jobs();
    parallel_for_covers_every_index_once();
    nested_parallel_for();
    deque_stress();
    pools_come_and_go();
    return check_report("jobs");
}
