// The world: entity allocator, archetype tables, archetype graph and resources.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "archetype.hpp"
#include "core.hpp"
#include "resources.hpp"

namespace wh {

struct EntityLocation {
    std::uint32_t arch = kInvalidIndex;
    std::uint32_t row = 0;
};

// Lives in the world (and so in snapshots): the frame number and the base
// tick of the previous frame, from which each system's last-run tick follows.
// Every World has one from construction, so a snapshot taken before the first
// frame also rolls the clock back.
struct FrameClock {
    static constexpr const char* kName = "FrameClock";
    std::uint64_t frame = 0;
    Tick last_base = 0;
    // Explicit, so no padding bytes (whose contents are unspecified) reach saves and hashes.
    std::uint32_t reserved = 0;
};

class World {
public:
    World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    // ---- components -------------------------------------------------------
    template <Component T>
    ComponentId component_id() {
        assert_padding_free<T>();
        auto it = component_by_tag_.find(type_tag<T>());
        if (it != component_by_tag_.end()) return it->second;
        return register_component(type_tag<T>(), ComponentInfo{T::kName, sizeof(T), alignof(T)});
    }
    // Lookup without registration: safe to call from parallel systems.
    template <Component T>
    ComponentId id_of() const {
        assert_padding_free<T>();
        int id = find_id<T>();
        if (id < 0) throw std::logic_error(std::string("component not registered: ") + T::kName);
        return ComponentId(id);
    }
    ComponentId register_component(const void* tag, ComponentInfo info);
    const std::vector<ComponentInfo>& component_infos() const { return infos_; }
    int find_component_by_name(const std::string& name) const;

    // ---- entities ---------------------------------------------------------
    Entity spawn();
    template <Component... Ts>
    Entity spawn_with(const Ts&... vs) {
        std::array<std::pair<ComponentId, const void*>, sizeof...(Ts)> parts{
            std::pair<ComponentId, const void*>{component_id<Ts>(), &vs}...};
        return spawn_raw(parts.data(), parts.size(), tick_);
    }
    // Spawns directly into the archetype of the given components.
    Entity spawn_raw(const std::pair<ComponentId, const void*>* parts, std::size_t n, Tick tick);
    // Despawns `e`. Registered despawn hooks run first, while `e` is still
    // alive (the hierarchy uses one to unlink the entity from its parent and
    // children so no Node is left pointing at a dead handle).
    bool despawn(Entity e);
    using DespawnHook = void (*)(World&, Entity);
    void add_despawn_hook(DespawnHook h) {
        if (std::find(despawn_hooks_.begin(), despawn_hooks_.end(), h) == despawn_hooks_.end()) despawn_hooks_.push_back(h);
    }
    bool alive(Entity e) const {
        return e.index < gens_.size() && gens_[e.index] == e.gen && locs_[e.index].arch != kInvalidIndex;
    }
    std::uint32_t entity_count() const { return alive_count_; }
    EntityLocation location(Entity e) const { return alive(e) ? locs_[e.index] : EntityLocation{}; }

    template <Component T>
    void add(Entity e, const T& v) { add_raw(e, component_id<T>(), &v, tick_); }
    template <Component T>
    bool remove(Entity e) { return remove_raw(e, component_id<T>()); }
    template <Component T>
    bool has(Entity e) const { return get_raw(e, find_id<T>()) != nullptr; }
    template <Component T>
    const T* get(Entity e) const { return static_cast<const T*>(get_raw(e, find_id<T>())); }
    // Mutable access marks the component changed at `tick`.
    template <Component T>
    T* get_mut(Entity e, Tick tick) { return static_cast<T*>(get_mut_raw(e, find_id<T>(), tick)); }
    template <Component T>
    T* get_mut(Entity e) { return get_mut<T>(e, tick_); }

    void add_raw(Entity e, ComponentId c, const void* value, Tick tick);
    bool remove_raw(Entity e, ComponentId c);
    const void* get_raw(Entity e, int c) const;
    void* get_mut_raw(Entity e, int c, Tick tick);
    Tick added_tick(Entity e, ComponentId c) const;
    Tick changed_tick(Entity e, ComponentId c) const;

    // ---- ticks ------------------------------------------------------------
    Tick tick() const { return tick_; }
    void set_tick(Tick t) { tick_ = t; }
    Tick advance_tick() { return ++tick_; }

    // ---- archetypes -------------------------------------------------------
    std::size_t archetype_count() const { return archetypes_.size(); }
    const Archetype& archetype(std::size_t i) const { return *archetypes_[i]; }
    std::uint32_t archetype_for(std::vector<ComponentId> signature);

    // ---- allocator state (for serialization) ------------------------------
    const std::vector<std::uint32_t>& generations() const { return gens_; }
    const std::vector<std::uint32_t>& free_list() const { return free_; }

    // ---- resources --------------------------------------------------------
    template <class T>
    T& insert_resource(T v) {
        auto it = resource_by_tag_.find(type_tag<T>());
        if (it != resource_by_tag_.end()) {
            auto& slot = static_cast<ResourceSlot<T>&>(*resources_[it->second]);
            slot.value = std::move(v);
            return slot.value;
        }
        auto slot = std::make_unique<ResourceSlot<T>>(std::move(v));
        T& ref = slot->value;
        resource_by_tag_[type_tag<T>()] = resources_.size();
        resources_.push_back(std::move(slot));
        return ref;
    }
    template <class T>
    T* resource() {
        auto it = resource_by_tag_.find(type_tag<T>());
        return it == resource_by_tag_.end() ? nullptr : &static_cast<ResourceSlot<T>&>(*resources_[it->second]).value;
    }
    template <class T>
    T& res() {
        T* p = resource<T>();
        if (!p) throw std::logic_error("missing resource " + resource_name<T>());
        return *p;
    }
    std::vector<std::unique_ptr<ResourceBase>>& resources() { return resources_; }
    const std::vector<std::unique_ptr<ResourceBase>>& resources() const { return resources_; }

    // Swaps event buffers. Call once per frame after all systems ran.
    void end_frame() {
        for (auto& r : resources_) r->frame_end();
    }

    // Name of a registered component or resource type tag ("" if unknown).
    std::string name_of_tag(const void* tag) const {
        if (auto it = component_by_tag_.find(tag); it != component_by_tag_.end()) return infos_[it->second].name;
        if (auto it = resource_by_tag_.find(tag); it != resource_by_tag_.end()) return resources_[it->second]->name;
        return {};
    }

    // Queries hold raw pointers into chunks while they iterate, so a
    // structural change (spawn, despawn, adding or removing a component)
    // during iteration would invalidate them. Queries bump this counter and
    // structural changes throw std::logic_error while it is non-zero; record
    // them in a CommandBuffer instead.
    class IterationGuard {
    public:
        explicit IterationGuard(const World& w) : w_(w) { w_.iterating_.fetch_add(1, std::memory_order_relaxed); }
        ~IterationGuard() { w_.iterating_.fetch_sub(1, std::memory_order_relaxed); }
        IterationGuard(const IterationGuard&) = delete;
        IterationGuard& operator=(const IterationGuard&) = delete;

    private:
        const World& w_;
    };
    bool iterating() const { return iterating_.load(std::memory_order_relaxed) != 0; }

    // Returns an empty string when every structural invariant holds.
    std::string check_invariants() const;

    // Used by the loader: rebuilds allocator state wholesale.
    void restore_allocator(std::vector<std::uint32_t> gens, std::vector<std::uint32_t> free_list);
    // Used by the loader: appends a row for an entity with a known handle.
    std::uint32_t place_loaded(Entity e, std::uint32_t arch);

private:
    template <Component T>
    int find_id() const {
        auto it = component_by_tag_.find(type_tag<T>());
        return it == component_by_tag_.end() ? -1 : int(it->second);
    }
    std::uint32_t edge(std::uint32_t from, ComponentId c, bool add);
    void check_not_iterating(const char* what) const {
        if (iterating()) throw std::logic_error(std::string(what) + " during query iteration; use a CommandBuffer");
    }
    std::uint32_t move_entity(Entity e, std::uint32_t to);

    std::vector<ComponentInfo> infos_;
    std::unordered_map<const void*, ComponentId> component_by_tag_;
    std::vector<std::unique_ptr<Archetype>> archetypes_;
    std::map<std::vector<ComponentId>, std::uint32_t> archetype_by_sig_;
    std::vector<std::uint32_t> gens_;
    std::vector<EntityLocation> locs_;
    std::vector<std::uint32_t> free_;
    std::uint32_t alive_count_ = 0;
    Tick tick_ = 1;
    std::vector<DespawnHook> despawn_hooks_;
    mutable std::atomic<int> iterating_{0};
    std::vector<std::unique_ptr<ResourceBase>> resources_;
    std::unordered_map<const void*, std::size_t> resource_by_tag_;
};

}  // namespace wh
