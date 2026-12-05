#include "scene.hpp"

#include <algorithm>
#include <stdexcept>

namespace sim {

int PointGrid::cell_x(float x) const { return std::clamp(int(x / cell), 0, cols - 1); }
int PointGrid::cell_y(float y) const { return std::clamp(int(y / cell), 0, rows - 1); }

void PointGrid::build(float width, float height, float cell_size, const std::vector<Item>& points) {
    cell = cell_size;
    cols = std::max(1, int(width / cell) + 1);
    rows = std::max(1, int(height / cell) + 1);
    std::size_t ncell = std::size_t(cols) * std::size_t(rows);
    start.assign(ncell + 1, 0);
    for (const Item& p : points) start[std::size_t(cell_y(p.y) * cols + cell_x(p.x)) + 1]++;
    for (std::size_t i = 0; i < ncell; ++i) start[i + 1] += start[i];
    std::vector<std::uint32_t> fill(start.begin(), start.end() - 1);
    items.resize(points.size());
    for (const Item& p : points) items[fill[std::size_t(cell_y(p.y) * cols + cell_x(p.x))]++] = p;
}

std::unique_ptr<Scene> make_scene(const std::string& name, std::uint64_t seed, int count) {
    if (name == "boids") return make_boids(seed, count);
    if (name == "physics") return make_physics(seed, count);
    throw std::invalid_argument("unknown scene " + name + " (use boids or physics)");
}

}  // namespace sim
