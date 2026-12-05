// Boids flock with a predator-prey ecosystem.
//
// Systems (reads -> writes):
//   prey_grid      Position Velocity Prey   -> FlockGrid
//   predator_index Position Predator        -> PredatorList
//   flock          FlockGrid PredatorList Position Prey -> Steer      (parallel over chunks)
//   hunt           FlockGrid Position       -> Velocity Predator Events<LifeEvent>
//   integrate      Steer Prey Predator      -> Position Velocity      (parallel over chunks)
//   metabolism     Position Steer           -> Prey Predator Events<LifeEvent>  (+ commands)
//   fins           Position Velocity Predator -> LocalTransform
//   transforms     LocalTransform Node      -> GlobalTransform
//   stats          Events<LifeEvent> Prey Predator -> EcoStats
#include <cmath>
#include <cstdio>

#include "scene.hpp"
#include "wh/resources.hpp"

namespace sim {

using namespace wh;

namespace {

struct FlockGrid {
    static constexpr const char* kName = "FlockGrid";
    PointGrid grid;
};
struct PredatorList {
    static constexpr const char* kName = "PredatorList";
    std::vector<PointGrid::Item> items;
};

constexpr float kRadius = 24, kSeparation = 9, kFleeRadius = 60, kHuntRadius = 90;
constexpr float kPreyMin = 25, kPreyMax = 62, kPredMax = 84, kMargin = 40;
constexpr std::uint32_t kPreyCap = 1400, kPredCap = 40;

float clamp_speed(float& vx, float& vy, float lo, float hi) {
    float s2 = vx * vx + vy * vy;
    float s = std::sqrt(s2);
    if (s > hi) {
        vx = vx / s * hi;
        vy = vy / s * hi;
        return hi;
    }
    if (s < lo && s > 0) {
        vx = vx / s * lo;
        vy = vy / s * lo;
        return lo;
    }
    return s;
}

void attach_fins(World& w, Entity predator) {
    for (std::uint32_t side = 0; side < 2; ++side) {
        LocalTransform lt;
        lt.t.x = -5;
        lt.t.y = side == 0 ? -4.0f : 4.0f;
        Entity fin = w.spawn_with(lt, GlobalTransform{}, Fin{side});
        set_parent(w, fin, predator);
    }
}

class BoidsScene final : public Scene {
public:
    BoidsScene(std::uint64_t seed, int prey_count);
    void render(gfx::Image& img) const override;
    std::string status() const override;

private:
    void add_systems();
};

BoidsScene::BoidsScene(std::uint64_t seed, int prey_count) {
    name = "boids";
    schedule = Schedule(seed);
    World& w = world;
    w.component_id<Position>();
    w.component_id<Velocity>();
    w.component_id<Steer>();
    w.component_id<Prey>();
    w.component_id<Predator>();
    w.component_id<Fin>();
    register_hierarchy(w);
    w.insert_resource(FlockGrid{});
    w.insert_resource(PredatorList{});
    w.insert_resource(Events<LifeEvent>{});
    w.insert_resource(EcoStats{});

    Rng rng(seed, 7);
    for (int i = 0; i < prey_count; ++i) {
        float x = rng.range(kMargin, width - kMargin);
        float y = rng.range(kMargin, height - kMargin);
        float vx = rng.range(-1, 1);
        float vy = rng.range(-1, 1);
        float age = rng.range(0, 30);
        float max_age = rng.range(40, 80);
        w.spawn_with(Position{x, y}, Velocity{vx * 40, vy * 40}, Steer{}, Prey{age, max_age});
    }
    for (int i = 0; i < 10; ++i) {
        float x = rng.range(kMargin, width - kMargin);
        float y = rng.range(kMargin, height - kMargin);
        Entity p = w.spawn_with(Position{x, y}, Velocity{30, 0}, Predator{}, LocalTransform{}, GlobalTransform{});
        attach_fins(w, p);
    }
    add_systems();
    schedule.build();
}

void BoidsScene::add_systems() {
    World& w = world;
    const float W = width, H = height;

    schedule.add({"prey_grid", access<Position, Velocity, Prey>(), access<FlockGrid>(), {}, {},
                  [q = Query<Read<Position>, Read<Velocity>>(w).with<Prey>(), W, H](SystemContext& c) mutable {
                      std::vector<PointGrid::Item> pts;
                      q.each(c.tick, c.last_run, [&](Entity e, const Position& p, const Velocity& v) {
                          pts.push_back({e, p.x, p.y, v.x, v.y});
                      });
                      c.world.res<FlockGrid>().grid.build(W, H, kRadius, pts);
                  }});

    schedule.add({"predator_index", access<Position, Predator>(), access<PredatorList>(), {}, {},
                  [q = Query<Read<Position>, Read<Predator>>(w)](SystemContext& c) mutable {
                      auto& list = c.world.res<PredatorList>().items;
                      list.clear();
                      q.each(c.tick, c.last_run, [&](Entity e, const Position& p, const Predator&) {
                          list.push_back({e, p.x, p.y, 0, 0});
                      });
                  }});

    schedule.add({"flock", access<FlockGrid, PredatorList, Position, Prey>(), access<Steer>(), {}, {},
                  [q = Query<Read<Position>, Write<Steer>>(w).with<Prey>()](SystemContext& c) mutable {
                      const PointGrid& g = c.world.res<FlockGrid>().grid;
                      const auto& preds = c.world.res<PredatorList>().items;
                      q.par_each(c.pool, c.tick, c.last_run, [&](Entity self, const Position& p, Steer& s) {
                          float sx = 0, sy = 0, ax = 0, ay = 0, cx = 0, cy = 0, vx = 0, vy = 0;
                          std::uint32_t n = 0;
                          int gx = g.cell_x(p.x), gy = g.cell_y(p.y);
                          for (int yy = std::max(0, gy - 1); yy <= std::min(g.rows - 1, gy + 1); ++yy)
                              for (int xx = std::max(0, gx - 1); xx <= std::min(g.cols - 1, gx + 1); ++xx) {
                                  std::size_t cell = std::size_t(yy * g.cols + xx);
                                  for (std::uint32_t k = g.start[cell]; k < g.start[cell + 1]; ++k) {
                                      const auto& o = g.items[k];
                                      if (o.e == self) {
                                          vx = o.vx;
                                          vy = o.vy;
                                          continue;
                                      }
                                      float dx = o.x - p.x, dy = o.y - p.y;
                                      float d2 = dx * dx + dy * dy;
                                      if (d2 >= kRadius * kRadius) continue;
                                      ++n;
                                      ax += o.vx;
                                      ay += o.vy;
                                      cx += dx;
                                      cy += dy;
                                      if (d2 < kSeparation * kSeparation && d2 > 0) {
                                          sx -= dx / d2;
                                          sy -= dy / d2;
                                      }
                                  }
                              }
                          float fx = 0, fy = 0;
                          for (const auto& pr : preds) {
                              float dx = p.x - pr.x, dy = p.y - pr.y;
                              float d2 = dx * dx + dy * dy;
                              if (d2 < kFleeRadius * kFleeRadius && d2 > 0) {
                                  fx += dx / d2;
                                  fy += dy / d2;
                              }
                          }
                          float tx = 0, ty = 0;
                          if (n > 0) {
                              float inv = 1.0f / float(n);
                              tx += (ax * inv - vx) * 1.2f + cx * inv * 0.9f;
                              ty += (ay * inv - vy) * 1.2f + cy * inv * 0.9f;
                          }
                          tx += sx * 900.0f + fx * 2500.0f;
                          ty += sy * 900.0f + fy * 2500.0f;
                          s.x = tx;
                          s.y = ty;
                          s.neighbors = n;
                      });
                  }});

    schedule.add({"hunt", access<FlockGrid, Position>(), access<Velocity, Predator, Events<LifeEvent>>(), {}, {},
                  [q = Query<Read<Position>, Write<Velocity>, Write<Predator>>(w)](SystemContext& c) mutable {
                      const PointGrid& g = c.world.res<FlockGrid>().grid;
                      auto& events = c.world.res<Events<LifeEvent>>();
                      std::vector<Entity> eaten;
                      q.each(c.tick, c.last_run, [&](Entity, const Position& p, Velocity& v, Predator& pr) {
                          pr.cooldown = std::max(0.0f, pr.cooldown - kDt);
                          float best = kHuntRadius * kHuntRadius;
                          const PointGrid::Item* target = nullptr;
                          int r = int(kHuntRadius / g.cell) + 1;
                          int gx = g.cell_x(p.x), gy = g.cell_y(p.y);
                          for (int yy = std::max(0, gy - r); yy <= std::min(g.rows - 1, gy + r); ++yy)
                              for (int xx = std::max(0, gx - r); xx <= std::min(g.cols - 1, gx + r); ++xx) {
                                  std::size_t cell = std::size_t(yy * g.cols + xx);
                                  for (std::uint32_t k = g.start[cell]; k < g.start[cell + 1]; ++k) {
                                      const auto& o = g.items[k];
                                      float dx = o.x - p.x, dy = o.y - p.y;
                                      float d2 = dx * dx + dy * dy;
                                      if (d2 < best && std::find(eaten.begin(), eaten.end(), o.e) == eaten.end()) {
                                          best = d2;
                                          target = &o;
                                      }
                                  }
                              }
                          if (!target) return;
                          float dx = target->x - p.x, dy = target->y - p.y;
                          float d = std::sqrt(best);
                          if (d < 7 && pr.cooldown <= 0) {
                              eaten.push_back(target->e);
                              c.commands.despawn(target->e);
                              events.send(LifeEvent{1, target->x, target->y});
                              pr.energy = std::min(40.0f, pr.energy + 7.0f);
                              pr.cooldown = 0.6f;
                              pr.kills++;
                              return;
                          }
                          if (d > 0) {
                              v.x += (dx / d * kPredMax - v.x) * 0.08f;
                              v.y += (dy / d * kPredMax - v.y) * 0.08f;
                          }
                      });
                  }});

    schedule.add({"integrate", access<Steer, Prey, Predator>(), access<Position, Velocity>(), {}, {},
                  [q = Query<Write<Position>, Write<Velocity>, Opt<Steer>, Opt<Predator>>(w), W, H](SystemContext& c) mutable {
                      q.par_each(c.pool, c.tick, c.last_run,
                                 [&](Entity, Position& p, Velocity& v, const Steer* s, const Predator* pr) {
                                     if (s) {
                                         v.x += s->x * kDt;
                                         v.y += s->y * kDt;
                                     }
                                     float turn = 220.0f * kDt;
                                     if (p.x < kMargin) v.x += turn;
                                     if (p.x > W - kMargin) v.x -= turn;
                                     if (p.y < kMargin) v.y += turn;
                                     if (p.y > H - kMargin) v.y -= turn;
                                     if (pr) {
                                         clamp_speed(v.x, v.y, 10, kPredMax);
                                     } else {
                                         clamp_speed(v.x, v.y, kPreyMin, kPreyMax);
                                     }
                                     p.x = std::clamp(p.x + v.x * kDt, 1.0f, W - 1);
                                     p.y = std::clamp(p.y + v.y * kDt, 1.0f, H - 1);
                                 });
                  }});

    schedule.add({"metabolism", access<Position, Steer>(), access<Prey, Predator, Events<LifeEvent>>(), {}, {},
                  [qp = Query<Read<Position>, Write<Prey>, Read<Steer>>(w),
                   qd = Query<Read<Position>, Write<Predator>>(w)](SystemContext& c) mutable {
                      auto& events = c.world.res<Events<LifeEvent>>();
                      auto prey = std::uint32_t(qp.count());
                      auto preds = std::uint32_t(qd.count());
                      qp.each(c.tick, c.last_run, [&](Entity e, const Position& p, Prey& py, const Steer& s) {
                          py.age += kDt;
                          if (py.age > py.max_age) {
                              c.commands.despawn(e);
                              events.send(LifeEvent{2, p.x, p.y});
                              return;
                          }
                          float crowd = std::min(1.0f, float(s.neighbors) / 14.0f);
                          float chance = 0.10f * kDt * (1.0f - crowd);
                          float roll = c.rng.uniform();
                          if (prey < kPreyCap && roll < chance) {
                              ++prey;
                              float ox = c.rng.range(-4, 4);
                              float oy = c.rng.range(-4, 4);
                              float max_age = c.rng.range(40, 80);
                              c.commands.spawn(Position{p.x + ox, p.y + oy}, Velocity{ox * 8, oy * 8}, Steer{},
                                               Prey{0, max_age});
                              events.send(LifeEvent{0, p.x, p.y});
                          }
                      });
                      qd.each(c.tick, c.last_run, [&](Entity e, const Position& p, Predator& pr) {
                          pr.energy -= 0.9f * kDt;
                          if (pr.energy <= 0) {
                              c.commands.despawn_recursive(e);
                              events.send(LifeEvent{4, p.x, p.y});
                              return;
                          }
                          if (pr.energy > 30 && preds < kPredCap) {
                              ++preds;
                              pr.energy *= 0.5f;
                              Entity child = c.commands.spawn(Position{p.x, p.y + 6}, Velocity{-30, 0},
                                                              Predator{pr.energy, 1.0f, 0}, LocalTransform{},
                                                              GlobalTransform{});
                              for (std::uint32_t side = 0; side < 2; ++side) {
                                  LocalTransform lt;
                                  lt.t.x = -5;
                                  lt.t.y = side == 0 ? -4.0f : 4.0f;
                                  Entity fin = c.commands.spawn(lt, GlobalTransform{}, Fin{side});
                                  c.commands.set_parent(fin, child);
                              }
                              events.send(LifeEvent{3, p.x, p.y});
                          }
                      });
                  }});

    schedule.add({"fins", access<Position, Velocity, Predator>(), access<LocalTransform>(), {}, {},
                  [q = Query<Read<Position>, Read<Velocity>, Write<LocalTransform>>(w).with<Predator>()](
                      SystemContext& c) mutable {
                      q.each(c.tick, c.last_run, [&](Entity, const Position& p, const Velocity& v, LocalTransform& lt) {
                          float s = std::sqrt(v.x * v.x + v.y * v.y);
                          lt.t.x = p.x;
                          lt.t.y = p.y;
                          lt.t.c = s > 0 ? v.x / s : 1.0f;
                          lt.t.s = s > 0 ? v.y / s : 0.0f;
                      });
                  }});

    schedule.add({"transforms", access<LocalTransform, Node>(), access<GlobalTransform>(), {}, {},
                  [](SystemContext& c) { propagate_transforms(c.world, c.tick, c.pool); }});

    schedule.add({"stats", access<Events<LifeEvent>, Prey, Predator>(), access<EcoStats>(), {"metabolism"}, {},
                  [qp = Query<Read<Prey>>(w), qd = Query<Read<Predator>>(w)](SystemContext& c) mutable {
                      auto& st = c.world.res<EcoStats>();
                      for (const LifeEvent& e : c.world.res<Events<LifeEvent>>().read())
                          if (e.kind < 5) st.counts[e.kind]++;
                      st.prey = std::uint32_t(qp.count());
                      st.predators = std::uint32_t(qd.count());
                  }});
}

void BoidsScene::render(gfx::Image& img) const {
    World& w = const_cast<World&>(world);
    float sx = float(img.width()) / width, sy = float(img.height()) / height;
    img.clear({16, 22, 30});
    Query<Read<Position>, Read<Velocity>, Read<Prey>> prey(w);
    prey.each([&](Entity, const Position& p, const Velocity& v, const Prey& py) {
        float s = std::sqrt(v.x * v.x + v.y * v.y);
        float dx = s > 0 ? v.x / s : 1, dy = s > 0 ? v.y / s : 0;
        float x = p.x * sx, y = p.y * sy, L = 5.0f * sx, B = 2.2f * sx;
        float young = std::min(1.0f, py.age / 20.0f);
        gfx::Color col{std::uint8_t(120 + 60 * (1 - young)), std::uint8_t(200 + 40 * (1 - young)), 230};
        img.fill_triangle(x + dx * L, y + dy * L, x - dx * L * 0.6f - dy * B, y - dy * L * 0.6f + dx * B,
                          x - dx * L * 0.6f + dy * B, y - dy * L * 0.6f - dx * B, col);
    });
    Query<Read<GlobalTransform>, Read<Fin>> fins(w);
    fins.each([&](Entity, const GlobalTransform& g, const Fin&) { img.fill_circle(g.t.x * sx, g.t.y * sy, 2.2f * sx, {250, 170, 70}); });
    Query<Read<Position>, Read<Predator>> preds(w);
    preds.each([&](Entity, const Position& p, const Predator&) { img.fill_circle(p.x * sx, p.y * sy, 5.0f * sx, {240, 90, 60}); });
}

std::string BoidsScene::status() const {
    const EcoStats* st = const_cast<World&>(world).resource<EcoStats>();
    char buf[200];
    std::snprintf(buf, sizeof buf, "prey %u predators %u born %u eaten %u old %u", st->prey, st->predators,
                  st->counts[0], st->counts[1], st->counts[2]);
    return buf;
}

}  // namespace

std::unique_ptr<Scene> make_boids(std::uint64_t seed, int prey) {
    return std::make_unique<BoidsScene>(seed, prey > 0 ? prey : 700);
}

}  // namespace sim
