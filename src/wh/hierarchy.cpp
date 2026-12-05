#include "hierarchy.hpp"

#include "query.hpp"

namespace wh {

Transform2 compose(const Transform2& p, const Transform2& l) {
    Transform2 g;
    g.x = p.x + (p.c * l.x - p.s * l.y);
    g.y = p.y + (p.s * l.x + p.c * l.y);
    g.c = p.c * l.c - p.s * l.s;
    g.s = p.s * l.c + p.c * l.s;
    return g;
}

namespace {
void unlink_on_despawn(World& w, Entity e) {
    const Node* n = w.get<Node>(e);
    if (!n) return;
    detach(w, e);
    for (Entity c = w.get<Node>(e)->first_child; c.valid();) {
        Node* cn = w.get_mut<Node>(c);
        Entity next = cn->next_sibling;
        cn->parent = cn->next_sibling = cn->prev_sibling = Entity{};
        c = next;
    }
    Node* own = w.get_mut<Node>(e);
    own->first_child = own->last_child = Entity{};
}
}  // namespace

void register_hierarchy(World& w) {
    w.component_id<Node>();
    w.component_id<LocalTransform>();
    w.component_id<GlobalTransform>();
    w.add_despawn_hook(&unlink_on_despawn);
}

namespace {
Node& node_of(World& w, Entity e) {
    if (Node* n = w.get_mut<Node>(e)) return *n;
    w.add(e, Node{});
    return *w.get_mut<Node>(e);
}
}  // namespace

void detach(World& w, Entity child) {
    Node* cn = w.get_mut<Node>(child);
    if (!cn || !cn->parent.valid()) return;
    Node c = *cn;
    if (Node* pn = w.get_mut<Node>(c.parent)) {
        if (pn->first_child == child) pn->first_child = c.next_sibling;
        if (pn->last_child == child) pn->last_child = c.prev_sibling;
    }
    if (c.prev_sibling.valid()) w.get_mut<Node>(c.prev_sibling)->next_sibling = c.next_sibling;
    if (c.next_sibling.valid()) w.get_mut<Node>(c.next_sibling)->prev_sibling = c.prev_sibling;
    cn = w.get_mut<Node>(child);
    cn->parent = cn->next_sibling = cn->prev_sibling = Entity{};
}

bool set_parent(World& w, Entity child, Entity parent) {
    if (!w.alive(child) || !w.alive(parent) || child == parent) return false;
    for (Entity a = parent; a.valid();) {
        const Node* n = w.get<Node>(a);
        if (!n) break;
        if (n->parent == child) return false;
        a = n->parent;
    }
    w.add_despawn_hook(&unlink_on_despawn);
    detach(w, child);
    node_of(w, parent);  // may move the parent between archetypes
    node_of(w, child);
    Node& p = *w.get_mut<Node>(parent);
    Entity old_last = p.last_child;
    if (!p.first_child.valid()) p.first_child = child;
    p.last_child = child;
    if (old_last.valid()) w.get_mut<Node>(old_last)->next_sibling = child;
    Node& c = *w.get_mut<Node>(child);
    c.parent = parent;
    c.prev_sibling = old_last;
    c.next_sibling = Entity{};
    return true;
}

std::vector<Entity> children(const World& w, Entity e) {
    std::vector<Entity> out;
    const Node* n = w.get<Node>(e);
    for (Entity c = n ? n->first_child : Entity{}; c.valid(); c = w.get<Node>(c)->next_sibling) out.push_back(c);
    return out;
}

void despawn_recursive(World& w, Entity e) {
    if (!w.alive(e)) return;
    detach(w, e);
    std::vector<Entity> stack{e};
    while (!stack.empty()) {
        Entity x = stack.back();
        stack.pop_back();
        for (Entity c : children(w, x)) stack.push_back(c);
        w.despawn(x);
    }
}

namespace {
void propagate_down(World& w, Entity e, const Transform2& parent_global, Tick tick) {
    const Node* n = w.get<Node>(e);
    for (Entity c = n ? n->first_child : Entity{}; c.valid(); c = w.get<Node>(c)->next_sibling) {
        const LocalTransform* lt = w.get<LocalTransform>(c);
        GlobalTransform* gt = w.get_mut<GlobalTransform>(c, tick);
        if (!lt || !gt) continue;
        gt->t = compose(parent_global, lt->t);
        propagate_down(w, c, gt->t, tick);
    }
}
}  // namespace

void propagate_transforms(World& w, Tick tick, JobPool* pool) {
    // Only roots are written from their own task; children are written by the
    // task of their root, so every row has exactly one writer.
    Query<Read<LocalTransform>, Opt<Node>> roots(w);
    roots.with<GlobalTransform>();
    roots.par_each(pool, tick, 0, [&](Entity e, const LocalTransform& lt, const Node* n) {
        if (n && n->parent.valid()) return;
        GlobalTransform* gt = w.get_mut<GlobalTransform>(e, tick);
        gt->t = lt.t;
        propagate_down(w, e, gt->t, tick);
    });
}

}  // namespace wh
