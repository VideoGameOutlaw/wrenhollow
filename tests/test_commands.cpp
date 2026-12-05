#include "check.hpp"
#include "wh/commands.hpp"
#include "wh/hierarchy.hpp"

using namespace wh;

struct A { WH_COMPONENT(A); int v; };
struct B { WH_COMPONENT(B); int v; };

int main() {
    World w;
    w.component_id<A>();
    w.component_id<B>();
    register_hierarchy(w);
    Entity e = w.spawn_with(A{1});

    // Commands are deferred until apply.
    CommandBuffer cb(w);
    cb.add(e, B{2});
    CHECK(!w.has<B>(e));
    cb.apply(w, 5);
    CHECK(w.has<B>(e));
    CHECK_EQ(w.added_tick(e, w.id_of<B>()), 5u);
    CHECK(cb.empty());

    // Same frame: add then remove leaves the component absent ...
    Entity f = w.spawn_with(A{1});
    cb.add(f, B{3});
    cb.remove<B>(f);
    cb.apply(w, 6);
    CHECK(!w.has<B>(f));
    // ... and remove then add leaves it present with the new value.
    cb.remove<A>(f);
    cb.add(f, A{42});
    cb.apply(w, 7);
    CHECK(w.has<A>(f));
    CHECK_EQ(w.get<A>(f)->v, 42);
    CHECK_EQ(w.added_tick(f, w.id_of<A>()), 7u);

    // Despawn then add: the add targets a dead handle and does nothing.
    cb.despawn(f);
    cb.add(f, B{1});
    cb.apply(w, 8);
    CHECK(!w.alive(f));

    // Placeholder handles from spawn resolve when applied, including in set_parent.
    Entity parent = cb.spawn(A{100}, LocalTransform{{1, 2, 1, 0}}, GlobalTransform{});
    Entity child = cb.spawn(B{200}, LocalTransform{{3, 0, 1, 0}}, GlobalTransform{});
    cb.set_parent(child, parent);
    cb.add(child, A{201});
    CHECK_EQ(parent.gen, CommandBuffer::kPendingGen);
    auto spawned = cb.apply(w, 9);
    CHECK_EQ(spawned.size(), std::size_t(2));
    CHECK_EQ(w.get<A>(spawned[0])->v, 100);
    CHECK_EQ(w.get<A>(spawned[1])->v, 201);
    CHECK(w.get<Node>(spawned[1])->parent == spawned[0]);
    propagate_transforms(w, 10, nullptr);
    CHECK(w.get<GlobalTransform>(spawned[1])->t.x == 4);

    // Recursive despawn through a buffer.
    cb.despawn_recursive(spawned[0]);
    cb.apply(w, 11);
    CHECK(!w.alive(spawned[0]) && !w.alive(spawned[1]));
    CHECK(w.check_invariants().empty());
    return check_report("commands");
}
