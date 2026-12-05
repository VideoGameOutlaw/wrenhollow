// Archetype tables: every entity with exactly the same set of components lives
// in one archetype. Rows are stored in fixed-size chunks; inside a chunk each
// component is a contiguous column (structure of arrays), followed by two tick
// arrays used for change detection.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "core.hpp"

namespace wh {

struct ComponentInfo {
    const char* name = nullptr;
    std::uint32_t size = 0;
    std::uint32_t align = 1;
};

inline constexpr std::size_t kChunkBytes = 16 * 1024;

struct ColumnLayout {
    ComponentId id = 0;
    std::uint32_t size = 0;
    std::size_t data_offset = 0;     // byte offset of the value array in a chunk
    std::size_t added_offset = 0;    // Tick[capacity]
    std::size_t changed_offset = 0;  // Tick[capacity]
};

struct AlignedFree {
    std::size_t align = 64;
    void operator()(std::byte* p) const;
};

struct Chunk {
    std::unique_ptr<std::byte[], AlignedFree> block;
    std::uint32_t count = 0;
};

class Archetype {
public:
    Archetype(std::uint32_t id, std::vector<ComponentId> signature, const std::vector<ComponentInfo>& infos);

    std::uint32_t id() const { return id_; }
    const std::vector<ComponentId>& signature() const { return signature_; }
    const std::vector<ColumnLayout>& columns() const { return columns_; }
    std::uint32_t chunk_capacity() const { return capacity_; }
    // Alignment of every chunk block: 64 or the largest component alignment.
    std::size_t block_alignment() const { return block_align_; }
    std::uint32_t size() const { return count_; }
    std::size_t chunk_count() const { return chunks_.size(); }
    const Chunk& chunk(std::size_t i) const { return chunks_[i]; }

    // Column slot of component `c`, or -1 when the archetype lacks it.
    int column_of(ComponentId c) const {
        return c < column_lookup_.size() ? column_lookup_[c] : -1;
    }
    bool has(ComponentId c) const { return column_of(c) >= 0; }

    // Raw pointers into chunk storage.
    Entity* entities(std::size_t chunk) const {
        return reinterpret_cast<Entity*>(chunks_[chunk].block.get());
    }
    std::byte* column_data(std::size_t chunk, int col) const {
        return chunks_[chunk].block.get() + columns_[std::size_t(col)].data_offset;
    }
    Tick* added_ticks(std::size_t chunk, int col) const {
        return reinterpret_cast<Tick*>(chunks_[chunk].block.get() + columns_[std::size_t(col)].added_offset);
    }
    Tick* changed_ticks(std::size_t chunk, int col) const {
        return reinterpret_cast<Tick*>(chunks_[chunk].block.get() + columns_[std::size_t(col)].changed_offset);
    }

    // Row addressing: row r lives in chunk r / capacity at slot r % capacity.
    std::byte* value_ptr(std::uint32_t row, int col) const {
        return column_data(row / capacity_, col) + std::size_t(row % capacity_) * columns_[std::size_t(col)].size;
    }
    Entity entity_at(std::uint32_t row) const { return entities(row / capacity_)[row % capacity_]; }
    Tick& added_tick(std::uint32_t row, int col) const { return added_ticks(row / capacity_, col)[row % capacity_]; }
    Tick& changed_tick(std::uint32_t row, int col) const { return changed_ticks(row / capacity_, col)[row % capacity_]; }

    // Appends a row for `e`; values and ticks are left for the caller to fill.
    std::uint32_t push_row(Entity e);
    // Removes `row` by moving the last row into its place. Returns the entity
    // that moved into `row`, or an invalid entity when `row` was the last one.
    Entity swap_remove(std::uint32_t row);

    // Cached archetype graph edges.
    std::vector<std::pair<ComponentId, std::uint32_t>> add_edges;
    std::vector<std::pair<ComponentId, std::uint32_t>> remove_edges;

private:
    std::uint32_t id_;
    std::vector<ComponentId> signature_;
    std::vector<ColumnLayout> columns_;
    std::vector<int> column_lookup_;
    std::vector<Chunk> chunks_;
    std::uint32_t capacity_ = 1;
    std::size_t block_bytes_ = 0;
    std::size_t block_align_ = 64;  // at least the largest component alignment
    std::uint32_t count_ = 0;
};

}  // namespace wh
