#include "world.hpp"

#include <cstring>
#include <set>

namespace wh {

World::World() {
    archetype_for({});
    insert_resource(FrameClock{});
}

ComponentId World::register_component(const void* tag, ComponentInfo info) {
    if (infos_.size() >= 0xffff) throw std::length_error("too many component types");
    for (const auto& existing : infos_)
        if (std::strcmp(existing.name, info.name) == 0)
            throw std::logic_error(std::string("duplicate component name ") + info.name);
    ComponentId id = ComponentId(infos_.size());
    infos_.push_back(info);
    component_by_tag_[tag] = id;
    return id;
}

int World::find_component_by_name(const std::string& name) const {
    for (std::size_t i = 0; i < infos_.size(); ++i)
        if (name == infos_[i].name) return int(i);
    return -1;
}

std::uint32_t World::archetype_for(std::vector<ComponentId> sig) {
    std::sort(sig.begin(), sig.end());
    auto it = archetype_by_sig_.find(sig);
    if (it != archetype_by_sig_.end()) return it->second;
    std::uint32_t id = std::uint32_t(archetypes_.size());
    archetypes_.push_back(std::make_unique<Archetype>(id, sig, infos_));
    archetype_by_sig_.emplace(std::move(sig), id);
    return id;
}

// Follows (or creates) the cached graph edge from `from` that adds or removes c.
std::uint32_t World::edge(std::uint32_t from, ComponentId c, bool add) {
    auto& edges = add ? archetypes_[from]->add_edges : archetypes_[from]->remove_edges;
    for (const auto& [comp, to] : edges)
        if (comp == c) return to;
    std::vector<ComponentId> sig = archetypes_[from]->signature();
    if (add) {
        sig.push_back(c);
    } else {
        sig.erase(std::find(sig.begin(), sig.end(), c));
    }
    std::uint32_t to = archetype_for(std::move(sig));
    // Archetypes are heap-allocated, so `edges` is still valid; re-fetch for clarity.
    auto& edges2 = add ? archetypes_[from]->add_edges : archetypes_[from]->remove_edges;
    edges2.emplace_back(c, to);
    auto& back = add ? archetypes_[to]->remove_edges : archetypes_[to]->add_edges;
    back.emplace_back(c, from);
    return to;
}

Entity World::spawn() { return spawn_raw(nullptr, 0, tick_); }

Entity World::spawn_raw(const std::pair<ComponentId, const void*>* parts, std::size_t n, Tick tick) {
    check_not_iterating("spawn");
    std::vector<ComponentId> sig(n);
    for (std::size_t i = 0; i < n; ++i) sig[i] = parts[i].first;
    std::sort(sig.begin(), sig.end());
    if (std::adjacent_find(sig.begin(), sig.end()) != sig.end()) throw std::logic_error("duplicate component in spawn");
    std::uint32_t arch = archetype_for(sig);

    Entity e;
    if (!free_.empty()) {
        e.index = free_.back();
        free_.pop_back();
        e.gen = gens_[e.index];
    } else {
        if (gens_.size() >= kInvalidIndex) throw std::length_error("entity slots exhausted");
        e.index = std::uint32_t(gens_.size());
        gens_.push_back(0);
        locs_.push_back({});
        e.gen = 0;
    }
    Archetype& a = *archetypes_[arch];
    std::uint32_t row = a.push_row(e);
    for (std::size_t i = 0; i < n; ++i) {
        int col = a.column_of(parts[i].first);
        std::memcpy(a.value_ptr(row, col), parts[i].second, a.columns()[std::size_t(col)].size);
        a.added_tick(row, col) = tick;
        a.changed_tick(row, col) = tick;
    }
    locs_[e.index] = {arch, row};
    alive_count_++;
    return e;
}

bool World::despawn(Entity e) {
    if (!alive(e)) return false;
    check_not_iterating("despawn");
    for (DespawnHook h : despawn_hooks_) h(*this, e);
    if (!alive(e)) return false;  // a hook despawned it already
    EntityLocation loc = locs_[e.index];
    Entity moved = archetypes_[loc.arch]->swap_remove(loc.row);
    if (moved.valid()) locs_[moved.index].row = loc.row;
    locs_[e.index] = {};
    if (++gens_[e.index] != kRetiredGen) free_.push_back(e.index);  // else the slot is retired
    alive_count_--;
    return true;
}

std::uint32_t World::move_entity(Entity e, std::uint32_t to) {
    EntityLocation loc = locs_[e.index];
    Archetype& src = *archetypes_[loc.arch];
    Archetype& dst = *archetypes_[to];
    std::uint32_t row = dst.push_row(e);
    for (std::size_t c = 0; c < dst.columns().size(); ++c) {
        int sc = src.column_of(dst.columns()[c].id);
        if (sc < 0) continue;
        int dc = int(c);
        std::memcpy(dst.value_ptr(row, dc), src.value_ptr(loc.row, sc), dst.columns()[c].size);
        dst.added_tick(row, dc) = src.added_tick(loc.row, sc);
        dst.changed_tick(row, dc) = src.changed_tick(loc.row, sc);
    }
    Entity moved = src.swap_remove(loc.row);
    if (moved.valid()) locs_[moved.index].row = loc.row;
    locs_[e.index] = {to, row};
    return row;
}

void World::add_raw(Entity e, ComponentId c, const void* value, Tick tick) {
    if (!alive(e)) return;
    EntityLocation loc = locs_[e.index];
    Archetype* a = archetypes_[loc.arch].get();
    int col = a->column_of(c);
    if (col >= 0) {
        std::memcpy(a->value_ptr(loc.row, col), value, a->columns()[std::size_t(col)].size);
        a->changed_tick(loc.row, col) = tick;
        return;
    }
    check_not_iterating("adding a component");
    std::uint32_t to = edge(loc.arch, c, true);
    std::uint32_t row = move_entity(e, to);
    a = archetypes_[to].get();
    col = a->column_of(c);
    std::memcpy(a->value_ptr(row, col), value, a->columns()[std::size_t(col)].size);
    a->added_tick(row, col) = tick;
    a->changed_tick(row, col) = tick;
}

bool World::remove_raw(Entity e, ComponentId c) {
    if (!alive(e)) return false;
    EntityLocation loc = locs_[e.index];
    if (!archetypes_[loc.arch]->has(c)) return false;
    check_not_iterating("removing a component");
    move_entity(e, edge(loc.arch, c, false));
    return true;
}

const void* World::get_raw(Entity e, int c) const {
    if (c < 0 || !alive(e)) return nullptr;
    EntityLocation loc = locs_[e.index];
    const Archetype& a = *archetypes_[loc.arch];
    int col = a.column_of(ComponentId(c));
    return col < 0 ? nullptr : a.value_ptr(loc.row, col);
}

void* World::get_mut_raw(Entity e, int c, Tick tick) {
    if (c < 0 || !alive(e)) return nullptr;
    EntityLocation loc = locs_[e.index];
    Archetype& a = *archetypes_[loc.arch];
    int col = a.column_of(ComponentId(c));
    if (col < 0) return nullptr;
    a.changed_tick(loc.row, col) = tick;
    return a.value_ptr(loc.row, col);
}

Tick World::added_tick(Entity e, ComponentId c) const {
    if (!alive(e)) return 0;
    EntityLocation loc = locs_[e.index];
    int col = archetypes_[loc.arch]->column_of(c);
    return col < 0 ? 0 : archetypes_[loc.arch]->added_tick(loc.row, col);
}

Tick World::changed_tick(Entity e, ComponentId c) const {
    if (!alive(e)) return 0;
    EntityLocation loc = locs_[e.index];
    int col = archetypes_[loc.arch]->column_of(c);
    return col < 0 ? 0 : archetypes_[loc.arch]->changed_tick(loc.row, col);
}

void World::restore_allocator(std::vector<std::uint32_t> gens, std::vector<std::uint32_t> free_list) {
    if (alive_count_ != 0) throw std::logic_error("restore_allocator needs an empty world");
    gens_ = std::move(gens);
    free_ = std::move(free_list);
    locs_.assign(gens_.size(), EntityLocation{});
}

std::uint32_t World::place_loaded(Entity e, std::uint32_t arch) {
    if (e.index >= gens_.size() || gens_[e.index] != e.gen || e.gen == kRetiredGen ||
        locs_[e.index].arch != kInvalidIndex || arch >= archetypes_.size())
        throw std::runtime_error("corrupt entity table");
    std::uint32_t row = archetypes_[arch]->push_row(e);
    locs_[e.index] = {arch, row};
    alive_count_++;
    return row;
}

std::string World::check_invariants() const {
    std::size_t rows = 0;
    std::vector<char> seen(gens_.size(), 0);
    for (const auto& ap : archetypes_) {
        const Archetype& a = *ap;
        std::size_t cap = a.chunk_capacity();
        std::size_t expect_chunks = (a.size() + cap - 1) / cap;
        if (a.chunk_count() != expect_chunks) return "archetype " + std::to_string(a.id()) + " has wrong chunk count";
        for (std::size_t ci = 0; ci < a.chunk_count(); ++ci) {
            std::size_t want = ci + 1 < a.chunk_count() ? cap : a.size() - cap * ci;
            if (a.chunk(ci).count != want) return "chunk row count mismatch";
        }
        for (std::uint32_t r = 0; r < a.size(); ++r) {
            Entity e = a.entity_at(r);
            if (!alive(e)) return "dead entity in archetype row";
            if (seen[e.index]++) return "entity stored in two rows";
            if (locs_[e.index].arch != a.id() || locs_[e.index].row != r) return "entity location does not match its row";
        }
        rows += a.size();
    }
    if (rows != alive_count_) return "row total differs from live entity count";
    std::set<std::uint32_t> free_set(free_.begin(), free_.end());
    if (free_set.size() != free_.size()) return "duplicate slot in free list";
    for (std::uint32_t i : free_) {
        if (i >= gens_.size()) return "free list names a slot that does not exist";
        if (locs_[i].arch != kInvalidIndex) return "free slot is occupied";
        if (gens_[i] == kRetiredGen) return "retired slot in free list";
    }
    std::size_t retired = 0;
    for (std::size_t i = 0; i < gens_.size(); ++i)
        if (gens_[i] == kRetiredGen) {
            if (locs_[i].arch != kInvalidIndex) return "retired slot is occupied";
            ++retired;
        }
    if (free_.size() + alive_count_ + retired != gens_.size()) return "slots leaked";
    return {};
}

}  // namespace wh
