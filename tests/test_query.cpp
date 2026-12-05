#include <stdexcept>
#include <vector>
#include <set>

#include "check.hpp"
#include "wh/commands.hpp"
#include "wh/query.hpp"

using namespace wh;

struct P { WH_COMPONENT(P); int v; };
struct V { WH_COMPONENT(V); int v; };
struct Tag { WH_COMPONENT(Tag); int unused; };
struct Extra { WH_COMPONENT(Extra); int v; };

static void filters() {
    World w;
    Entity pv = w.spawn_with(P{1}, V{10});
    Entity p = w.spawn_with(P{2});
    Entity pvt = w.spawn_with(P{3}, V{30}, Tag{});
    w.spawn_with(V{40});

    std::set<int> seen;
    Query<Read<P>> q1(w);
    q1.each([&](Entity, const P& x) { seen.insert(x.v); });
    CHECK(seen == (std::set<int>{1, 2, 3}));

    seen.clear();
    Query<Read<P>, Read<V>> q2(w);
    q2.without<Tag>();
    q2.each([&](Entity e, const P& x, const V&) {
        seen.insert(x.v);
        CHECK(e == pv);
    });
    CHECK(seen == (std::set<int>{1}));

    int with_v = 0, without_v = 0;
    Query<Read<P>, Opt<V>> q3(w);
    q3.each([&](Entity e, const P&, const V* v) {
        if (v) {
            ++with_v;
            CHECK(e == pv || e == pvt);
        } else {
            ++without_v;
            CHECK(e == p);
        }
    });
    CHECK_EQ(with_v, 2);
    CHECK_EQ(without_v, 1);

    Query<Read<P>> q4(w);
    q4.with<Tag>();
    CHECK_EQ(q4.count(), std::size_t(1));

    // Writes through a query land in storage.
    Query<Write<P>, Read<V>> q5(w);
    q5.each([](Entity, P& x, const V& v) { x.v += v.v; });
    CHECK_EQ(w.get<P>(pv)->v, 11);
    CHECK_EQ(w.get<P>(pvt)->v, 33);
    CHECK_EQ(w.get<P>(p)->v, 2);
}

static void cache_sees_new_archetypes() {
    World w;
    w.spawn_with(P{1});
    Query<Read<P>> q(w);
    CHECK_EQ(q.count(), std::size_t(1));
    std::size_t matched = q.matched_archetypes().size();
    // A brand-new archetype containing P appears after the query was used.
    w.spawn_with(P{2}, Extra{5});
    CHECK_EQ(q.count(), std::size_t(2));
    CHECK_EQ(q.matched_archetypes().size(), matched + 1);
    Entity e = w.spawn_with(P{3});
    w.add(e, Tag{});
    CHECK_EQ(q.count(), std::size_t(3));
}

// Hand-written change-detection expectations. Ticks are set explicitly so the
// expected answers are known exactly.
static void change_detection() {
    World w;
    w.set_tick(10);
    Entity a = w.spawn_with(P{1}, V{1});
    Entity b = w.spawn_with(P{2}, V{2});
    CHECK_EQ(w.added_tick(a, w.id_of<P>()), 10u);
    CHECK_EQ(w.changed_tick(a, w.id_of<P>()), 10u);

    auto collect_changed = [&](Tick last_run) {
        std::set<std::uint32_t> s;
        Query<Read<P>> q(w);
        q.changed<P>();
        q.each(100, last_run, [&](Entity e, const P&) { s.insert(e.index); });
        return s;
    };
    auto collect_added = [&](Tick last_run) {
        std::set<std::uint32_t> s;
        Query<Read<P>> q(w);
        q.added<P>();
        q.each(100, last_run, [&](Entity e, const P&) { s.insert(e.index); });
        return s;
    };
    CHECK(collect_changed(9) == (std::set<std::uint32_t>{a.index, b.index}));
    CHECK(collect_changed(10).empty());  // "since" is exclusive

    // Mutable access at tick 12 marks only that entity.
    w.get_mut<P>(b, 12)->v = 20;
    CHECK_EQ(w.changed_tick(b, w.id_of<P>()), 12u);
    CHECK_EQ(w.changed_tick(a, w.id_of<P>()), 10u);
    CHECK(collect_changed(10) == (std::set<std::uint32_t>{b.index}));
    CHECK(collect_added(10).empty());  // a change is not an addition

    // Read access never marks; write access through a query marks every visited row.
    { Query<Read<V>> q(w); q.each(13, 0, [](Entity, const V&) {}); }
    CHECK_EQ(w.changed_tick(a, w.id_of<V>()), 10u);
    { Query<Write<V>> q(w); q.each(14, 0, [](Entity, V&) {}); }
    CHECK_EQ(w.changed_tick(a, w.id_of<V>()), 14u);
    CHECK_EQ(w.added_tick(a, w.id_of<V>()), 10u);

    // Ticks survive archetype moves; a newly added component gets the current tick.
    w.set_tick(15);
    w.add(a, Tag{});
    CHECK_EQ(w.added_tick(a, w.id_of<Tag>()), 15u);
    CHECK_EQ(w.added_tick(a, w.id_of<P>()), 10u);
    CHECK_EQ(w.changed_tick(a, w.id_of<V>()), 14u);
    // Overwriting with add() counts as a change, not an addition.
    w.set_tick(16);
    w.add(a, P{5});
    CHECK_EQ(w.changed_tick(a, w.id_of<P>()), 16u);
    CHECK_EQ(w.added_tick(a, w.id_of<P>()), 10u);
    // remove + add counts as a fresh addition.
    w.set_tick(17);
    w.remove<P>(b);
    w.add(b, P{9});
    CHECK(collect_added(16) == (std::set<std::uint32_t>{b.index}));
    CHECK(collect_changed(15) == (std::set<std::uint32_t>{a.index, b.index}));
}

// A structural change made directly while a query iterates would invalidate
// the chunk pointers it holds; it must throw instead of corrupting memory.
static void structural_changes_while_iterating_throw() {
    World w;
    std::vector<Entity> es;
    for (int i = 0; i < 50; ++i) es.push_back(w.spawn_with(P{i}));
    Query<Read<P>> q(w);
    int thrown = 0;
    q.each([&](Entity e, const P& p) {
        auto attempt = [&](auto f) {
            try {
                f();
            } catch (const std::logic_error&) {
                ++thrown;
            }
        };
        if (p.v == 3) attempt([&] { w.spawn_with(P{100}); });
        if (p.v == 4) attempt([&] { w.despawn(e); });
        if (p.v == 5) attempt([&] { w.add(e, V{1}); });
        if (p.v == 6) attempt([&] { w.add(e, P{7}); });  // overwrites in place: not structural, allowed
    });
    CHECK_EQ(thrown, 3);
    CHECK_EQ(w.entity_count(), 50u);
    CHECK(!w.iterating());
    CHECK(w.check_invariants().empty());
    // Deferred through a command buffer it works.
    CommandBuffer cb(w);
    q.each([&](Entity e, const P& p) {
        if (p.v % 2) cb.despawn(e);
    });
    cb.apply(w, w.tick());
    CHECK_EQ(w.entity_count(), 24u);  // 25 odd values, plus the 6 that became 7
    w.spawn_with(P{1});  // and the world is usable again afterwards
    CHECK(w.check_invariants().empty());
}

int main() {
    structural_changes_while_iterating_throw();
    filters();
    cache_sees_new_archetypes();
    change_detection();
    return check_report("query");
}
