// System scheduling. Each system declares what it reads and writes (component
// or resource types). Two systems conflict when one writes something the other
// reads or writes. The scheduler orders every conflicting pair (by explicit
// before/after constraints, otherwise by registration order), which gives a
// DAG; systems with no path between them can run at the same time.
//
// Determinism: conflicting systems always run in the same order, structural
// changes go through per-system command buffers applied in a fixed order, each
// system gets a fresh RNG seeded from (seed, system index, frame), and change
// ticks are assigned from the topological position, not from wall-clock order.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "commands.hpp"
#include "jobs.hpp"
#include "rng.hpp"
#include "world.hpp"

namespace wh {

struct SystemContext {
    World& world;
    CommandBuffer& commands;
    Rng rng;
    Tick tick;      // stamp for writes made by this run
    Tick last_run;  // tick of this system's previous run (0 before the first)
    JobPool* pool;  // for par_each inside the system; may be null
    std::uint64_t frame;
};


using SystemFn = std::function<void(SystemContext&)>;

template <class... T>
std::vector<const void*> access() {
    return {type_tag<T>()...};
}

struct SystemDesc {
    std::string name;
    std::vector<const void*> reads;
    std::vector<const void*> writes;
    std::vector<std::string> after;   // run after these systems
    std::vector<std::string> before;  // run before these systems
    SystemFn fn;
};

class Schedule {
public:
    explicit Schedule(std::uint64_t seed = 1) : seed_(seed) {}

    std::size_t add(SystemDesc d);
    // Builds the dependency DAG. Throws std::logic_error on unknown names or
    // on cycles in the explicit before/after constraints; the message names
    // the systems on the cycle.
    void build();
    // Runs one frame: every system once, then command buffers, then events.
    void run(World& w, JobPool* pool);

    std::size_t size() const { return systems_.size(); }
    const std::string& name(std::size_t i) const { return systems_[i].name; }
    const SystemDesc& system(std::size_t i) const { return systems_[i]; }
    bool conflicts(std::size_t a, std::size_t b) const;
    // True when the DAG has a path from a to b.
    bool ordered(std::size_t a, std::size_t b) const;
    const std::vector<std::vector<std::size_t>>& successors() const { return succ_; }
    const std::vector<std::size_t>& topo_order() const { return topo_; }
    // Microseconds each system took in the last frame (wall clock).
    const std::vector<double>& timings_us() const { return timings_; }
    double commands_us() const { return commands_us_; }

private:
    void run_system(std::size_t i, World& w, JobPool* pool, Tick base, Tick last_base, std::uint64_t frame);

    std::uint64_t seed_;
    bool built_ = false;
    std::vector<SystemDesc> systems_;
    std::vector<std::vector<std::size_t>> succ_;
    std::vector<int> indegree_;
    std::vector<std::size_t> topo_;
    std::vector<std::size_t> topo_pos_;
    // Topological position each system had when it last ran (kNeverRan for
    // systems added since). The last-run tick is derived from it, so adding
    // systems after the first frame (which shifts positions) does not make
    // older systems miss or repeat changes, and new systems see everything.
    static constexpr std::size_t kNeverRan = ~std::size_t(0);
    std::vector<std::size_t> last_pos_;
    bool has_run_ = false;
    std::vector<CommandBuffer> buffers_;
    std::vector<double> timings_;
    double commands_us_ = 0;
};

}  // namespace wh
