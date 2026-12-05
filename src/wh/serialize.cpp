#include "serialize.hpp"

#include <algorithm>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>

#include "bytes.hpp"

namespace wh {

std::uint64_t fnv1a64(const std::uint8_t* p, std::size_t n) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

std::vector<std::uint8_t> save_world(const World& w) {
    ByteWriter out;
    out.bytes("WRNH", 4);
    out.u32(kFormatVersion);
    const auto& infos = w.component_infos();
    out.u32(std::uint32_t(infos.size()));
    for (const auto& c : infos) {
        out.str(c.name);
        out.u32(c.size);
        out.u32(c.align);
    }
    out.u32(std::uint32_t(w.archetype_count()));
    for (std::size_t i = 0; i < w.archetype_count(); ++i) {
        const auto& sig = w.archetype(i).signature();
        out.u32(std::uint32_t(sig.size()));
        for (ComponentId c : sig) out.u16(c);
    }
    out.u32(std::uint32_t(w.generations().size()));
    for (std::uint32_t g : w.generations()) out.u32(g);
    out.u32(std::uint32_t(w.free_list().size()));
    for (std::uint32_t f : w.free_list()) out.u32(f);
    out.u32(w.tick());
    for (std::size_t i = 0; i < w.archetype_count(); ++i) {
        const Archetype& a = w.archetype(i);
        out.u32(a.size());
        for (std::uint32_t r = 0; r < a.size(); ++r) out.u64(a.entity_at(r).bits());
        for (std::size_t c = 0; c < a.columns().size(); ++c) {
            int col = int(c);
            for (std::size_t ci = 0; ci < a.chunk_count(); ++ci)
                out.bytes(a.column_data(ci, col), std::size_t(a.chunk(ci).count) * a.columns()[c].size);
            for (std::uint32_t r = 0; r < a.size(); ++r) out.u32(a.added_tick(r, col));
            for (std::uint32_t r = 0; r < a.size(); ++r) out.u32(a.changed_tick(r, col));
        }
    }
    std::uint32_t nres = 0;
    for (const auto& r : w.resources()) nres += r->snapshotted() ? 1u : 0u;
    out.u32(nres);
    for (const auto& r : w.resources()) {
        if (!r->snapshotted()) continue;
        ByteWriter sub;
        r->save(sub);
        out.str(r->name);
        out.u32(std::uint32_t(sub.data.size()));
        out.bytes(sub.data.data(), sub.data.size());
    }
    return std::move(out.data);
}

namespace {

struct ParsedArchetype {
    std::vector<std::uint16_t> saved_sig;  // saved component indices
    std::vector<ComponentId> col_ids;      // saved_sig mapped to this world's ids
    std::vector<ComponentId> sig;          // col_ids sorted
    std::vector<Entity> entities;
    std::vector<const std::uint8_t*> columns;  // per saved column: values, added ticks, changed ticks
};

struct ParsedResource {
    std::string name;
    const std::uint8_t* data;
    std::uint32_t len;
};

// Reads and checks the whole save without touching the world.
struct ParsedSave {
    std::vector<std::uint32_t> sizes;
    std::vector<ParsedArchetype> archetypes;
    std::vector<std::uint32_t> gens, free_list;
    Tick tick = 0;
    std::vector<ParsedResource> resources;
};

ParsedSave parse_save(const World& w, const std::vector<std::uint8_t>& bytes) {
    ParsedSave ps;
    ByteReader in(bytes);
    char magic[4];
    in.bytes(magic, 4);
    if (std::memcmp(magic, "WRNH", 4) != 0) throw std::runtime_error("not a Wrenhollow save");
    std::uint32_t version = in.u32();
    if (version != kFormatVersion) throw std::runtime_error("unsupported save version " + std::to_string(version));

    std::uint32_t ncomp = in.count(12);
    std::vector<ComponentId> remap(ncomp);
    ps.sizes.resize(ncomp);
    for (std::uint32_t i = 0; i < ncomp; ++i) {
        std::string name = in.str();
        std::uint32_t size = in.u32(), align = in.u32();
        int id = w.find_component_by_name(name);
        if (id < 0) throw std::runtime_error("save uses unregistered component " + name);
        const ComponentInfo& info = w.component_infos()[std::size_t(id)];
        if (info.size != size || info.align != align) throw std::runtime_error("schema mismatch for component " + name);
        for (std::uint32_t k = 0; k < i; ++k)
            if (remap[k] == ComponentId(id)) throw std::runtime_error("component " + name + " listed twice");
        remap[i] = ComponentId(id);
        ps.sizes[i] = size;
    }
    std::uint32_t narch = in.count(4);
    ps.archetypes.resize(narch);
    std::set<std::vector<ComponentId>> sigs;
    for (auto& pa : ps.archetypes) {
        std::uint32_t n = in.count(2);
        for (std::uint32_t k = 0; k < n; ++k) {
            std::uint16_t c = in.u16();
            if (c >= ncomp || (k > 0 && c <= pa.saved_sig.back())) throw std::runtime_error("corrupt archetype signature");
            pa.saved_sig.push_back(c);
            pa.col_ids.push_back(remap[c]);
        }
        pa.sig = pa.col_ids;
        std::sort(pa.sig.begin(), pa.sig.end());
        if (!sigs.insert(pa.sig).second) throw std::runtime_error("archetype listed twice");
    }
    ps.gens.resize(in.count(4));
    for (auto& g : ps.gens) g = in.u32();
    ps.free_list.resize(in.count(4));
    for (auto& f : ps.free_list) f = in.u32();
    ps.tick = in.u32();

    // Entity table: every slot is exactly one of alive, free or retired.
    std::vector<char> state(ps.gens.size(), 0);  // 1 alive, 2 free
    for (std::uint32_t f : ps.free_list) {
        if (f >= ps.gens.size() || state[f] != 0 || ps.gens[f] == kRetiredGen) throw std::runtime_error("corrupt free list");
        state[f] = 2;
    }
    for (auto& pa : ps.archetypes) {
        std::uint32_t rows = in.count(8);
        pa.entities.resize(rows);
        for (auto& e : pa.entities) {
            e = Entity::from_bits(in.u64());
            if (e.index >= ps.gens.size() || state[e.index] != 0 || ps.gens[e.index] != e.gen || e.gen == kRetiredGen)
                throw std::runtime_error("corrupt entity table");
            state[e.index] = 1;
        }
        for (std::uint16_t c : pa.saved_sig) {
            pa.columns.push_back(in.view(std::size_t(ps.sizes[c]) * rows));
            pa.columns.push_back(in.view(std::size_t(4) * rows));
            pa.columns.push_back(in.view(std::size_t(4) * rows));
        }
    }
    for (std::size_t i = 0; i < ps.gens.size(); ++i)
        if (state[i] == 0 && ps.gens[i] != kRetiredGen) throw std::runtime_error("entity slot is neither alive nor free");

    std::uint32_t nres = in.count(8);
    for (std::uint32_t i = 0; i < nres; ++i) {
        ParsedResource r;
        r.name = in.str();
        r.len = in.u32();
        r.data = in.view(r.len);
        bool found = false;
        for (const auto& slot : w.resources()) found = found || (slot->name == r.name && slot->snapshotted());
        if (!found) throw std::runtime_error("save has unknown resource " + r.name);
        ps.resources.push_back(std::move(r));
    }
    if (!in.done()) throw std::runtime_error("trailing bytes in save");
    return ps;
}

std::uint32_t read_u32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

void apply_save(World& w, const ParsedSave& ps) {
    std::vector<std::uint32_t> arch_ids;
    for (const auto& pa : ps.archetypes) arch_ids.push_back(w.archetype_for(pa.sig));

    // Empty the world, then rebuild rows archetype by archetype.
    std::vector<Entity> all;
    for (std::size_t i = 0; i < w.archetype_count(); ++i)
        for (std::uint32_t r = 0; r < w.archetype(i).size(); ++r) all.push_back(w.archetype(i).entity_at(r));
    for (Entity e : all) w.despawn(e);
    w.restore_allocator(ps.gens, ps.free_list);
    w.set_tick(ps.tick);

    for (std::size_t i = 0; i < ps.archetypes.size(); ++i) {
        const ParsedArchetype& pa = ps.archetypes[i];
        const Archetype& a = w.archetype(arch_ids[i]);
        std::size_t rows = pa.entities.size();
        std::vector<std::uint32_t> placed(rows);
        for (std::size_t r = 0; r < rows; ++r) placed[r] = w.place_loaded(pa.entities[r], arch_ids[i]);
        // Saved columns follow the saved signature order, which matches the
        // current order only if the ids sort the same; look each one up.
        for (std::size_t k = 0; k < pa.saved_sig.size(); ++k) {
            int col = a.column_of(pa.col_ids[k]);
            std::uint32_t size = ps.sizes[pa.saved_sig[k]];
            const std::uint8_t* values = pa.columns[3 * k];
            const std::uint8_t* added = pa.columns[3 * k + 1];
            const std::uint8_t* changed = pa.columns[3 * k + 2];
            for (std::size_t r = 0; r < rows; ++r) {
                std::memcpy(a.value_ptr(placed[r], col), values + r * size, size);
                a.added_tick(placed[r], col) = read_u32(added + 4 * r);
                a.changed_tick(placed[r], col) = read_u32(changed + 4 * r);
            }
        }
    }
    for (const ParsedResource& pr : ps.resources)
        for (auto& r : w.resources()) {
            if (r->name != pr.name || !r->snapshotted()) continue;
            ByteReader sub(pr.data, pr.len);
            r->load(sub);
            if (!sub.done()) throw std::runtime_error("resource " + pr.name + " has trailing bytes");
        }
    std::string bad = w.check_invariants();
    if (bad.empty()) return;
    throw std::runtime_error("loaded world is inconsistent: " + bad);
}

}  // namespace

void load_world(World& w, const std::vector<std::uint8_t>& bytes) {
    // Everything is parsed and checked before the world is touched, so a
    // malformed file throws std::runtime_error and leaves `w` as it was. Only
    // a resource's own load() can still fail after entities were replaced; in
    // that case the previous state is restored from a backup before rethrowing.
    ParsedSave ps = parse_save(w, bytes);
    std::vector<std::uint8_t> backup = save_world(w);
    try {
        apply_save(w, ps);
    } catch (...) {
        apply_save(w, parse_save(w, backup));
        throw;
    }
}

void SnapshotRing::push(std::uint64_t frame, const World& w) {
    frames_.emplace_back(frame, save_world(w));
    while (frames_.size() > capacity_) frames_.pop_front();
}

bool SnapshotRing::restore(std::uint64_t frame, World& w) const {
    for (const auto& [f, bytes] : frames_)
        if (f == frame) {
            load_world(w, bytes);
            return true;
        }
    return false;
}

}  // namespace wh
