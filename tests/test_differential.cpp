// Randomized differential test: the archetype engine and the naive reference
// ECS receive the same operations (direct and through command buffers) and
// must agree on every query, every value and every handle.
#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <memory>

#include "check.hpp"
#include "ref/reference_ecs.hpp"
#include "wh/commands.hpp"
#include "wh/query.hpp"
#include "wh/rng.hpp"

using namespace wh;

struct C0 { WH_COMPONENT(C0); std::uint8_t v; };
struct C1 { WH_COMPONENT(C1); std::uint32_t v; };
struct C2 { WH_COMPONENT(C2); std::uint64_t v; };
struct C3 { WH_COMPONENT(C3); std::uint32_t v[3]; };
struct C4 { WH_COMPONENT(C4); std::uint64_t v[2]; };
struct C5 { WH_COMPONENT(C5); std::uint8_t v[40]; };

constexpr int kTypes = 6;

struct Harness {
    World w;
    ref::ReferenceEcs r;
    Rng rng{2026, 1};
    std::vector<Entity> handles;  // alive and dead handles both, to exercise stale ids
    std::uint32_t sizes[kTypes];
    std::vector<std::uint32_t> prev_gens;
    std::vector<std::unique_ptr<Query<Opt<C1>>>> queries;
    std::vector<std::pair<std::vector<ComponentId>, std::vector<ComponentId>>> filters;

    Harness() {
        w.component_id<C0>();
        w.component_id<C1>();
        w.component_id<C2>();
        w.component_id<C3>();
        w.component_id<C4>();
        w.component_id<C5>();
        for (int i = 0; i < kTypes; ++i) sizes[i] = w.component_infos()[std::size_t(i)].size;
        // Long-lived queries, created before most archetypes exist.
        for (int q = 0; q < 10; ++q) {
            std::vector<ComponentId> with, without;
            for (ComponentId c = 0; c < kTypes; ++c) {
                std::uint32_t roll = rng.below(6);
                if (roll == 0) with.push_back(c);
                if (roll == 1) without.push_back(c);
            }
            auto query = std::make_unique<Query<Opt<C1>>>(w);
            for (ComponentId c : with) query->with_id(c);
            for (ComponentId c : without) query->without_id(c);
            queries.push_back(std::move(query));
            filters.emplace_back(with, without);
        }
    }

    ref::ReferenceEcs::Value random_value(ComponentId c) {
        ref::ReferenceEcs::Value v(sizes[c]);
        for (auto& b : v) b = std::uint8_t(rng.next_u32());
        return v;
    }
    Entity pick() {
        if (handles.empty()) return Entity{};
        return handles[rng.below(std::uint32_t(handles.size()))];
    }

    void spawn() {
        std::map<ComponentId, ref::ReferenceEcs::Value> comps;
        for (ComponentId c = 0; c < kTypes; ++c)
            if (rng.below(3) == 0) comps[c] = random_value(c);
        std::vector<std::pair<ComponentId, const void*>> parts;
        for (auto& [c, v] : comps) parts.emplace_back(c, v.data());
        Entity a = w.spawn_raw(parts.data(), parts.size(), w.tick());
        Entity b = r.spawn(comps);
        CHECK(a == b);
        if (handles.size() < 4000) {
            handles.push_back(a);
        } else {
            // Keep the population bounded: the evicted handle's entity goes away.
            Entity& slot = handles[rng.below(4000)];
            CHECK_EQ(w.despawn(slot), r.despawn(slot));
            slot = a;
        }
    }

    void step() {
        std::uint32_t op = rng.below(100);
        Entity e = pick();
        if (op < 18 || handles.empty()) {
            spawn();
        } else if (op < 32) {
            CHECK_EQ(w.despawn(e), r.despawn(e));
        } else if (op < 55) {
            auto c = ComponentId(rng.below(kTypes));
            auto v = random_value(c);
            w.add_raw(e, c, v.data(), w.tick());
            r.add(e, c, v);
        } else if (op < 75) {
            auto c = ComponentId(rng.below(kTypes));
            CHECK_EQ(w.remove_raw(e, c), r.remove(e, c));
        } else if (op < 90) {
            auto c = ComponentId(rng.below(kTypes));
            void* p = w.get_mut_raw(e, c, w.tick());
            const auto* rv = r.get(e, c);
            CHECK_EQ(p != nullptr, rv != nullptr);
            if (p && rv) {
                CHECK(std::memcmp(p, rv->data(), rv->size()) == 0);
                auto v = random_value(c);
                std::memcpy(p, v.data(), v.size());
                r.add(e, c, v);
            }
        } else if (op < 97) {
            command_batch();
        } else {
            CHECK_EQ(w.alive(e), r.alive(e));
        }
        w.advance_tick();
    }

    // A batch of deferred commands, mirrored into the reference in order.
    void command_batch() {
        CommandBuffer cb(w);
        std::vector<std::function<void()>> mirror;
        std::uint32_t n = 1 + rng.below(12);
        for (std::uint32_t i = 0; i < n; ++i) {
            Entity e = pick();
            auto c = ComponentId(rng.below(kTypes));
            std::uint32_t kind = rng.below(3);
            if (kind == 0) {
                auto v = random_value(c);
                cb.add_raw(e, c, v.data(), sizes[c]);
                mirror.push_back([this, e, c, v] { r.add(e, c, v); });
            } else if (kind == 1) {
                cb.remove_raw(e, c);
                mirror.push_back([this, e, c] { r.remove(e, c); });
            } else {
                cb.despawn(e);
                mirror.push_back([this, e] { r.despawn(e); });
            }
        }
        cb.apply(w, w.tick());
        for (auto& m : mirror) m();
    }

    void compare_queries() {
        for (std::size_t q = 0; q < queries.size(); ++q) {
            std::vector<Entity> got;
            bool values_ok = true;
            ComponentId c1 = w.id_of<C1>();
            queries[q]->each(w.tick(), 0, [&](Entity e, const C1* v) {
                got.push_back(e);
                const auto* rv = r.get(e, c1);
                if ((v != nullptr) != (rv != nullptr)) values_ok = false;
                if (v && rv && std::memcmp(v, rv->data(), sizeof(C1)) != 0) values_ok = false;
            });
            std::sort(got.begin(), got.end());
            auto want = r.query(filters[q].first, filters[q].second);
            CHECK(got == want);
            CHECK(values_ok);
        }
    }

    void compare_all_values() {
        bool ok = true;
        for (const auto& [bits, comps] : r.entities) {
            Entity e = Entity::from_bits(bits);
            if (!w.alive(e)) ok = false;
            for (ComponentId c = 0; c < kTypes; ++c) {
                const void* p = w.get_raw(e, c);
                auto it = comps.find(c);
                if ((p != nullptr) != (it != comps.end())) ok = false;
                if (p && it != comps.end() && std::memcmp(p, it->second.data(), it->second.size()) != 0) ok = false;
            }
        }
        CHECK(ok);
        CHECK_EQ(w.entity_count(), std::uint32_t(r.entities.size()));
        std::string bad = w.check_invariants();
        if (!bad.empty()) std::fprintf(stderr, "invariant: %s\n", bad.c_str());
        CHECK(bad.empty());
        // Generations never go down, and match the reference allocator.
        const auto& gens = w.generations();
        bool mono = gens.size() >= prev_gens.size();
        for (std::size_t i = 0; i < prev_gens.size() && mono; ++i) mono = gens[i] >= prev_gens[i];
        CHECK(mono);
        CHECK(gens == r.generations());
        prev_gens = gens;
    }
};

int main() {
    long ops = long(2000000 * test_scale());
    Harness h;
    int before = check::failures;
    for (long i = 1; i <= ops; ++i) {
        h.step();
        if (i % 1000 == 0) h.compare_queries();
        if (i % 20000 == 0) h.compare_all_values();
        if (check::failures > before + 20) break;  // stop the flood after a real failure
    }
    h.compare_queries();
    h.compare_all_values();
    std::printf("%ld operations, %u live entities, %zu archetypes\n", ops, h.w.entity_count(), h.w.archetype_count());
    return check_report("differential");
}
