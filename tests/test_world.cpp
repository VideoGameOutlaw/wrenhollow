#include <cstdint>
#include <vector>

#include "check.hpp"
#include "wh/hierarchy.hpp"
#include "wh/query.hpp"
#include "wh/resources.hpp"
#include "wh/schedule.hpp"
#include "wh/world.hpp"

using namespace wh;

struct A { WH_COMPONENT(A); int v; };
struct B { WH_COMPONENT(B); double v; };
struct C { WH_COMPONENT(C); char tag[3]; };
struct Big { WH_COMPONENT(Big); float data[64]; };
struct Ping { WH_COMPONENT(Ping); int n; };
struct alignas(256) Wide { WH_COMPONENT(Wide); float v[64]; };

// Padding detection (compile time): saves and hashes copy component bytes.
struct PadMiddle { char a; int b; };
struct PadTail { double d; float f; };
struct PadNested { PadMiddle m; };
struct PadInArray { PadMiddle m[2]; };
struct NoPad { float x, y; std::uint32_t n; char tag[3]; char more; };
struct NoPadNested { Entity e; Transform2 t; std::uint64_t big[2]; };
static_assert(!padding_free_v<PadMiddle>);
static_assert(!padding_free_v<PadTail>);
static_assert(!padding_free_v<PadNested>);
static_assert(!padding_free_v<PadInArray>);
static_assert(padding_free_v<NoPad>);
static_assert(padding_free_v<NoPadNested>);
static_assert(padding_free_v<Wide>);
static_assert(padding_free_v<Node> && padding_free_v<LocalTransform> && padding_free_v<FrameClock>);

static void entities_and_generations() {
    World w;
    Entity a = w.spawn_with(A{1});
    Entity b = w.spawn_with(A{2});
    CHECK_EQ(a.index, 0u);
    CHECK_EQ(b.index, 1u);
    CHECK(w.alive(a));
    CHECK(w.despawn(a));
    CHECK(!w.alive(a));
    CHECK(!w.despawn(a));          // a stale handle does nothing
    CHECK(w.get<A>(a) == nullptr);
    Entity c = w.spawn_with(A{3});  // recycles slot 0 with a new generation
    CHECK_EQ(c.index, 0u);
    CHECK_EQ(c.gen, 1u);
    CHECK(!w.alive(a));
    CHECK(w.alive(c));
    CHECK_EQ(w.get<A>(c)->v, 3);
    CHECK_EQ(w.get<A>(b)->v, 2);  // b moved into row 0 of the archetype when a left; still found
    CHECK(w.check_invariants().empty());
}

static void archetype_moves_and_graph() {
    World w;
    Entity e = w.spawn_with(A{7});
    std::size_t before = w.archetype_count();
    w.add(e, B{2.5});
    CHECK_EQ(w.archetype_count(), before + 1);
    CHECK_EQ(w.get<A>(e)->v, 7);
    CHECK(w.get<B>(e)->v == 2.5);
    std::uint32_t ab = w.location(e).arch;
    w.remove<B>(e);
    CHECK(!w.has<B>(e));
    CHECK_EQ(w.get<A>(e)->v, 7);
    w.add(e, B{1.0});
    CHECK_EQ(w.location(e).arch, ab);  // same archetype through the cached edge
    CHECK_EQ(w.archetype_count(), before + 1);
    // Adding the same set in another order lands in the same archetype.
    Entity f = w.spawn_with(B{1.0}, A{1});
    CHECK_EQ(w.location(f).arch, ab);
    // Removing a component the entity lacks is a no-op.
    CHECK(!w.remove<C>(e));
    CHECK(w.check_invariants().empty());
}

static void chunking_and_swap_remove() {
    World w;
    std::vector<Entity> es;
    for (int i = 0; i < 1000; ++i) es.push_back(w.spawn_with(Big{{float(i)}}, A{i}));
    const Archetype& arch = w.archetype(w.location(es[0]).arch);
    CHECK(arch.chunk_capacity() < 100);  // Big is 256 bytes, so many chunks
    CHECK(arch.chunk_count() > 10);
    // Remove every third entity; the others must keep their values.
    for (int i = 0; i < 1000; i += 3) w.despawn(es[std::size_t(i)]);
    for (int i = 0; i < 1000; ++i) {
        if (i % 3 == 0) continue;
        const A* a = w.get<A>(es[std::size_t(i)]);
        const Big* b = w.get<Big>(es[std::size_t(i)]);
        CHECK(a && a->v == i);
        CHECK(b && b->data[0] == float(i));
    }
    CHECK(w.check_invariants().empty());
}

// Components aligned beyond the 64-byte chunk alignment stay aligned in every row.
static void over_aligned_components() {
    World w;
    std::vector<Entity> es;
    for (int i = 0; i < 300; ++i) es.push_back(i % 2 ? w.spawn_with(A{i}, Wide{{float(i)}}) : w.spawn_with(Wide{{float(i)}}));
    bool aligned = true, values = true;
    for (int i = 0; i < 300; ++i) {
        const Wide* p = w.get<Wide>(es[std::size_t(i)]);
        aligned = aligned && reinterpret_cast<std::uintptr_t>(p) % 256 == 0;
        values = values && p->v[0] == float(i);
    }
    CHECK(aligned);
    CHECK(values);
    // The block itself must be requested with that alignment (large
    // allocations are often page-aligned anyway, which would hide the bug).
    CHECK_EQ(w.archetype(w.location(es[1]).arch).block_alignment(), std::size_t(256));
    CHECK(w.archetype(w.location(es[1]).arch).chunk_count() > 1);
    CHECK(w.check_invariants().empty());
}

static void hierarchy_and_transforms() {
    World w;
    register_hierarchy(w);
    Transform2 rot90{10, 0, 0, 1};  // at (10, 0), rotated a quarter turn
    Entity parent = w.spawn_with(LocalTransform{rot90}, GlobalTransform{});
    Entity child = w.spawn_with(LocalTransform{{5, 0, 1, 0}}, GlobalTransform{});
    Entity grandchild = w.spawn_with(LocalTransform{{0, 2, 1, 0}}, GlobalTransform{});
    CHECK(set_parent(w, child, parent));
    CHECK(set_parent(w, grandchild, child));
    CHECK(!set_parent(w, parent, grandchild));  // would be a cycle
    propagate_transforms(w, w.tick(), nullptr);
    const Transform2& c = w.get<GlobalTransform>(child)->t;
    CHECK(c.x == 10 && c.y == 5);  // (5,0) rotated by 90 degrees is (0,5)
    const Transform2& g = w.get<GlobalTransform>(grandchild)->t;
    CHECK(g.x == 8 && g.y == 5);  // (0,2) rotated is (-2,0)
    CHECK_EQ(children(w, parent).size(), std::size_t(1));
    Entity second = w.spawn_with(LocalTransform{}, GlobalTransform{});
    set_parent(w, second, parent);
    auto kids = children(w, parent);
    CHECK(kids.size() == 2 && kids[0] == child && kids[1] == second);
    // Re-parenting detaches from the old parent.
    set_parent(w, second, child);
    CHECK_EQ(children(w, parent).size(), std::size_t(1));
    CHECK_EQ(children(w, child).size(), std::size_t(2));
    despawn_recursive(w, child);
    CHECK(!w.alive(child) && !w.alive(grandchild) && !w.alive(second));
    CHECK(w.alive(parent));
    CHECK(children(w, parent).empty());
    CHECK(w.check_invariants().empty());
}

// A plain despawn of a parent or a child must not leave Nodes pointing at the
// dead handle (children() and propagate_transforms used to dereference them).
static void despawn_unlinks_hierarchy() {
    World w;
    register_hierarchy(w);
    auto spawn = [&] { return w.spawn_with(LocalTransform{{1, 0, 1, 0}}, GlobalTransform{}); };
    Entity root = spawn(), a = spawn(), b = spawn(), c = spawn(), a1 = spawn();
    set_parent(w, a, root);
    set_parent(w, b, root);
    set_parent(w, c, root);
    set_parent(w, a1, a);
    w.despawn(b);  // middle child
    auto kids = children(w, root);
    CHECK(kids.size() == 2 && kids[0] == a && kids[1] == c);
    w.despawn(c);  // last child
    kids = children(w, root);
    CHECK(kids.size() == 1 && kids[0] == a);
    CHECK(w.get<Node>(root)->last_child == a);
    w.despawn(a);  // a parent: its child becomes a root
    CHECK(children(w, root).empty());
    CHECK(w.alive(a1));
    CHECK(!w.get<Node>(a1)->parent.valid());
    propagate_transforms(w, w.tick(), nullptr);
    CHECK(w.get<GlobalTransform>(a1)->t.x == 1.0f);  // its own local transform, as a root
    // Re-parenting still works on the cleaned-up links.
    CHECK(set_parent(w, a1, root));
    CHECK(children(w, root).size() == 1);
    // set_parent alone (without register_hierarchy) also cleans up.
    World v;
    Entity p = v.spawn_with(LocalTransform{}), q = v.spawn_with(LocalTransform{});
    set_parent(v, q, p);
    v.despawn(q);
    CHECK(children(v, p).empty());
    CHECK(w.check_invariants().empty());
}

static void resources_and_events() {
    World w;
    w.insert_resource(Events<Ping>{});
    auto& ev = w.res<Events<Ping>>();
    ev.send(Ping{1});
    ev.send(Ping{2});
    CHECK_EQ(ev.read().size(), std::size_t(0));  // not visible in the same frame
    w.end_frame();
    CHECK_EQ(ev.read().size(), std::size_t(2));
    CHECK_EQ(ev.read()[1].n, 2);
    ev.send(Ping{3});
    w.end_frame();
    CHECK_EQ(ev.read().size(), std::size_t(1));  // frame-old events are dropped
    CHECK_EQ(ev.read()[0].n, 3);
    w.end_frame();
    CHECK(ev.read().empty());
    CHECK(w.resource<A>() == nullptr);
}

int main() {
    entities_and_generations();
    archetype_moves_and_graph();
    chunking_and_swap_remove();
    over_aligned_components();
    hierarchy_and_transforms();
    despawn_unlinks_hierarchy();
    resources_and_events();
    return check_report("world");
}
