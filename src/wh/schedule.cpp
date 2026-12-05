#include "schedule.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>

namespace wh {

namespace {
bool overlap(const std::vector<const void*>& a, const std::vector<const void*>& b) {
    for (const void* x : a)
        if (std::find(b.begin(), b.end(), x) != b.end()) return true;
    return false;
}
}  // namespace

std::size_t Schedule::add(SystemDesc d) {
    for (const auto& s : systems_)
        if (s.name == d.name) throw std::logic_error("duplicate system name " + d.name);
    systems_.push_back(std::move(d));
    built_ = false;
    return systems_.size() - 1;
}

bool Schedule::conflicts(std::size_t a, std::size_t b) const {
    const SystemDesc& x = systems_[a];
    const SystemDesc& y = systems_[b];
    if (overlap(x.writes, y.writes)) return true;
    if (overlap(x.writes, y.reads)) return true;
    if (overlap(x.reads, y.writes)) return true;
    return false;
}

void Schedule::build() {
    std::size_t n = systems_.size();
    auto index_of = [&](const std::string& nm) {
        for (std::size_t i = 0; i < n; ++i)
            if (systems_[i].name == nm) return i;
        throw std::logic_error("unknown system " + nm);
    };
    std::set<std::pair<std::size_t, std::size_t>> edges;
    for (std::size_t i = 0; i < n; ++i) {
        for (const auto& a : systems_[i].after) edges.insert({index_of(a), i});
        for (const auto& b : systems_[i].before) edges.insert({i, index_of(b)});
    }
    // Explicit edges first, then order every remaining conflict. A conflict
    // already ordered by a path (explicit or earlier) keeps that direction.
    succ_.assign(n, {});
    for (auto [a, b] : edges) succ_[a].push_back(b);
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = i + 1; j < n; ++j) {
            if (!conflicts(i, j)) continue;
            if (ordered(i, j) || ordered(j, i)) continue;
            succ_[i].push_back(j);
        }
    for (auto& s : succ_) {
        std::sort(s.begin(), s.end());
        s.erase(std::unique(s.begin(), s.end()), s.end());
    }
    indegree_.assign(n, 0);
    for (const auto& s : succ_)
        for (std::size_t b : s) indegree_[b]++;
    // Kahn's algorithm, lowest index first: a stable topological order.
    std::vector<int> deg = indegree_;
    std::set<std::size_t> ready;
    for (std::size_t i = 0; i < n; ++i)
        if (deg[i] == 0) ready.insert(i);
    topo_.clear();
    while (!ready.empty()) {
        std::size_t i = *ready.begin();
        ready.erase(ready.begin());
        topo_.push_back(i);
        for (std::size_t b : succ_[i])
            if (--deg[b] == 0) ready.insert(b);
    }
    if (topo_.size() != n) {
        // Only explicit edges can form a cycle (a conflict edge is added only
        // when no path exists the other way). Walk from a system left over by
        // Kahn's algorithm through other left-over systems until one repeats.
        std::size_t x = 0;
        while (deg[x] == 0) ++x;
        std::vector<std::size_t> path;
        std::vector<int> at(n, -1);
        while (at[x] < 0) {
            at[x] = int(path.size());
            path.push_back(x);
            std::size_t next = x;
            for (std::size_t y = 0; y < n; ++y)
                if (deg[y] > 0 && std::find(succ_[y].begin(), succ_[y].end(), x) != succ_[y].end()) {
                    next = y;  // follow a left-over predecessor; one always exists
                    break;
                }
            x = next;
        }
        // path[k + 1] runs before path[k]; print the cycle in run order.
        std::string msg = "system ordering constraints form a cycle: " + systems_[x].name;
        for (std::size_t k = path.size(); k-- > std::size_t(at[x]);) msg += " -> " + systems_[path[k]].name;
        throw std::logic_error(msg);
    }
    topo_pos_.assign(n, 0);
    for (std::size_t p = 0; p < n; ++p) topo_pos_[topo_[p]] = p;
    // On the first build, trust the world's FrameClock (a loaded save or a
    // snapshot continues exactly). Afterwards keep each system's own history;
    // systems added since the last build never ran.
    if (!has_run_) {
        last_pos_ = topo_pos_;
    } else {
        last_pos_.resize(n, kNeverRan);
    }
    buffers_.assign(n, CommandBuffer{});
    timings_.assign(n, 0.0);
    built_ = true;
}

bool Schedule::ordered(std::size_t a, std::size_t b) const {
    if (succ_.size() != systems_.size()) return false;
    std::vector<char> seen(systems_.size(), 0);
    std::vector<std::size_t> stack{a};
    while (!stack.empty()) {
        std::size_t x = stack.back();
        stack.pop_back();
        for (std::size_t y : succ_[x]) {
            if (y == b) return true;
            if (!seen[y]) {
                seen[y] = 1;
                stack.push_back(y);
            }
        }
    }
    return false;
}

void Schedule::run_system(std::size_t i, World& w, JobPool* pool, Tick base, Tick last_base, std::uint64_t frame) {
    auto t0 = std::chrono::steady_clock::now();
    Tick tick = base + 1 + Tick(topo_pos_[i]);
    Tick last_run = last_base == 0 || last_pos_[i] == kNeverRan ? 0 : last_base + 1 + Tick(last_pos_[i]);
    SystemContext ctx{w, buffers_[i], Rng(seed_ ^ splitmix64(i + 1), frame), tick, last_run, pool, frame};
    systems_[i].fn(ctx);
    auto t1 = std::chrono::steady_clock::now();
    timings_[i] = std::chrono::duration<double, std::micro>(t1 - t0).count();
}

void Schedule::run(World& w, JobPool* pool) {
    if (!built_) build();
    std::size_t n = systems_.size();
    FrameClock* clock = &w.res<FrameClock>();
    std::uint64_t frame = clock->frame;
    Tick last_base = clock->last_base;
    Tick base = w.tick();
    for (auto& b : buffers_) b.bind(w);

    if (!pool || pool->threads() == 1) {
        for (std::size_t i : topo_) run_system(i, w, pool, base, last_base, frame);
    } else {
        struct Shared {
            Schedule* self;
            World* w;
            JobPool* pool;
            Tick base, last_base;
            std::uint64_t frame;
            std::unique_ptr<std::atomic<int>[]> pending;
            std::vector<Job> jobs;
        } sh{this, &w, pool, base, last_base, frame, std::make_unique<std::atomic<int>[]>(n), std::vector<Job>(n)};
        std::atomic<int> remaining{int(n)};
        for (std::size_t i = 0; i < n; ++i) {
            sh.pending[i].store(indegree_[i]);
            sh.jobs[i].fn = [](void* c, std::size_t idx) {
                auto* s = static_cast<Shared*>(c);
                s->self->run_system(idx, *s->w, s->pool, s->base, s->last_base, s->frame);
                for (std::size_t b : s->self->succ_[idx])
                    if (s->pending[b].fetch_sub(1, std::memory_order_acq_rel) == 1) s->pool->submit(&s->jobs[b]);
            };
            sh.jobs[i].ctx = &sh;
            sh.jobs[i].arg = i;
            sh.jobs[i].counter = &remaining;
        }
        for (std::size_t i : topo_)
            if (indegree_[i] == 0) pool->submit(&sh.jobs[i]);
        pool->wait(remaining);
    }

    auto t0 = std::chrono::steady_clock::now();
    Tick cmd_tick = base + 1 + Tick(n);
    for (std::size_t i : topo_) buffers_[i].apply(w, cmd_tick);
    commands_us_ = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    last_pos_ = topo_pos_;
    has_run_ = true;
    w.set_tick(base + 2 + Tick(n));
    clock = &w.res<FrameClock>();
    clock->frame = frame + 1;
    clock->last_base = base;
    w.end_frame();
}

}  // namespace wh
