#include <cstdio>
#include <stdexcept>
#include <vector>

#include "check.hpp"
#include "sim/scene.hpp"
#include "wh/commands.hpp"
#include "wh/resources.hpp"
#include "wh/rng.hpp"
#include "wh/serialize.hpp"

using namespace wh;

struct A { WH_COMPONENT(A); int v; };
struct B { WH_COMPONENT(B); float x, y; };
struct Score { WH_COMPONENT(Score); int points; };
struct A2 { static constexpr const char* kName = "A"; long long v; };  // same name, other size

template <class F>
static bool throws(F f) {
    try {
        f();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

static void round_trip() {
    World w;
    w.insert_resource(Score{7});
    w.insert_resource(Events<A>{});
    std::vector<Entity> es;
    for (int i = 0; i < 300; ++i) es.push_back(w.spawn_with(A{i}));
    for (int i = 0; i < 300; i += 2) w.add(es[std::size_t(i)], B{float(i), 1});
    for (int i = 0; i < 300; i += 7) w.despawn(es[std::size_t(i)]);
    w.res<Events<A>>().send(A{99});
    auto bytes = save_world(w);

    World fresh;
    fresh.component_id<A>();
    fresh.component_id<B>();
    fresh.insert_resource(Score{0});
    fresh.insert_resource(Events<A>{});
    load_world(fresh, bytes);
    CHECK(save_world(fresh) == bytes);
    CHECK_EQ(fresh.res<Score>().points, 7);
    CHECK_EQ(fresh.entity_count(), w.entity_count());
    for (int i = 0; i < 300; ++i) {
        Entity e = es[std::size_t(i)];
        CHECK_EQ(fresh.alive(e), w.alive(e));
        if (!w.alive(e)) continue;
        CHECK_EQ(fresh.get<A>(e)->v, i);
        CHECK_EQ(fresh.has<B>(e), (i % 2 == 0));
    }
    // The allocator state comes back too: the next spawn reuses the same slot.
    CHECK(fresh.spawn_with(A{0}) == w.spawn_with(A{0}));
    fresh.end_frame();
    CHECK_EQ(fresh.res<Events<A>>().read().size(), std::size_t(1));

    // Loading into a world that already has entities replaces them.
    World busy;
    busy.component_id<B>();
    busy.component_id<A>();  // registered in another order: ids differ, names match
    busy.insert_resource(Score{1});
    busy.insert_resource(Events<A>{});
    for (int i = 0; i < 50; ++i) busy.spawn_with(B{0, 0});
    load_world(busy, bytes);
    CHECK_EQ(busy.entity_count(), w.entity_count() - 1);
    CHECK_EQ(busy.get<A>(es[1])->v, 1);
    CHECK(busy.get<B>(es[2])->x == 2.0f);
}

static void rejects_bad_input() {
    World w;
    w.spawn_with(A{1});
    auto bytes = save_world(w);
    World other;
    other.component_id<A2>();
    CHECK(throws([&] { load_world(other, bytes); }));  // schema mismatch
    World missing;
    CHECK(throws([&] { load_world(missing, bytes); }));  // unregistered component
    auto bad_version = bytes;
    bad_version[4] = 99;
    World ok;
    ok.component_id<A>();
    CHECK(throws([&] { load_world(ok, bad_version); }));
    auto truncated = bytes;
    truncated.resize(truncated.size() - 3);
    CHECK(throws([&] { load_world(ok, truncated); }));
    auto magic = bytes;
    magic[0] = 'X';
    CHECK(throws([&] { load_world(ok, magic); }));
}

// Corrupt saves (truncated, bytes flipped, counts set to huge values) must
// throw std::runtime_error and leave the world exactly as it was. Run under
// ASan/UBSan in CI, so an out-of-bounds read or a giant allocation fails too.
static void malformed_saves_are_rejected_cleanly() {
    auto make = [](World& w) {
        w.component_id<A>();
        w.component_id<B>();
        w.insert_resource(Score{0});
        w.insert_resource(Events<A>{});
    };
    World src;
    make(src);
    std::vector<Entity> es;
    for (int i = 0; i < 40; ++i) es.push_back(src.spawn_with(A{i}));
    for (int i = 0; i < 40; i += 3) src.add(es[std::size_t(i)], B{float(i), 2});
    for (int i = 0; i < 40; i += 5) src.despawn(es[std::size_t(i)]);
    src.res<Events<A>>().send(A{5});
    const auto good = save_world(src);

    World w;
    make(w);
    for (int i = 0; i < 7; ++i) w.spawn_with(B{1, 1});
    const auto before = save_world(w);
    Rng rng(42);
    int rejected = 0, accepted = 0, wrong = 0;
    auto attempt = [&](const std::vector<std::uint8_t>& bytes) {
        // An accepted load may legitimately create archetypes, so compare
        // against the state right before this attempt.
        const auto prior = save_world(w);
        try {
            load_world(w, bytes);
            ++accepted;
            if (!w.check_invariants().empty()) ++wrong;
            load_world(w, before);  // back to the reference entities
        } catch (const std::runtime_error&) {
            ++rejected;
            if (save_world(w) != prior) ++wrong;
        }
    };
    for (std::size_t n = 0; n < good.size(); n += (n < 64 ? 1 : 7)) attempt(std::vector<std::uint8_t>(good.begin(), good.begin() + std::ptrdiff_t(n)));
    for (int t = 0; t < 600; ++t) {
        auto bytes = good;
        std::size_t at = rng.below(std::uint32_t(bytes.size()));
        bytes[at] = std::uint8_t(bytes[at] ^ (1u << rng.below(8)));
        attempt(bytes);
    }
    for (std::size_t at = 0; at + 4 <= good.size(); ++at) {
        auto bytes = good;
        for (int k = 0; k < 4; ++k) bytes[at + std::size_t(k)] = 0xff;
        attempt(bytes);
    }
    std::printf("malformed saves: %d rejected, %d accepted\n", rejected, accepted);
    CHECK(rejected > 1000);
    CHECK_EQ(wrong, 0);
    CHECK(w.entity_count() == 7);
}

// A slot whose generation would wrap is retired instead, and save/load keeps
// it retired. No live handle may carry the command-buffer placeholder
// generation, or a buffer would mistake it for one of its own spawns.
static void generations_retire_instead_of_wrapping() {
    World w;
    w.component_id<A>();
    w.component_id<B>();
    w.restore_allocator({kRetiredGen - 1}, {0});
    Entity old = w.spawn_with(A{1});
    CHECK_EQ(old.gen, kRetiredGen - 1);
    CHECK(w.despawn(old));
    Entity next = w.spawn_with(A{2});
    CHECK_EQ(next.index, 1u);  // slot 0 is retired, not reused
    CHECK_EQ(next.gen, 0u);
    CHECK(w.check_invariants().empty());
    CommandBuffer cb(w);
    Entity pending = cb.spawn(A{3});
    cb.add(next, B{1, 1});
    auto spawned = cb.apply(w, w.tick());
    CHECK(pending.gen == CommandBuffer::kPendingGen);
    CHECK(w.has<B>(next));
    CHECK(!w.has<B>(spawned[0]));
    World copy;
    copy.component_id<A>();
    copy.component_id<B>();
    load_world(copy, save_world(w));
    CHECK(copy.spawn_with(A{4}).index == 3u);  // still retired after a round trip
}

// Snapshot N frames, roll back, re-simulate: the result is bit-identical.
static void rollback(const char* scene_name) {
    auto scene = sim::make_scene(scene_name, 5, 0);
    JobPool pool(4);
    SnapshotRing ring(16);
    std::vector<std::uint64_t> hashes;
    const int frames = 80;
    for (int f = 0; f < frames; ++f) {
        ring.push(std::uint64_t(f), scene->world);
        scene->step(&pool);
        hashes.push_back(world_hash(scene->world));
    }
    CHECK_EQ(ring.size(), std::size_t(16));
    CHECK(!ring.restore(10, scene->world));  // too old
    int from = frames - 12;
    CHECK(ring.restore(std::uint64_t(from), scene->world));
    bool same = true;
    for (int f = from; f < frames; ++f) {
        scene->step(&pool);
        same = same && world_hash(scene->world) == hashes[std::size_t(f)];
    }
    CHECK(same);
    // Restore again and re-simulate on one thread: still identical.
    CHECK(ring.restore(std::uint64_t(from), scene->world));
    for (int f = from; f < frames; ++f) scene->step(nullptr);
    CHECK(world_hash(scene->world) == hashes.back());
}

int main() {
    round_trip();
    rejects_bad_input();
    malformed_saves_are_rejected_cleanly();
    generations_retire_instead_of_wrapping();
    rollback("boids");
    rollback("physics");
    return check_report("serialize");
}
