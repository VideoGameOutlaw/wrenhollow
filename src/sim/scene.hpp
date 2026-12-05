// Headless sample simulations built on the engine.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gfx/raster.hpp"
#include "wh/hierarchy.hpp"
#include "wh/query.hpp"
#include "wh/schedule.hpp"
#include "wh/world.hpp"

namespace sim {

inline constexpr float kDt = 1.0f / 30.0f;

struct Position {
    WH_COMPONENT(Position);
    float x = 0, y = 0;
};
struct Velocity {
    WH_COMPONENT(Velocity);
    float x = 0, y = 0;
};
// Flocking output: desired acceleration plus how crowded the boid is.
struct Steer {
    WH_COMPONENT(Steer);
    float x = 0, y = 0;
    std::uint32_t neighbors = 0;
};
struct Prey {
    WH_COMPONENT(Prey);
    float age = 0, max_age = 60;
};
struct Predator {
    WH_COMPONENT(Predator);
    float energy = 20, cooldown = 0;
    std::uint32_t kills = 0;
};
// Marks the decorative child entities attached to predators.
struct Fin {
    WH_COMPONENT(Fin);
    std::uint32_t side = 0;
};

enum class Shape : std::uint32_t { Circle = 0, Box = 1 };
struct Body {
    WH_COMPONENT(Body);
    Shape shape = Shape::Circle;
    float hx = 5, hy = 5;  // radius in hx for circles
    float inv_mass = 1;
    float restitution = 0.3f;
};
// A body is quiet in a frame when its position moved less than the sleep
// speed allows (measured from positions, because a resting stack keeps a
// small residual velocity that the solver cancels with position correction).
struct Sleep {
    WH_COMPONENT(Sleep);
    std::uint32_t quiet_frames = 0;
    std::uint32_t asleep = 0;
    float last_x = 0, last_y = 0;  // position at the previous sleep check
};

struct LifeEvent {
    WH_COMPONENT(LifeEvent);
    std::uint32_t kind = 0;  // 0 prey born, 1 prey eaten, 2 prey old age, 3 predator born, 4 predator starved
    float x = 0, y = 0;
};

// Running totals, updated from LifeEvents by the stats system.
struct EcoStats {
    static constexpr const char* kName = "EcoStats";
    std::uint32_t counts[5] = {0, 0, 0, 0, 0};
    std::uint32_t prey = 0, predators = 0;
};

struct PhysicsStats {
    static constexpr const char* kName = "PhysicsStats";
    std::uint32_t bodies = 0, sleeping = 0, contacts = 0, spawned = 0;
};

class Scene {
public:
    virtual ~Scene() = default;
    virtual void render(gfx::Image& img) const = 0;
    // A short status line for logs.
    virtual std::string status() const = 0;
    void step(wh::JobPool* pool) { schedule.run(world, pool); }

    std::string name;
    float width = 800, height = 500;
    wh::World world;
    wh::Schedule schedule;
};

// count <= 0 picks the default size of each scene.
std::unique_ptr<Scene> make_boids(std::uint64_t seed, int prey);
std::unique_ptr<Scene> make_physics(std::uint64_t seed, int bodies);
std::unique_ptr<Scene> make_scene(const std::string& name, std::uint64_t seed, int count);

// Uniform-cell spatial hash over points, rebuilt each frame by counting sort.
// Items keep the order in which they were inserted within each cell.
struct PointGrid {
    struct Item {
        wh::Entity e;
        float x, y, vx, vy;
    };
    float cell = 25;
    int cols = 1, rows = 1;
    std::vector<std::uint32_t> start;  // cols*rows + 1 offsets into items
    std::vector<Item> items;

    void build(float width, float height, float cell_size, const std::vector<Item>& points);
    int cell_x(float x) const;
    int cell_y(float y) const;
};

}  // namespace sim
