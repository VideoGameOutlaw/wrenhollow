#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "check.hpp"
#include "sim/scene.hpp"

using namespace wh;
using namespace sim;

static void physics_settles() {
    auto scene = make_physics(3, 120);
    JobPool pool(2);
    for (int f = 0; f < 900; ++f) scene->step(&pool);
    const auto& st = scene->world.res<PhysicsStats>();
    CHECK_EQ(st.bodies, 120u);
    // Most bodies come to rest and fall asleep.
    CHECK(st.sleeping * 2 > st.bodies);
    // Nothing tunnels through the floor (top surface at y = 480) or the side walls.
    bool inside = true;
    Query<Read<Position>, Read<Body>> q(scene->world);
    q.each([&](Entity, const Position& p, const Body& b) {
        if (b.inv_mass == 0) return;
        float hy = b.shape == Shape::Circle ? b.hx : b.hy;
        if (p.y + hy > 480.0f + 2.0f || p.x - b.hx < 20.0f - 2.0f || p.x + b.hx > 780.0f + 2.0f) inside = false;
    });
    CHECK(inside);
}

// A scene with no spawner activity and a hand-built stack of 20x20 boxes on
// the floor (top surface y = 480) at x = 100, where nothing else is above.
static std::unique_ptr<Scene> stack_scene(int boxes, std::vector<Entity>& out) {
    auto scene = make_physics(1, 1);
    scene->world.res<PhysicsStats>().spawned = 1;  // the spawner has nothing left to drop
    for (int i = 0; i < boxes; ++i)
        out.push_back(scene->world.spawn_with(Position{100, 470.0f - 20.0f * float(i)}, Velocity{},
                                              Body{Shape::Box, 10, 10, 1.0f / 100.0f, 0.2f}, Sleep{}));
    return scene;
}

static void physics_stack_settles_and_sleeps() {
    std::vector<Entity> box;
    auto scene = stack_scene(4, box);
    for (int f = 0; f < 150; ++f) scene->step(nullptr);
    bool asleep = true, placed = true;
    for (int i = 0; i < 4; ++i) {
        const World& w = scene->world;
        asleep = asleep && w.get<Sleep>(box[std::size_t(i)])->asleep;
        float want = 470.0f - 20.0f * float(i);
        const Position* p = w.get<Position>(box[std::size_t(i)]);
        // The iterative solver lets a stack sink by a little over a pixel per level.
        placed = placed && std::fabs(p->y - want) < 0.75f * float(i + 1) && std::fabs(p->x - 100) < 0.5f;
    }
    CHECK(asleep);  // the wake rule must not keep a resting stack awake
    CHECK(placed);
}

// The bottom box of a sleeping stack is knocked away: the box on top must wake
// and fall instead of hanging in the air.
static void physics_stack_falls_when_support_moves() {
    std::vector<Entity> box;
    auto scene = stack_scene(2, box);
    World& w = scene->world;
    for (int f = 0; f < 150; ++f) scene->step(nullptr);
    CHECK(w.get<Sleep>(box[0])->asleep && w.get<Sleep>(box[1])->asleep);
    const Position start = *w.get<Position>(box[0]);
    *w.get_mut<Sleep>(box[0]) = Sleep{0, 0, start.x, start.y};
    *w.get_mut<Velocity>(box[0]) = Velocity{240, 0};
    for (int f = 0; f < 60; ++f) scene->step(nullptr);
    const Position* bottom = w.get<Position>(box[0]);
    const Position* top = w.get<Position>(box[1]);
    std::printf("after the push: bottom (%.1f, %.1f) top (%.1f, %.1f)\n", double(bottom->x), double(bottom->y),
                double(top->x), double(top->y));
    CHECK(bottom->x > 140);                    // the support slid away
    CHECK(std::fabs(top->y - 470.0f) < 1.5f);  // and the top box fell to the floor
    for (int f = 0; f < 150; ++f) scene->step(nullptr);
    CHECK(w.get<Sleep>(box[0])->asleep && w.get<Sleep>(box[1])->asleep);  // then both sleep again
}

static void physics_single_body_rests() {
    // One dropped body falls, lands on a surface, stops and sleeps.
    auto scene = make_physics(9, 1);
    JobPool pool(1);
    bool fell = false;
    for (int f = 0; f < 600; ++f) {
        scene->step(&pool);
        Query<Read<Position>, Read<Velocity>, Read<Body>> q(scene->world);
        q.each([&](Entity, const Position&, const Velocity& v, const Body& b) {
            if (b.inv_mass > 0 && v.y > 50) fell = true;
        });
    }
    CHECK(fell);
    const auto& st = scene->world.res<PhysicsStats>();
    CHECK_EQ(st.bodies, 1u);
    CHECK_EQ(st.sleeping, 1u);
    Query<Read<Position>, Read<Velocity>, Read<Body>> q(scene->world);
    q.each([&](Entity, const Position& p, const Velocity& v, const Body& b) {
        if (b.inv_mass == 0) return;
        CHECK(v.x == 0 && v.y == 0);
        CHECK(p.y < 480);
    });
}

static void boids_ecosystem() {
    auto scene = make_boids(4, 400);
    JobPool pool(4);
    for (int f = 0; f < 600; ++f) scene->step(&pool);
    const auto& st = scene->world.res<EcoStats>();
    CHECK(st.prey > 0);
    CHECK(st.predators > 0);
    CHECK(st.counts[0] > 0);  // births
    CHECK(st.counts[1] > 0);  // predators ate
    // Fins follow their predator: global = compose(predator transform, local).
    bool fins_ok = true;
    int fins = 0;
    Query<Read<GlobalTransform>, Read<LocalTransform>, Read<Node>> q(scene->world);
    q.with<Fin>();
    q.each([&](Entity, const GlobalTransform& g, const LocalTransform& l, const Node& n) {
        ++fins;
        const GlobalTransform* pg = scene->world.get<GlobalTransform>(n.parent);
        if (!pg) {
            fins_ok = false;
            return;
        }
        Transform2 want = compose(pg->t, l.t);
        if (want.x != g.t.x || want.y != g.t.y) fins_ok = false;
    });
    CHECK(fins_ok);
    CHECK_EQ(fins, int(st.predators) * 2);
    // Every prey stays in the box.
    bool inside = true;
    Query<Read<Position>> pq(scene->world);
    pq.each([&](Entity, const Position& p) { inside = inside && p.x >= 1 && p.x <= 799 && p.y >= 1 && p.y <= 499; });
    CHECK(inside);
    CHECK(scene->world.check_invariants().empty());
}

static void render_draws_something() {
    auto scene = make_boids(1, 200);
    scene->step(nullptr);
    gfx::Image img(400, 250);
    scene->render(img);
    int lit = 0;
    for (std::size_t i = 0; i < img.rgb().size(); i += 3) lit += img.rgb()[i + 2] > 150 ? 1 : 0;
    CHECK(lit > 200);
}

int main() {
    physics_stack_settles_and_sleeps();
    physics_stack_falls_when_support_moves();
    physics_settles();
    physics_single_body_rests();
    boids_ecosystem();
    render_draws_something();
    return check_report("sim");
}
