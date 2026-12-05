#include "commands.hpp"

#include <algorithm>
#include <utility>

#include "hierarchy.hpp"

namespace wh {

void CommandBuffer::clear() {
    ops_.clear();
    parts_.clear();
    bytes_.clear();
    spawned_ = 0;
}

std::vector<Entity> CommandBuffer::apply(World& w, Tick tick) {
    std::vector<Entity> spawned;
    spawned.reserve(spawned_);
    auto resolve = [&](Entity e) {
        if (e.gen == kPendingGen && e.index < spawned.size()) return spawned[e.index];
        return e;
    };
    // Hierarchy helpers stamp ticks with the world tick.
    Tick saved_tick = w.tick();
    w.set_tick(tick);
    std::vector<Op> order = ops_;
    std::vector<std::pair<ComponentId, const void*>> parts;
    for (const Op& op : order) {
        Entity t = resolve(op.target);
        switch (op.kind) {
            case Kind::Spawn:
                parts.clear();
                for (std::uint32_t i = 0; i < op.size; ++i) {
                    const Part& p = parts_[op.offset + i];
                    parts.emplace_back(p.comp, bytes_.data() + p.offset);
                }
                spawned.push_back(w.spawn_raw(parts.data(), parts.size(), tick));
                break;
            case Kind::Despawn:
                w.despawn(t);
                break;
            case Kind::DespawnRecursive:
                wh::despawn_recursive(w, t);
                break;
            case Kind::Add:
                w.add_raw(t, op.comp, bytes_.data() + op.offset, tick);
                break;
            case Kind::Remove:
                w.remove_raw(t, op.comp);
                break;
            case Kind::SetParent:
                wh::set_parent(w, t, resolve(op.other));
                break;
        }
    }
    w.set_tick(saved_tick);
    clear();
    return spawned;
}

}  // namespace wh
