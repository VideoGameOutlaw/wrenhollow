// Versioned binary save files, world hashing and snapshot/rollback.
//
// Layout (all integers little-endian):
//   "WRNH" u32 version
//   u32 components   { str name, u32 size, u32 align }
//   u32 archetypes   { u32 n, u16 component index * n }   (creation order)
//   u32 slots        { u32 generation }   u32 free { u32 slot }
//   u32 tick
//   per archetype: u32 rows, u64 entity * rows,
//                  per column: value bytes * rows, u32 added * rows, u32 changed * rows
//   u32 resources    { str name, u32 bytes, payload }
//
// Component values are stored as their in-memory bytes, so a save is portable
// between machines with the same endianness and struct layout; the schema
// (name, size, alignment) is checked on load.
#pragma once

#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

#include "world.hpp"

namespace wh {

inline constexpr std::uint32_t kFormatVersion = 1;

std::vector<std::uint8_t> save_world(const World& w);
// Replaces every entity and every snapshotted resource in `w` with the saved
// state. The components of the save must be registered in `w` (by name).
void load_world(World& w, const std::vector<std::uint8_t>& bytes);

std::uint64_t fnv1a64(const std::uint8_t* p, std::size_t n);
inline std::uint64_t world_hash(const World& w) {
    auto b = save_world(w);
    return fnv1a64(b.data(), b.size());
}

// Keeps the last `capacity` frames of saved state for rollback.
class SnapshotRing {
public:
    explicit SnapshotRing(std::size_t capacity) : capacity_(capacity) {}
    void push(std::uint64_t frame, const World& w);
    // Restores the snapshot taken at `frame`; false if it is no longer kept.
    bool restore(std::uint64_t frame, World& w) const;
    std::size_t size() const { return frames_.size(); }

private:
    std::size_t capacity_;
    std::deque<std::pair<std::uint64_t, std::vector<std::uint8_t>>> frames_;
};

}  // namespace wh
