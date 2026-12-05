// Deferred structural changes. Systems record spawns, despawns, adds and
// removes into a command buffer while queries are running; the scheduler
// applies the buffers afterwards, in a fixed order, at a single tick. Commands
// are applied in exactly the order they were recorded.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "world.hpp"

namespace wh {

class CommandBuffer {
public:
    // Placeholder handles for entities spawned by this buffer carry this
    // generation; they are resolved to real handles when the buffer is applied.
    // No live entity ever has it: slots retire before reaching it.
    static constexpr std::uint32_t kPendingGen = kRetiredGen;

    CommandBuffer() = default;
    explicit CommandBuffer(const World& w) : world_(&w) {}
    void bind(const World& w) { world_ = &w; }

    template <Component... Ts>
    Entity spawn(const Ts&... vs) {
        Op op{Kind::Spawn, {}, 0, std::uint32_t(parts_.size()), std::uint32_t(sizeof...(Ts)), {}};
        (parts_.push_back(Part{world_->id_of<Ts>(), store(&vs, sizeof(Ts)), sizeof(Ts)}), ...);
        ops_.push_back(op);
        return Entity{spawned_++, kPendingGen};
    }
    void despawn(Entity e) { ops_.push_back(Op{Kind::Despawn, e, 0, 0, 0, {}}); }
    // Despawns `e` and every descendant in the hierarchy.
    void despawn_recursive(Entity e) { ops_.push_back(Op{Kind::DespawnRecursive, e, 0, 0, 0, {}}); }
    template <Component T>
    void add(Entity e, const T& v) {
        ops_.push_back(Op{Kind::Add, e, world_->id_of<T>(), store(&v, sizeof(T)), sizeof(T), {}});
    }
    template <Component T>
    void remove(Entity e) { ops_.push_back(Op{Kind::Remove, e, world_->id_of<T>(), 0, 0, {}}); }
    void set_parent(Entity child, Entity parent) { ops_.push_back(Op{Kind::SetParent, child, 0, 0, 0, parent}); }

    // Untyped variants used by the randomized tests.
    void add_raw(Entity e, ComponentId c, const void* v, std::uint32_t size) {
        ops_.push_back(Op{Kind::Add, e, c, store(v, size), size, {}});
    }
    void remove_raw(Entity e, ComponentId c) { ops_.push_back(Op{Kind::Remove, e, c, 0, 0, {}}); }

    bool empty() const { return ops_.empty(); }
    std::size_t size() const { return ops_.size(); }

    // Applies every command in recording order at `tick`, then clears the
    // buffer. Returns the real handles of the entities this buffer spawned.
    std::vector<Entity> apply(World& w, Tick tick);
    void clear();

private:
    enum class Kind : std::uint8_t { Spawn, Despawn, DespawnRecursive, Add, Remove, SetParent };
    struct Op {
        Kind kind;
        Entity target;
        ComponentId comp;
        std::uint32_t offset;  // byte offset, or first part for Spawn
        std::uint32_t size;    // value size, or part count for Spawn
        Entity other;          // parent for SetParent
    };
    struct Part {
        ComponentId comp;
        std::uint32_t offset;
        std::uint32_t size;
    };

    std::uint32_t store(const void* p, std::size_t n) {
        std::uint32_t off = std::uint32_t(bytes_.size());
        bytes_.resize(bytes_.size() + n);
        if (n) std::memcpy(bytes_.data() + off, p, n);
        return off;
    }

    const World* world_ = nullptr;
    std::vector<Op> ops_;
    std::vector<Part> parts_;
    std::vector<std::uint8_t> bytes_;
    std::uint32_t spawned_ = 0;
};

}  // namespace wh
