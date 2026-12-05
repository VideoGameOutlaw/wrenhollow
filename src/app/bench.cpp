// Benchmarks. Every figure is the best of several runs measured with
// steady_clock; the machine this runs on may be busy, so read them as rough.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <vector>

#include "ref/reference_ecs.hpp"
#include "sim/scene.hpp"
#include "wh/commands.hpp"
#include "wh/serialize.hpp"

namespace {

using namespace wh;
using Clock = std::chrono::steady_clock;

struct BPos { WH_COMPONENT(BPos); float x, y; };
struct BVel { WH_COMPONENT(BVel); float x, y; };
struct BMass { WH_COMPONENT(BMass); float m; };
struct BHealth { WH_COMPONENT(BHealth); float hp, armor, regen, pad; };
struct BTag { WH_COMPONENT(BTag); std::uint32_t v; };

// The array-of-structs baseline holds the same fields in one struct.
struct Aos {
    float px, py, vx, vy, m, hp, armor, regen, pad;
};

double best_ms(int reps, const std::function<void()>& f) {
    double best = 1e300;
    for (int r = 0; r < reps; ++r) {
        auto t0 = Clock::now();
        f();
        best = std::min(best, std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
    }
    return best;
}

volatile float g_sink;

void bench_iteration(std::size_t n, int reps) {
    World w;
    for (std::size_t i = 0; i < n; ++i) {
        float f = float(i % 1000);
        w.spawn_with(BPos{f, f}, BVel{1, 2}, BMass{1.5f}, BHealth{100, 1, 0, 0});
    }
    std::vector<Aos> aos(n);
    for (std::size_t i = 0; i < n; ++i) aos[i] = {float(i % 1000), float(i % 1000), 1, 2, 1.5f, 100, 1, 0, 0};
    const float dt = 0.016f;

    Query<Read<BPos>> q1(w);
    Query<Write<BPos>, Read<BVel>> q2(w);
    Query<Write<BPos>, Read<BVel>, Read<BMass>> q3(w);
    double e1 = best_ms(reps, [&] {
        float s = 0;
        q1.each([&](Entity, const BPos& p) { s += p.x; });
        g_sink = s;
    });
    double e2 = best_ms(reps, [&] {
        q2.each([&](Entity, BPos& p, const BVel& v) {
            p.x += v.x * dt;
            p.y += v.y * dt;
        });
    });
    double e3 = best_ms(reps, [&] {
        q3.each([&](Entity, BPos& p, const BVel& v, const BMass& m) {
            p.x += v.x * dt * m.m;
            p.y += v.y * dt * m.m;
        });
    });
    double a1 = best_ms(reps, [&] {
        float s = 0;
        for (const Aos& a : aos) s += a.px;
        g_sink = s;
    });
    double a2 = best_ms(reps, [&] {
        for (Aos& a : aos) {
            a.px += a.vx * dt;
            a.py += a.vy * dt;
        }
    });
    double a3 = best_ms(reps, [&] {
        for (Aos& a : aos) {
            a.px += a.vx * dt * a.m;
            a.py += a.vy * dt * a.m;
        }
    });

    // The naive reference on a tenth of the entities (it is far slower).
    std::size_t rn = n / 10;
    ref::ReferenceEcs r;
    ComponentId cp = w.id_of<BPos>(), cv = w.id_of<BVel>(), cm = w.id_of<BMass>();
    for (std::size_t i = 0; i < rn; ++i) {
        BPos p{1, 1};
        BVel v{1, 2};
        BMass m{1.5f};
        std::map<ComponentId, ref::ReferenceEcs::Value> comps;
        comps[cp].assign(reinterpret_cast<std::uint8_t*>(&p), reinterpret_cast<std::uint8_t*>(&p) + sizeof p);
        comps[cv].assign(reinterpret_cast<std::uint8_t*>(&v), reinterpret_cast<std::uint8_t*>(&v) + sizeof v);
        comps[cm].assign(reinterpret_cast<std::uint8_t*>(&m), reinterpret_cast<std::uint8_t*>(&m) + sizeof m);
        r.spawn(comps);
    }
    auto ref_pass = [&](int k) {
        return best_ms(reps, [&] {
            float s = 0;
            for (auto& [bits, comps] : r.entities) {
                auto ip = comps.find(cp);
                if (ip == comps.end()) continue;
                auto* p = reinterpret_cast<BPos*>(ip->second.data());
                if (k == 1) {
                    s += p->x;
                    continue;
                }
                auto iv = comps.find(cv);
                if (iv == comps.end()) continue;
                auto* v = reinterpret_cast<BVel*>(iv->second.data());
                float m = 1;
                if (k == 3) {
                    auto im = comps.find(cm);
                    if (im == comps.end()) continue;
                    m = reinterpret_cast<BMass*>(im->second.data())->m;
                }
                p->x += v->x * dt * m;
                p->y += v->y * dt * m;
            }
            g_sink = s;
        });
    };
    double r1 = ref_pass(1), r2 = ref_pass(2), r3 = ref_pass(3);
    auto rate = [](std::size_t count, double ms) { return double(count) / (ms / 1000.0) / 1e6; };
    std::printf("\nIteration throughput, million entities per second (%zu entities, reference %zu)\n", n, rn);
    std::printf("  %-28s %10s %10s %10s\n", "query", "ECS", "AoS", "reference");
    std::printf("  %-28s %10.0f %10.0f %10.1f\n", "1 component (read)", rate(n, e1), rate(n, a1), rate(rn, r1));
    std::printf("  %-28s %10.0f %10.0f %10.1f\n", "2 components (pos += vel)", rate(n, e2), rate(n, a2), rate(rn, r2));
    std::printf("  %-28s %10.0f %10.0f %10.1f\n", "3 components (with mass)", rate(n, e3), rate(n, a3), rate(rn, r3));
}

void bench_structural(std::size_t n, int reps) {
    World w;
    std::vector<Entity> es;
    for (std::size_t i = 0; i < n; ++i) es.push_back(w.spawn_with(BPos{1, 1}, BVel{1, 1}));
    double add = best_ms(reps, [&] {
        for (Entity e : es) w.add(e, BTag{1});
        for (Entity e : es) w.remove<BTag>(e);
    });
    CommandBuffer cb(w);
    double cmd = best_ms(reps, [&] {
        for (Entity e : es) cb.add(e, BTag{1});
        cb.apply(w, w.tick());
        for (Entity e : es) cb.remove<BTag>(e);
        cb.apply(w, w.tick());
    });
    double spawn = best_ms(reps, [&] {
        std::vector<Entity> tmp;
        tmp.reserve(n);
        for (std::size_t i = 0; i < n; ++i) tmp.push_back(w.spawn_with(BPos{1, 1}, BVel{1, 1}, BMass{1}));
        for (Entity e : tmp) w.despawn(e);
    });
    std::printf("\nStructural changes (%zu entities with 2 components)\n", n);
    std::printf("  add + remove a component, direct      %7.1f ns per pair\n", add * 1e6 / double(n));
    std::printf("  add + remove through command buffers  %7.1f ns per pair\n", cmd * 1e6 / double(n));
    std::printf("  spawn (3 components) + despawn        %7.1f ns per pair\n", spawn * 1e6 / double(n));
}

void bench_scheduler(int reps) {
    std::printf("\nScheduler overhead, 16 empty systems, microseconds per frame\n");
    for (int independent = 0; independent < 2; ++independent)
        for (unsigned threads : {1u, 4u}) {
            World w;
            Schedule s(1);
            for (int i = 0; i < 16; ++i) {
                SystemDesc d;
                d.name = "s" + std::to_string(i);
                if (!independent) d.writes = access<BPos>();
                d.fn = [](SystemContext&) {};
                s.add(std::move(d));
            }
            JobPool pool(threads);
            s.build();
            const int frames = 2000;
            double ms = best_ms(reps, [&] {
                for (int f = 0; f < frames; ++f) s.run(w, &pool);
            });
            std::printf("  %-34s %u thread%s %8.2f\n", independent ? "independent (all may run at once)" : "chain (all write one component)",
                        threads, threads == 1 ? " " : "s", ms * 1000.0 / frames);
        }
}

void bench_scaling(int prey, int frames, int reps) {
    std::printf("\nBoids scaling (%d prey, %d frames, whole frame including serial systems)\n", prey, frames);
    double base = 0;
    unsigned long long first_hash = 0;
    for (unsigned threads : {1u, 2u, 4u}) {
        unsigned long long hash = 0;
        double ms = best_ms(reps, [&] {
            auto scene = sim::make_boids(3, prey);
            JobPool pool(threads);
            for (int f = 0; f < frames; ++f) scene->step(&pool);
            hash = world_hash(scene->world);
        });
        if (threads == 1) {
            base = ms;
            first_hash = hash;
        }
        std::printf("  %u thread%s %8.2f ms/frame  speed-up %.2fx  hash %016llx%s\n", threads, threads == 1 ? " " : "s",
                    ms / frames, base / ms, hash, hash == first_hash ? "" : "  MISMATCH");
    }
}

}  // namespace

int run_bench(bool quick) {
    int reps = quick ? 2 : 5;
    bench_iteration(quick ? 200000 : 1000000, reps);
    bench_structural(quick ? 20000 : 100000, reps);
    bench_scheduler(quick ? 1 : 3);
    bench_scaling(quick ? 1500 : 4000, quick ? 60 : 200, quick ? 1 : 3);
    return 0;
}
