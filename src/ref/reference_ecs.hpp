// The naive reference ECS: a map from entity to a map from component type to
// value bytes. It is slow and obviously correct, and the randomized tests
// compare the archetype engine against it operation by operation. Its entity
// allocator follows the same documented policy as the engine: a LIFO free
// list, and the slot generation goes up by one on every despawn.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <vector>

#include "wh/core.hpp"

namespace ref {

class ReferenceEcs {
public:
    using Value = std::vector<std::uint8_t>;
    std::map<std::uint64_t, std::map<wh::ComponentId, Value>> entities;

    wh::Entity spawn(const std::map<wh::ComponentId, Value>& comps = {}) {
        wh::Entity e;
        if (!free_.empty()) {
            e.index = free_.back();
            free_.pop_back();
        } else {
            e.index = std::uint32_t(gens_.size());
            gens_.push_back(0);
        }
        e.gen = gens_[e.index];
        entities[e.bits()] = comps;
        return e;
    }
    bool alive(wh::Entity e) const { return entities.count(e.bits()) > 0; }
    bool despawn(wh::Entity e) {
        if (!entities.erase(e.bits())) return false;
        gens_[e.index]++;
        free_.push_back(e.index);
        return true;
    }
    void add(wh::Entity e, wh::ComponentId c, const Value& v) {
        auto it = entities.find(e.bits());
        if (it != entities.end()) it->second[c] = v;
    }
    bool remove(wh::Entity e, wh::ComponentId c) {
        auto it = entities.find(e.bits());
        return it != entities.end() && it->second.erase(c) > 0;
    }
    const Value* get(wh::Entity e, wh::ComponentId c) const {
        auto it = entities.find(e.bits());
        if (it == entities.end()) return nullptr;
        auto jt = it->second.find(c);
        return jt == it->second.end() ? nullptr : &jt->second;
    }
    // Entities with every `with` component and no `without` component, in
    // handle order.
    std::vector<wh::Entity> query(const std::vector<wh::ComponentId>& with, const std::vector<wh::ComponentId>& without) const {
        std::vector<wh::Entity> out;
        for (const auto& [bits, comps] : entities) {
            bool ok = std::all_of(with.begin(), with.end(), [&](wh::ComponentId c) { return comps.count(c) > 0; }) &&
                      std::none_of(without.begin(), without.end(), [&](wh::ComponentId c) { return comps.count(c) > 0; });
            if (ok) out.push_back(wh::Entity::from_bits(bits));
        }
        return out;
    }
    const std::vector<std::uint32_t>& generations() const { return gens_; }

private:
    std::vector<std::uint32_t> gens_;
    std::vector<std::uint32_t> free_;
};

}  // namespace ref
