// 2D rigid bodies: circles and axis-aligned boxes (no rotation), impulse
// resolution with restitution, positional correction and sleeping. A body
// sleeps after 30 quiet frames and wakes when a moving dynamic body touches it.
//
// Systems (reads -> writes):
//   spawner                         -> PhysicsStats (+ commands)       drops a body every few frames
//   gravity     Body Sleep          -> Velocity         (parallel over chunks)
//   integrate   Velocity Sleep      -> Position         (parallel over chunks)
//   collide     Body                -> Position Velocity Sleep PhysicsStats
//   sleep       Position Body       -> Velocity Sleep PhysicsStats
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "scene.hpp"

namespace sim {

using namespace wh;

namespace {

constexpr float kGravity = 400.0f;
constexpr float kMaxSpeed = 240.0f;
constexpr float kSleepSpeed2 = 9.0f;
constexpr std::uint32_t kSleepFrames = 30;
constexpr float kWakeSpeed = 30.0f;  // px/s a touching body must move at to wake a sleeper
constexpr float kCell = 32;
constexpr int kIterations = 8;

struct Aabb {
    float x0, y0, x1, y1;
};

Aabb bounds(const Position& p, const Body& b) {
    float hy = b.shape == Shape::Circle ? b.hx : b.hy;
    return {p.x - b.hx, p.y - hy, p.x + b.hx, p.y + hy};
}

struct Contact {
    float nx = 0, ny = 0, depth = 0;
};

// Normal points from a to b.
bool collide_pair(const Position& pa, const Body& a, const Position& pb, const Body& b, Contact& out) {
    if (a.shape == Shape::Circle && b.shape == Shape::Circle) {
        float dx = pb.x - pa.x, dy = pb.y - pa.y, r = a.hx + b.hx;
        float d2 = dx * dx + dy * dy;
        if (d2 >= r * r) return false;
        float d = std::sqrt(d2);
        if (d > 0) {
            out = {dx / d, dy / d, r - d};
        } else {
            out = {0, 1, r};
        }
        return true;
    }
    if (a.shape == Shape::Box && b.shape == Shape::Box) {
        float dx = pb.x - pa.x, dy = pb.y - pa.y;
        float ox = a.hx + b.hx - std::fabs(dx), oy = a.hy + b.hy - std::fabs(dy);
        if (ox <= 0 || oy <= 0) return false;
        if (ox < oy) {
            out = {dx < 0 ? -1.0f : 1.0f, 0, ox};
        } else {
            out = {0, dy < 0 ? -1.0f : 1.0f, oy};
        }
        return true;
    }
    bool flip = a.shape == Shape::Circle;  // make `box` the box and `circ` the circle
    const Position& pbox = flip ? pb : pa;
    const Body& box = flip ? b : a;
    const Position& pc = flip ? pa : pb;
    const Body& circ = flip ? a : b;
    float lx = pc.x - pbox.x, ly = pc.y - pbox.y;
    float cx = std::clamp(lx, -box.hx, box.hx), cy = std::clamp(ly, -box.hy, box.hy);
    Contact c;
    if (cx == lx && cy == ly) {
        // Circle centre inside the box: push out along the shallow axis.
        float ox = box.hx - std::fabs(lx), oy = box.hy - std::fabs(ly);
        if (ox < oy) {
            c = {lx < 0 ? -1.0f : 1.0f, 0, ox + circ.hx};
        } else {
            c = {0, ly < 0 ? -1.0f : 1.0f, oy + circ.hx};
        }
    } else {
        float dx = lx - cx, dy = ly - cy;
        float d2 = dx * dx + dy * dy;
        if (d2 >= circ.hx * circ.hx) return false;
        float d = std::sqrt(d2);
        c = {dx / d, dy / d, circ.hx - d};
    }
    // c points from the box to the circle.
    if (flip) {
        c.nx = -c.nx;
        c.ny = -c.ny;
    }
    out = c;
    return true;
}

class PhysicsScene final : public Scene {
public:
    PhysicsScene(std::uint64_t seed, int bodies);
    void render(gfx::Image& img) const override;
    std::string status() const override;

private:
    int target_;
};

PhysicsScene::PhysicsScene(std::uint64_t seed, int bodies) : target_(bodies) {
    name = "physics";
    schedule = Schedule(seed);
    World& w = world;
    w.component_id<Position>();
    w.component_id<Velocity>();
    w.component_id<Body>();
    w.component_id<Sleep>();
    w.insert_resource(PhysicsStats{});
    const float W = width, H = height;
    auto wall = [&](float x, float y, float hx, float hy) {
        w.spawn_with(Position{x, y}, Velocity{}, Body{Shape::Box, hx, hy, 0.0f, 0.2f}, Sleep{});
    };
    // Thick walls (their inner faces are at x = 20, x = 780 and y = 480) so
    // that no body can cross one in a single step.
    wall(W / 2, H + 60, W / 2 + 80, 80);
    wall(-60, H / 2, 80, H);
    wall(W + 60, H / 2, 80, H);
    wall(250, 300, 70, 8);
    wall(560, 220, 90, 8);
    wall(400, 400, 30, 30);

    schedule.add({"spawner", {}, access<PhysicsStats>(), {}, {},
                  [this, W](SystemContext& c) {
                      PhysicsStats& st = c.world.res<PhysicsStats>();
                      if (c.frame % 3 != 0 || int(st.spawned) >= target_) return;
                      st.spawned++;
                      float x = c.rng.range(60, W - 60);
                      float kind = c.rng.uniform();
                      float s1 = c.rng.range(5, 11);
                      float s2 = c.rng.range(5, 13);
                      float vx = c.rng.range(-40, 40);
                      Body b;
                      if (kind < 0.6f) {
                          b = Body{Shape::Circle, s1, s1, 1.0f / (s1 * s1), 0.35f};
                      } else {
                          b = Body{Shape::Box, s1, s2, 1.0f / (s1 * s2), 0.2f};
                      }
                      c.commands.spawn(Position{x, 30}, Velocity{vx, 0}, b, Sleep{});
                  }});

    schedule.add({"gravity", access<Body, Sleep>(), access<Velocity>(), {}, {},
                  [q = Query<Write<Velocity>, Read<Body>, Read<Sleep>>(w)](SystemContext& c) mutable {
                      q.par_each(c.pool, c.tick, c.last_run, [](Entity, Velocity& v, const Body& b, const Sleep& s) {
                          if (b.inv_mass == 0 || s.asleep) return;
                          v.y += kGravity * kDt;
                          // Terminal speed keeps every step shorter than the thinnest platform.
                          v.x = std::clamp(v.x, -kMaxSpeed, kMaxSpeed);
                          v.y = std::clamp(v.y, -kMaxSpeed, kMaxSpeed);
                      });
                  }});

    schedule.add({"integrate", access<Velocity, Sleep>(), access<Position>(), {}, {},
                  [q = Query<Write<Position>, Read<Velocity>, Read<Sleep>>(w)](SystemContext& c) mutable {
                      q.par_each(c.pool, c.tick, c.last_run, [](Entity, Position& p, const Velocity& v, const Sleep& s) {
                          if (s.asleep) return;
                          p.x += v.x * kDt;
                          p.y += v.y * kDt;
                      });
                  }});

    schedule.add({"collide", access<Body>(), access<Position, Velocity, Sleep, PhysicsStats>(), {}, {},
                  [q = Query<Write<Position>, Write<Velocity>, Read<Body>, Write<Sleep>>(w), W, H](SystemContext& c) mutable {
                      struct Ref {
                          Position* p;
                          Velocity* v;
                          const Body* b;
                          Sleep* s;
                      };
                      std::vector<Ref> bodies;
                      q.each(c.tick, c.last_run, [&](Entity, Position& p, Velocity& v, const Body& b, Sleep& s) {
                          bodies.push_back({&p, &v, &b, &s});
                      });
                      // Broadphase: every body goes into each cell its box touches.
                      int cols = int(W / kCell) + 1, rows = int(H / kCell) + 1;
                      std::vector<std::vector<std::uint32_t>> cells(std::size_t(cols * rows));
                      for (std::uint32_t i = 0; i < bodies.size(); ++i) {
                          Aabb a = bounds(*bodies[i].p, *bodies[i].b);
                          int x0 = std::clamp(int(a.x0 / kCell), 0, cols - 1), x1 = std::clamp(int(a.x1 / kCell), 0, cols - 1);
                          int y0 = std::clamp(int(a.y0 / kCell), 0, rows - 1), y1 = std::clamp(int(a.y1 / kCell), 0, rows - 1);
                          for (int y = y0; y <= y1; ++y)
                              for (int x = x0; x <= x1; ++x) cells[std::size_t(y * cols + x)].push_back(i);
                      }
                      std::vector<std::uint64_t> pairs;
                      for (const auto& cell : cells)
                          for (std::size_t a = 0; a < cell.size(); ++a)
                              for (std::size_t b = a + 1; b < cell.size(); ++b) {
                                  std::uint32_t i = std::min(cell[a], cell[b]), j = std::max(cell[a], cell[b]);
                                  pairs.push_back((std::uint64_t(i) << 32) | j);
                              }
                      std::sort(pairs.begin(), pairs.end());
                      pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
                      std::uint32_t contacts = 0;
                      auto inv_mass = [](const Ref& r) { return r.s->asleep ? 0.0f : r.b->inv_mass; };
                      // `other` counts as moving when it travelled more than kWakeSpeed
                      // allows since the last sleep check (this frame's integration).
                      // The threshold sits well above the sub-pixel settling of a
                      // resting stack, so stacks can still fall asleep.
                      auto wake_if_partner_moves = [](Ref& sleeper, const Ref& other) {
                          if (!sleeper.s->asleep || sleeper.b->inv_mass == 0 || other.s->asleep || other.b->inv_mass == 0)
                              return;
                          float dx = other.p->x - other.s->last_x, dy = other.p->y - other.s->last_y;
                          if (dx * dx + dy * dy > kWakeSpeed * kWakeSpeed * kDt * kDt) {
                              sleeper.s->asleep = 0;
                              sleeper.s->quiet_frames = 0;
                          }
                      };
                      for (int iter = 0; iter < kIterations; ++iter) {
                          for (std::uint64_t pr : pairs) {
                              Ref& A = bodies[pr >> 32];
                              Ref& B = bodies[pr & 0xffffffffu];
                              if (A.b->inv_mass + B.b->inv_mass == 0) continue;
                              Contact k;
                              if (!collide_pair(*A.p, *A.b, *B.p, *B.b, k)) continue;
                              // A sleeping body wakes when a dynamic partner it touches is
                              // moving: something landed on it, pushed it, or the body under
                              // it is sliding away.
                              // Sleeping is treated as infinite mass, so without this rule a
                              // stack would stay frozen in the air.
                              wake_if_partner_moves(A, B);
                              wake_if_partner_moves(B, A);
                              float ia = inv_mass(A), ib = inv_mass(B);
                              if (ia + ib == 0) continue;
                              if (iter == 0) ++contacts;
                              float rvx = B.v->x - A.v->x, rvy = B.v->y - A.v->y;
                              float vn = rvx * k.nx + rvy * k.ny;
                              if (vn < 0) {
                                  // A fast hit wakes a sleeping body.
                                  if (vn < -40) {
                                      if (A.s->asleep && A.b->inv_mass > 0) { A.s->asleep = 0; A.s->quiet_frames = 0; }
                                      if (B.s->asleep && B.b->inv_mass > 0) { B.s->asleep = 0; B.s->quiet_frames = 0; }
                                  }
                                  float e = std::min(A.b->restitution, B.b->restitution);
                                  if (vn > -30) e = 0;  // resting contacts do not bounce
                                  float j = -(1 + e) * vn / (ia + ib);
                                  A.v->x -= j * ia * k.nx;
                                  A.v->y -= j * ia * k.ny;
                                  B.v->x += j * ib * k.nx;
                                  B.v->y += j * ib * k.ny;
                                  // Coulomb friction along the tangent.
                                  float tx = -k.ny, ty = k.nx;
                                  float vt = (B.v->x - A.v->x) * tx + (B.v->y - A.v->y) * ty;
                                  float jt = std::clamp(-vt / (ia + ib), -0.4f * j, 0.4f * j);
                                  A.v->x -= jt * ia * tx;
                                  A.v->y -= jt * ia * ty;
                                  B.v->x += jt * ib * tx;
                                  B.v->y += jt * ib * ty;
                              }
                              float corr = std::max(k.depth - 0.05f, 0.0f) * 0.8f / (ia + ib) / 2.0f;
                              A.p->x -= corr * ia * k.nx;
                              A.p->y -= corr * ia * k.ny;
                              B.p->x += corr * ib * k.nx;
                              B.p->y += corr * ib * k.ny;
                          }
                      }
                      auto& st = c.world.res<PhysicsStats>();
                      st.contacts = contacts;
                  }});

    schedule.add({"sleep", access<Position, Body>(), access<Velocity, Sleep, PhysicsStats>(), {"collide"}, {},
                  [q = Query<Read<Position>, Write<Velocity>, Read<Body>, Write<Sleep>>(w)](SystemContext& c) mutable {
                      std::uint32_t n = 0, sleeping = 0;
                      q.each(c.tick, c.last_run, [&](Entity, const Position& p, Velocity& v, const Body& b, Sleep& s) {
                          if (b.inv_mass == 0) return;
                          ++n;
                          float dx = p.x - s.last_x, dy = p.y - s.last_y;
                          s.last_x = p.x;
                          s.last_y = p.y;
                          if (s.asleep) {
                              ++sleeping;
                              return;
                          }
                          if (dx * dx + dy * dy < kSleepSpeed2 * kDt * kDt) {
                              if (++s.quiet_frames >= kSleepFrames) {
                                  s.asleep = 1;
                                  v = Velocity{};
                              }
                          } else {
                              s.quiet_frames = 0;
                          }
                      });
                      auto& st = c.world.res<PhysicsStats>();
                      st.bodies = n;
                      st.sleeping = sleeping;
                  }});

    schedule.build();
}

void PhysicsScene::render(gfx::Image& img) const {
    World& w = const_cast<World&>(world);
    float sx = float(img.width()) / width, sy = float(img.height()) / height;
    img.clear({22, 24, 30});
    Query<Read<Position>, Read<Body>, Read<Sleep>> q(w);
    q.each([&](Entity, const Position& p, const Body& b, const Sleep& s) {
        gfx::Color col = b.inv_mass == 0 ? gfx::Color{90, 96, 110}
                         : s.asleep      ? gfx::Color{80, 120, 170}
                         : b.shape == Shape::Circle ? gfx::Color{240, 180, 80}
                                                    : gfx::Color{120, 210, 150};
        if (b.shape == Shape::Circle) {
            img.fill_circle(p.x * sx, p.y * sy, b.hx * sx, col);
        } else {
            img.fill_rect((p.x - b.hx) * sx, (p.y - b.hy) * sy, (p.x + b.hx) * sx, (p.y + b.hy) * sy, col);
        }
    });
}

std::string PhysicsScene::status() const {
    const PhysicsStats* st = const_cast<World&>(world).resource<PhysicsStats>();
    char buf[160];
    std::snprintf(buf, sizeof buf, "bodies %u sleeping %u contacts %u", st->bodies, st->sleeping, st->contacts);
    return buf;
}

}  // namespace

std::unique_ptr<Scene> make_physics(std::uint64_t seed, int bodies) {
    return std::make_unique<PhysicsScene>(seed, bodies > 0 ? bodies : 220);
}

}  // namespace sim
