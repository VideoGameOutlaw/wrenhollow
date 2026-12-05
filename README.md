# Wrenhollow

Wrenhollow is a data-oriented entity-component-system engine core in dependency-free C++20 whose parallel scheduler produces bit-identical worlds on 1, 2 or 4 threads.

[Open the live demo](https://videogameoutlaw.github.io/wrenhollow/)

![A frame of the boids and predator ecosystem, drawn by the built-in software rasterizer](docs/boids.png)

> Built by Claude Opus 5.5, published as an experiment.

## Features

- **Archetype storage.** Entities with the same component set share a table. Tables are split into 16 KiB chunks; inside a chunk every component is its own contiguous column (structure of arrays), followed by two tick arrays for change detection.
- **Generational entity ids.** A handle is a slot index plus a generation. Despawning bumps the generation and pushes the slot on a LIFO free list, so stale handles stop resolving and slots are recycled. A slot whose generation reaches 2^32 - 1 is retired instead of wrapping around, so an old handle can never alias a new entity.
- **Archetype graph.** Adding or removing a component follows a cached edge to the target archetype and moves the row there. Edges are created on first use, in both directions.
- **Command buffers.** Systems record spawns, despawns, adds, removes and parent links while queries run; buffers are applied afterwards in a fixed order, and commands inside a buffer in recording order. Spawned entities get placeholder handles that later commands in the same buffer can use.
- **Queries.** `Read`, `Write`, `Opt`, `OptWrite` access plus `with`, `without`, `added` and `changed` filters. Each query caches its matching archetypes and only scans archetypes created since its last use. A direct spawn, despawn, add or remove while a query iterates throws `std::logic_error` instead of invalidating the iterator.
- **Change detection.** Every row of every column carries an added tick and a changed tick. Mutable access stamps the changed tick; `changed<T>()` and `added<T>()` select rows stamped after the system's previous run.
- **Resources and events.** Singleton resources keyed by type, and double-buffered events: what is sent in frame N is readable in frame N+1, then dropped.
- **Hierarchies.** Parent and sibling links in a `Node` component, children in insertion order, recursive despawn, and 2D transform propagation from roots down, with each root's subtree on its own job. A plain despawn unlinks the entity through a despawn hook: it leaves its parent's child list and its children become roots.
- **Scheduler.** Systems declare the types they read and write. Every conflicting pair is ordered, by explicit `before`/`after` constraints or else by registration order, and the resulting DAG runs on a work-stealing job pool (Chase-Lev deques, 4 threads by default). A cycle in the explicit constraints is reported with the systems on it, for example `x -> y -> z -> x`. Systems can be added after the first frame.
- **Determinism.** Same seed, same result on any thread count: see "How it works".
- **Save files and rollback.** A versioned binary format with a component schema (name, size, alignment) checked on load, a world hash, and a ring of N snapshots that can be restored and re-simulated. A malformed file is fully checked before the world is touched and is rejected with `std::runtime_error`, leaving the world as it was.
- **Padding check.** Saves and hashes copy component bytes, so registering a component (or storing a plain-data resource or event type) that has padding bytes is a compile error. See "How it works".
- **Sample simulations.** A boids flock on a spatial hash grid with predators that hunt, breed and starve; and 2D rigid bodies (circles and axis-aligned boxes) with impulses, friction, positional correction and sleeping. Frames are drawn by a small supersampling rasterizer and written by a PNG encoder with its own DEFLATE.
- **Replay page.** Canvas 2D, no build step: the recorded run, the archetype chunk layout, the system graph with per-system timings, and an inspector for any tapped boid.

![Rigid bodies settling; blue ones are asleep](docs/physics.png)

## How it works

**Storage.** An archetype's chunk is one block aligned to 64 bytes (or to the largest component alignment, if that is larger): the entity handles first, then for each component its values, its added ticks and its changed ticks. The row capacity is whatever fits in 16 KiB, so the prey table (four components, 36 bytes of values plus 8 bytes of ticks per component per row) holds 204 rows per chunk and the predator table 97. Row `r` lives in chunk `r / capacity` at slot `r % capacity`. Removing a row moves the last row into the hole (swap-remove) and updates the moved entity's location record; an empty trailing chunk is freed.

**Structural changes.** `World::add` looks up the target archetype on the source archetype's edge list. If the edge is new, it sorts the new signature, finds or creates that archetype, and stores the edge both ways. The row's values and ticks for shared components are copied across, the new component gets the current tick for both "added" and "changed", and the old row is swap-removed.

**Queries.** A query holds the ids of its components, its filters, the list of archetypes known to match, and how many of the world's archetypes it has already examined. Archetypes are never deleted, so new ones can only be appended; refreshing the cache is a scan of the tail. Iteration walks matched archetypes and their chunks, takes raw column pointers once per chunk, and calls the user function for each row. `par_each` hands chunks out as jobs.

**Scheduling and ticks.** `Schedule::build` adds explicit edges first, then for each conflicting pair `(i, j)` with `i < j` that is not already connected by a path it adds `i -> j`. A cycle is an error. A Kahn topological sort with lowest-index tie breaking gives a stable order. When a frame starts at world tick `B`, the system at topological position `p` stamps writes with `B + 1 + p`, command buffers apply at `B + 1 + n`, and the next frame starts at `B + 2 + n`. A system's "last run" is the same formula with the previous frame's base, which every world keeps in a `FrameClock` resource, so change detection survives save, load and rollback (including rollback to a snapshot taken before the first frame). The schedule remembers the position each system had when it last ran, so adding systems later, which shifts positions, does not make old systems miss changes; a newly added system sees everything on its first run.

**Why the result does not depend on the thread count.** Conflicting systems always run in the same order. Systems with no path between them touch disjoint data. Within `par_each`, a job only writes the rows of its own chunk. Structural changes are deferred and applied in topological order. Each system gets a fresh RNG seeded from the schedule seed, its index and the frame number. Ticks come from topological positions, not from wall-clock order. Simulation code uses only `+ - * /` and `sqrt` (correctly rounded by IEEE 754), and the build uses `-ffp-contract=off`, so no FMA contraction changes results between compilers. The tests hash the whole serialized world after 240 frames on 1, 2 and 4 threads and require equal hashes for both scenes; CI also compares the CLI hashes after 1,000 frames across thread counts and between a Release and an `-O0` build. All of these were checked locally with Apple clang; GCC itself was not available on the development machine, so GCC is exercised only in CI (every file was compiled alone against the libstdc++ 16 headers).

**Job system.** Each worker owns a fixed-capacity Chase-Lev deque (push and pop at the bottom, steal from the top with a compare-and-swap on `top`). It follows the C11 version by Le, Pop, Cohen and Zappa Nardelli (2013), with the two seq_cst fences replaced by seq_cst operations on `top` and `bottom`, which keeps the same store-load ordering and lets ThreadSanitizer reason about it. The race for the last element is decided by the CAS on `top` in both `pop` and `steal`. The buffer never grows: when a deque holds 4,095 jobs, `submit` runs the job inline instead, so there is no buffer swap to race with a thief. The thread that creates the pool is worker 0. Idle workers yield, then sleep on a condition variable guarded by an epoch counter. Destroying a pool joins the workers and then runs any job still queued, so no counter is left waiting.

**Padding check.** `std::has_unique_object_representations` rejects every `float`, so it cannot be used for components. Instead `padding_free_v<T>` counts an aggregate's members by brace-initialising it with one braced "convert to anything" value per member, binds them with a structured binding of that size, and checks that the member sizes add up to `sizeof(T)`, recursing into nested structs and arrays. `World::component_id`, events and plain-data resources `static_assert` it.

**Correctness checks.** `test_differential` runs 2,000,000 random operations (spawn with random components, despawn, add, remove, mutate, command-buffer batches, stale handles) against a naive reference ECS that is a `std::map` from entity to a `std::map` from component type to bytes. Every 1,000 operations ten long-lived queries with random `with`/`without` filters are compared with the reference, and every 20,000 operations every value of every entity is compared and the structural invariants are checked: each live entity in exactly one archetype row that points back at it, chunk row counts consistent with table sizes, the free list disjoint from live slots, and generations never decreasing and equal to the reference allocator's.

`tools/planted_bugs.py` plants thirteen realistic bugs one at a time (swap-remove forgetting the moved entity, `get_mut` not stamping the changed tick, write/write conflicts not ordered, removes applied before earlier adds in a command buffer, generation not bumped on despawn, query cache not seeing new archetypes, event buffers not swapped, despawn hooks not run, sleeping bodies never woken, last-run ticks taken from shifted positions, queued jobs dropped at shutdown, structural changes during iteration accepted, a failed load not rolled back) and requires the tests to fail for each. All thirteen are caught deterministically.

`test_serialize` also feeds about 2,000 corrupted saves (every truncation length near the start, then every 7th; 600 single-bit flips; four `0xff` bytes at every offset) to `load_world` and requires each to load consistently or throw without changing the world; CI runs it under ASan and UBSan.

## Measured

`wrenhollow bench` on a 16-thread Intel Mac that was running other heavy jobs at the time (load average around 5), Release build with Apple clang. Best of 5 runs (3 for the scheduler and scaling rows); treat the numbers as rough.

```text
Iteration throughput, million entities per second (1000000 entities, reference 100000)
  query                               ECS        AoS  reference
  1 component (read)                 1273        562       32.2
  2 components (pos += vel)           651        331       24.7
  3 components (with mass)            415        322       20.2

Structural changes (100000 entities with 2 components)
  add + remove a component, direct        274.5 ns per pair
  add + remove through command buffers    305.7 ns per pair
  spawn (3 components) + despawn          395.6 ns per pair

Scheduler overhead, 16 empty systems, microseconds per frame
  chain (all write one component)    1 thread      1.78
  chain (all write one component)    4 threads     7.50
  independent (all may run at once)  1 thread      1.82
  independent (all may run at once)  4 threads     4.75

Boids scaling (4000 prey, 200 frames, whole frame including serial systems)
  1 thread      2.53 ms/frame  speed-up 1.00x  hash 62f5cbccdd030697
  2 threads     1.53 ms/frame  speed-up 1.66x  hash 62f5cbccdd030697
  4 threads     0.91 ms/frame  speed-up 2.78x  hash 62f5cbccdd030697
```

The timings were taken before a later review pass; that pass moved the `FrameClock` resource to world construction, which changes the serialized resource order and so the hash (the simulation itself is unchanged), and the hash column shows the current value. Reading these honestly: the ECS beats the array-of-structs baseline here because the baseline struct is 36 bytes and the loops touch only 8 to 20 of them, so the AoS pass drags unused fields through the cache; with a struct holding only the touched fields the two would be close. The naive reference is 20 to 40 times slower, which is fine for an oracle. Scheduler overhead is a few microseconds per frame; with 4 threads it is higher than with 1 because waking workers costs more than these empty systems do. The boids frame has serial systems (grid build, hunting, metabolism, command application), so it reaches 2.8x on 4 threads, and the hash is the same on every thread count.

## Build, test, run

Requires CMake 3.20+ and a C++20 compiler (GCC 12+, Clang 15+, Apple clang 15+).

```sh
sh build.sh            # Release build into out/release and all tests
sh build.sh asan       # AddressSanitizer + UndefinedBehaviorSanitizer
sh build.sh tsan       # ThreadSanitizer
python3 tools/planted_bugs.py
sh tools/build_web.sh  # records a run and builds the page into web/dist
```

```sh
out/release/wrenhollow sim --scene boids --frames 600 --threads 4 --png out/frames
out/release/wrenhollow sim --scene physics --frames 900 --threads 1 --save out/world.bin
out/release/wrenhollow bench
```

`sim` prints the population every 100 frames and the final world hash; run it with different `--threads` values and the hash stays the same.

A minimal program:

```cpp
#include "wh/query.hpp"
#include "wh/schedule.hpp"

struct Pos { WH_COMPONENT(Pos); float x, y; };
struct Vel { WH_COMPONENT(Vel); float x, y; };

wh::World world;
world.spawn_with(Pos{0, 0}, Vel{1, 2});
wh::Schedule schedule(42);
schedule.add({"move", wh::access<Vel>(), wh::access<Pos>(), {}, {},
              [q = wh::Query<wh::Write<Pos>, wh::Read<Vel>>(world)](wh::SystemContext& c) mutable {
                  q.par_each(c.pool, c.tick, c.last_run, [](wh::Entity, Pos& p, const Vel& v) {
                      p.x += v.x; p.y += v.y;
                  });
              }});
wh::JobPool pool(4);
schedule.run(world, &pool);
```

## Limitations

- Components must be trivially copyable and declare a schema name. There are no destructors, no non-POD components, and the save format stores raw bytes, so saves are portable only between machines with the same endianness and struct layout.
- The padding check handles aggregates with up to 12 members (nest structs for more); for non-aggregate types it falls back to `std::has_unique_object_representations`, which rejects floats. Bit-fields are counted at their declared type's size, so they are reported as padding.
- A command-buffer placeholder handle is only meaningful in the buffer that created it; passing it to another buffer is not detected.
- Load is transactional for the entity table; if a resource's own `load` fails after the entities were replaced, the previous state is restored from a backup save, but empty archetypes created by the attempt remain (they show up in the world hash).
- Ticks are 32-bit and compared without wrap-around handling; a world would need about four billion system runs to overflow.
- Systems must not make structural changes directly while another system may be running (only through their command buffer) and must not register new component types while the schedule runs. A structural change during a query's iteration is caught; one made by a system outside any query while other systems run in parallel is a data race the engine does not detect.
- Access is declared per type, not per entity, so two systems writing the same component to disjoint entities are still serialized.
- Change detection marks every row a `Write` query visits, whether or not the value changed.
- The physics is deliberately simple: no rotation and a sequential impulse solver with 8 iterations, which leaves a small residual velocity in stacks and lets each level sink by about a pixel. Sleep is therefore decided from how far a body moved, not its velocity. Sleeping bodies act as static; one wakes when a touching dynamic body moves faster than 30 units per second (something lands on it, pushes it, or slides out from under it). A support that creeps away slower than that leaves the sleeper hanging until something faster touches it. A terminal speed of 240 units per second keeps bodies from tunnelling through thin platforms.
- The ecosystem is held in a stable range by hard population caps (1,400 prey, 40 predators), not by its own dynamics.
- The page replays a recording rather than running the engine: Emscripten was not available when it was built.
- Benchmarks were measured once on a loaded machine.

## License

MIT, see [LICENSE](LICENSE).
