#include "archetype.hpp"

#include <algorithm>
#include <cstring>
#include <new>

namespace wh {

namespace {
constexpr std::size_t kBlockAlign = 64;

std::size_t align_up(std::size_t v, std::size_t a) { return (v + a - 1) / a * a; }
}  // namespace

void AlignedFree::operator()(std::byte* p) const { ::operator delete[](p, std::align_val_t(align)); }

Archetype::Archetype(std::uint32_t id, std::vector<ComponentId> signature, const std::vector<ComponentInfo>& infos)
    : id_(id), signature_(std::move(signature)) {
    std::size_t per_row = sizeof(Entity);
    for (ComponentId c : signature_) {
        per_row += infos[c].size + 2 * sizeof(Tick);
        block_align_ = std::max<std::size_t>(block_align_, infos[c].align);
    }
    std::size_t slack = block_align_ * (signature_.size() * 3 + 1);
    std::size_t usable = kChunkBytes > slack ? kChunkBytes - slack : 0;
    capacity_ = std::uint32_t(std::max<std::size_t>(1, usable / per_row));

    std::size_t off = align_up(sizeof(Entity) * capacity_, kBlockAlign);
    ComponentId max_id = 0;
    for (ComponentId c : signature_) {
        ColumnLayout col;
        col.id = c;
        col.size = infos[c].size;
        off = align_up(off, std::max<std::size_t>(infos[c].align, 16));
        col.data_offset = off;
        off += std::size_t(col.size) * capacity_;
        off = align_up(off, alignof(Tick));
        col.added_offset = off;
        off += sizeof(Tick) * capacity_;
        col.changed_offset = off;
        off += sizeof(Tick) * capacity_;
        columns_.push_back(col);
        max_id = std::max(max_id, c);
    }
    block_bytes_ = align_up(std::max<std::size_t>(off, 1), block_align_);
    column_lookup_.assign(signature_.empty() ? 0 : std::size_t(max_id) + 1, -1);
    for (std::size_t i = 0; i < columns_.size(); ++i) column_lookup_[columns_[i].id] = int(i);
}

std::uint32_t Archetype::push_row(Entity e) {
    std::uint32_t row = count_;
    std::size_t ci = row / capacity_;
    if (ci == chunks_.size()) {
        Chunk c;
        c.block = std::unique_ptr<std::byte[], AlignedFree>(
            static_cast<std::byte*>(::operator new[](block_bytes_, std::align_val_t(block_align_))), AlignedFree{block_align_});
        std::memset(c.block.get(), 0, block_bytes_);
        chunks_.push_back(std::move(c));
    }
    entities(ci)[row % capacity_] = e;
    chunks_[ci].count++;
    count_++;
    return row;
}

Entity Archetype::swap_remove(std::uint32_t row) {
    std::uint32_t last = count_ - 1;
    Entity moved{};
    if (row != last) {
        for (std::size_t c = 0; c < columns_.size(); ++c) {
            int col = int(c);
            std::memcpy(value_ptr(row, col), value_ptr(last, col), columns_[c].size);
            added_tick(row, col) = added_tick(last, col);
            changed_tick(row, col) = changed_tick(last, col);
        }
        moved = entity_at(last);
        entities(row / capacity_)[row % capacity_] = moved;
    }
    std::size_t lc = last / capacity_;
    chunks_[lc].count--;
    count_--;
    if (chunks_[lc].count == 0) chunks_.pop_back();
    return moved;
}

}  // namespace wh
