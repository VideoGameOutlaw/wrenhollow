#include <atomic>
#include <thread>
#include <stdexcept>
#include <string>
#include <vector>

#include "check.hpp"
#include "sim/scene.hpp"
#include "wh/query.hpp"
#include "wh/schedule.hpp"
#include "wh/serialize.hpp"

using namespace wh;

struct P { WH_COMPONENT(P); int v; };
struct V { WH_COMPONENT(V); int v; };
struct Q { WH_COMPONENT(Q); int v; };

static SystemDesc sys(const char* name, std::vector<const void*> r, std::vector<const void*> wr,
                      std::vector<std::string> after = {}, std::vector<std::string> before = {}) {
    return SystemDesc{name, std::move(r), std::move(wr), std::move(after), std::move(before), [](SystemContext&) {}};
}

static void conflicts_are_ordered() {
    Schedule s;
    s.add(sys("write_p_a", {}, access<P>()));
    s.add(sys("write_p_b", {}, access<P>()));     // write/write with a
    s.add(sys("read_p", access<P>(), {}));        // read/write with both
    s.add(sys("read_p_too", access<P>(), {}));    // readers do not conflict with each other
    s.add(sys("write_v", {}, access<V>()));       // independent
    s.add(sys("write_q", {}, access<Q>(), {}, {"write_p_a"}));  // explicit, no data conflict
    s.build();
    for (std::size_t i = 0; i < s.size(); ++i)
        for (std::size_t j = 0; j < s.size(); ++j)
            if (i != j && s.conflicts(i, j)) CHECK(s.ordered(i, j) || s.ordered(j, i));
    CHECK(s.conflicts(0, 1));
    CHECK(s.ordered(0, 1));  // registration order breaks the tie
    CHECK(s.ordered(1, 2));
    CHECK(!s.conflicts(2, 3));
    CHECK(!s.ordered(2, 3) && !s.ordered(3, 2));
    CHECK(!s.ordered(4, 0) && !s.ordered(0, 4));
    CHECK(s.ordered(5, 0));  // explicit before

    Schedule bad;
    bad.add(sys("x", {}, {}, {"y"}));
    bad.add(sys("y", {}, {}, {"x"}));
    bool threw = false;
    try {
        bad.build();
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);

    // An explicit constraint flips the default order of a conflicting pair.
    Schedule flip;
    flip.add(sys("first", {}, access<P>(), {"second"}));
    flip.add(sys("second", {}, access<P>()));
    flip.build();
    CHECK(flip.ordered(1, 0));
    CHECK(!flip.ordered(0, 1));
}

// Change detection across frames: a reader sees each write exactly once.
static void change_ticks_across_frames() {
    World w;
    Entity e = w.spawn_with(P{0});
    Schedule s;
    int seen = 0;
    std::vector<int> seen_frames;
    s.add({"writer", {}, access<P>(), {}, {}, [&](SystemContext& c) {
               if (c.frame == 2 || c.frame == 5) c.world.get_mut<P>(e, c.tick)->v++;
           }});
    s.add({"reader", access<P>(), {}, {}, {}, [&, q = Query<Read<P>>(w).changed<P>()](SystemContext& c) mutable {
               q.each(c.tick, c.last_run, [&](Entity, const P&) {
                   ++seen;
                   seen_frames.push_back(int(c.frame));
               });
           }});
    JobPool pool(2);
    for (int f = 0; f < 8; ++f) s.run(w, &pool);
    // Frame 0: the spawn counts as a change. Then the writes in frames 2 and 5.
    CHECK_EQ(seen, 3);
    CHECK(seen_frames == (std::vector<int>{0, 2, 5}));
}

// Systems added after the first frame: older systems keep an exact last-run
// tick even though their topological positions shift, and a new system sees
// everything on its first run.
static void systems_added_later() {
    World w;
    Entity e = w.spawn_with(P{0});
    Schedule s;
    std::vector<int> reader_frames, late_frames;
    s.add({"reader", access<P>(), {}, {}, {}, [&, q = Query<Read<P>>(w).changed<P>()](SystemContext& c) mutable {
               q.each(c.tick, c.last_run, [&](Entity, const P&) { reader_frames.push_back(int(c.frame)); });
           }});
    s.add({"writer", {}, access<P>(), {}, {}, [&](SystemContext& c) {
               if (c.frame == 3) c.world.get_mut<P>(e, c.tick)->v++;
           }});
    for (int f = 0; f < 4; ++f) s.run(w, nullptr);
    // "pre" runs before the reader, pushing reader and writer one place later.
    s.add({"pre", {}, {}, {}, {"reader"}, [](SystemContext&) {}});
    s.add({"late", access<P>(), {}, {}, {}, [&, q = Query<Read<P>>(w).added<P>()](SystemContext& c) mutable {
               q.each(c.tick, c.last_run, [&](Entity, const P&) { late_frames.push_back(int(c.frame)); });
           }});
    for (int f = 4; f < 7; ++f) s.run(w, nullptr);
    CHECK(reader_frames == (std::vector<int>{0, 4}));  // the spawn, then the frame-3 write (read in frame 4)
    CHECK(late_frames == (std::vector<int>{4}));       // the entity was added before "late" existed
}

static void cycles_are_reported() {
    Schedule s;
    s.add(sys("free", {}, {}));
    s.add(sys("x", {}, {}, {"z"}));
    s.add(sys("y", {}, {}, {"x"}));
    s.add(sys("z", {}, {}, {"y"}));
    s.add(sys("tail", {}, {}, {"z"}));
    std::string msg;
    try {
        s.build();
    } catch (const std::logic_error& e) {
        msg = e.what();
    }
    std::printf("%s\n", msg.c_str());
    bool named = msg.find("x -> y -> z -> x") != std::string::npos || msg.find("y -> z -> x -> y") != std::string::npos ||
                 msg.find("z -> x -> y -> z") != std::string::npos;
    CHECK(named);
    CHECK(msg.find("free") == std::string::npos && msg.find("tail") == std::string::npos);
    Schedule self;
    self.add(sys("loop", {}, {}, {"loop"}));
    msg.clear();
    try {
        self.build();
    } catch (const std::logic_error& e) {
        msg = e.what();
    }
    CHECK(msg.find("loop -> loop") != std::string::npos);
}

// Change detection after a rollback: restoring a snapshot restores the
// component ticks and the frame clock, so a reader sees the same changes on
// the re-simulated frames as it did the first time.
static void change_detection_after_rollback() {
    World w;
    Entity e = w.spawn_with(P{0});
    Schedule s;
    std::vector<int> seen;
    s.add({"writer", {}, access<P>(), {}, {}, [&](SystemContext& c) {
               if (c.frame == 2 || c.frame == 5 || c.frame == 9) c.world.get_mut<P>(e, c.tick)->v++;
           }});
    s.add({"reader", access<P>(), {}, {}, {}, [&, q = Query<Read<P>>(w).changed<P>()](SystemContext& c) mutable {
               q.each(c.tick, c.last_run, [&](Entity, const P&) { seen.push_back(int(c.frame)); });
           }});
    SnapshotRing ring(32);
    for (int f = 0; f < 12; ++f) {
        ring.push(std::uint64_t(f), w);
        s.run(w, nullptr);
    }
    CHECK(seen == (std::vector<int>{0, 2, 5, 9}));
    seen.clear();
    CHECK(ring.restore(4, w));
    for (int f = 4; f < 12; ++f) s.run(w, nullptr);
    CHECK(seen == (std::vector<int>{5, 9}));
    seen.clear();
    CHECK(ring.restore(0, w));
    for (int f = 0; f < 3; ++f) s.run(w, nullptr);
    CHECK(seen == (std::vector<int>{0, 2}));
}

// Command buffers of systems that may run at the same time are applied in
// topological order, whatever the thread count or which finished first.
static void command_buffers_apply_in_topological_order() {
    for (unsigned threads : {1u, 4u}) {
        World w;
        w.component_id<P>();
        w.component_id<V>();
        Entity e = w.spawn_with(P{0});
        Entity doomed = w.spawn_with(P{0});
        Schedule s;
        // No data conflicts between the three: they can run in any order or at once.
        s.add({"first", {}, access<Q>(), {}, {}, [&](SystemContext& c) {
                   c.commands.add(e, V{1});
                   c.commands.despawn(doomed);
               }});
        s.add({"second", {}, {}, {}, {}, [&](SystemContext& c) {
                   c.commands.add(e, V{2});
                   c.commands.add(doomed, V{2});  // after the despawn: does nothing
               }});
        s.add({"third", {}, {}, {}, {}, [&](SystemContext& c) { c.commands.remove<P>(e); }});
        JobPool pool(threads);
        for (int round = 0; round < 20; ++round) s.run(w, &pool);
        CHECK(!s.ordered(0, 1) && !s.ordered(1, 2));
        CHECK_EQ(w.get<V>(e)->v, 2);
        CHECK(!w.has<P>(e));
        CHECK(!w.alive(doomed));
        CHECK(w.check_invariants().empty());
    }
}

static void independent_systems_overlap() {
    // Two independent systems must both be runnable at once. Each one, after
    // arriving, keeps running queued pool work until the other has arrived,
    // and gives up only when no other job is queued or running. If the
    // scheduler had serialised them, the first would find nothing left to
    // wait for and give up. No clocks, no timeouts: the result does not depend
    // on how the OS schedules the worker thread.
    World w;
    Schedule s;
    std::atomic<int> arrived{0};
    std::atomic<int> met{0};
    auto body = [&](SystemContext& c) {
        arrived.fetch_add(1);
        while (arrived.load() < 2) {
            if (c.pool->try_run_one()) continue;
            if (c.pool->outstanding() < 2) break;  // only this system is left
            std::this_thread::yield();
        }
        if (arrived.load() >= 2) met.fetch_add(1);
    };
    s.add({"a", {}, access<P>(), {}, {}, body});
    s.add({"b", {}, access<V>(), {}, {}, body});
    JobPool pool(2);
    // A round can still see met == 1 if the first system starts before the
    // scheduler has queued the second one (common under sanitizers). A
    // scheduler that serialised the two systems could never reach met == 2,
    // so requiring it in at least one round proves they can overlap without
    // depending on thread timing in every round.
    int overlapped = 0;
    for (int round = 0; round < 50; ++round) {
        arrived.store(0);
        met.store(0);
        s.run(w, &pool);
        CHECK(met.load() >= 1);
        if (met.load() == 2) ++overlapped;
    }
    CHECK(overlapped > 0);
    // The same two systems with an explicit order may not overlap.
    Schedule ordered;
    ordered.add({"a", {}, access<P>(), {}, {}, body});
    ordered.add({"b", {}, access<V>(), {"a"}, {}, body});
    arrived.store(0);
    met.store(0);
    ordered.run(w, &pool);
    CHECK_EQ(met.load(), 1);  // only b, which arrives second, sees both
}

static std::uint64_t run_scene(const char* name, unsigned threads, int frames) {
    auto scene = sim::make_scene(name, 11, 0);
    JobPool pool(threads);
    for (int f = 0; f < frames; ++f) scene->step(&pool);
    CHECK(scene->world.check_invariants().empty());
    return world_hash(scene->world);
}

static void deterministic_across_threads() {
    int frames = std::max(30, int(240 * test_scale()));
    for (const char* name : {"boids", "physics"}) {
        std::uint64_t h1 = run_scene(name, 1, frames);
        std::uint64_t h2 = run_scene(name, 2, frames);
        std::uint64_t h4 = run_scene(name, 4, frames);
        std::printf("%s after %d frames: %016llx %016llx %016llx\n", name, frames, (unsigned long long)h1,
                    (unsigned long long)h2, (unsigned long long)h4);
        CHECK(h1 == h2);
        CHECK(h1 == h4);
        CHECK(run_scene(name, 4, frames) == h4);  // and repeatable
    }
}

int main() {
    conflicts_are_ordered();
    change_ticks_across_frames();
    systems_added_later();
    change_detection_after_rollback();
    cycles_are_reported();
    command_buffers_apply_in_topological_order();
    independent_systems_overlap();
    deterministic_across_threads();
    return check_report("schedule");
}
