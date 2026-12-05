// Parent/child hierarchies and 2D transform propagation.
//
// Links are intrusive: every entity in a hierarchy carries a Node with its
// parent and a doubly linked list of siblings. Children are kept in insertion
// order, so traversal order is deterministic.
#pragma once

#include <vector>

#include "jobs.hpp"
#include "world.hpp"

namespace wh {

struct Node {
    WH_COMPONENT(Node);
    Entity parent{};
    Entity first_child{};
    Entity last_child{};
    Entity next_sibling{};
    Entity prev_sibling{};
};

// A rigid 2D transform: translation plus rotation stored as (cos, sin).
struct Transform2 {
    float x = 0, y = 0, c = 1, s = 0;
};

struct LocalTransform {
    WH_COMPONENT(LocalTransform);
    Transform2 t;
};

struct GlobalTransform {
    WH_COMPONENT(GlobalTransform);
    Transform2 t;
};

// parent * local, with plain IEEE multiplies and adds.
Transform2 compose(const Transform2& parent, const Transform2& local);

// Registers the hierarchy components and a despawn hook: a plain despawn of
// an entity unlinks it from its parent, and its children become roots.
void register_hierarchy(World& w);
// Makes `child` the last child of `parent`, detaching it from any old parent.
// Refuses (returns false) if it would create a cycle.
bool set_parent(World& w, Entity child, Entity parent);
void detach(World& w, Entity child);
std::vector<Entity> children(const World& w, Entity e);
// Despawns `e` and all its descendants.
void despawn_recursive(World& w, Entity e);
// Recomputes GlobalTransform for every entity with a LocalTransform, roots
// first. Subtrees under different roots are processed in parallel.
void propagate_transforms(World& w, Tick tick, JobPool* pool);

}  // namespace wh
