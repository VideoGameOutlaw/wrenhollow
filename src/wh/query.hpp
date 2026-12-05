// Typed queries over archetype tables.
//
//   Query<Write<Position>, Read<Velocity>, Opt<Mass>> q(world);
//   q.without<Frozen>().each(this_tick, last_run, [](Entity e, Position& p, const Velocity& v, const Mass* m) {...});
//
// A query keeps the list of archetypes that match it. The list is extended
// incrementally whenever the world has created archetypes since the last use,
// so matching costs nothing per frame once the archetype set is stable.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <tuple>
#include <utility>
#include <vector>

#include "jobs.hpp"
#include "world.hpp"

namespace wh {

template <Component T>
struct Read {
    using type = T;
    static constexpr bool write = false, optional = false;
};
template <Component T>
struct Write {
    using type = T;
    static constexpr bool write = true, optional = false;
};
template <Component T>
struct Opt {
    using type = T;
    static constexpr bool write = false, optional = true;
};
template <Component T>
struct OptWrite {
    using type = T;
    static constexpr bool write = true, optional = true;
};

template <class... Access>
class Query {
    static constexpr std::size_t N = sizeof...(Access);

public:
    explicit Query(World& w) : world_(&w), ids_{w.component_id<typename Access::type>()...} {}

    template <Component T>
    Query& with() { return add_filter(with_, world_->component_id<T>()); }
    template <Component T>
    Query& without() { return add_filter(without_, world_->component_id<T>()); }
    // Untyped filters, for tools and tests that pick components at run time.
    Query& with_id(ComponentId c) { return add_filter(with_, c); }
    Query& without_id(ComponentId c) { return add_filter(without_, c); }
    // Only rows whose T was added / changed after `last_run` are visited.
    template <Component T>
    Query& added() { added_.push_back(world_->component_id<T>()); return with<T>(); }
    template <Component T>
    Query& changed() { changed_.push_back(world_->component_id<T>()); return with<T>(); }

    const std::vector<std::uint32_t>& matched_archetypes() {
        refresh();
        return matched_;
    }

    template <class F>
    void each(F&& f) { each(world_->tick(), 0, std::forward<F>(f)); }

    template <class F>
    void each(Tick this_run, Tick last_run, F&& f) {
        refresh();
        World::IterationGuard guard(*world_);
        for (std::uint32_t ai : matched_) {
            const Archetype& a = world_->archetype(ai);
            if (a.size() == 0) continue;
            auto cols = columns_of(a);
            for (std::size_t ci = 0; ci < a.chunk_count(); ++ci)
                run_chunk(a, cols, ci, this_run, last_run, f, std::index_sequence_for<Access...>{});
        }
    }

    // Splits the matched chunks across the job pool. `f` must only touch the
    // row it is given; rows are disjoint, so the result does not depend on the
    // number of threads.
    template <class F>
    void par_each(JobPool* pool, Tick this_run, Tick last_run, F&& f) {
        refresh();
        World::IterationGuard guard(*world_);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> work;
        for (std::uint32_t ai : matched_) {
            const Archetype& a = world_->archetype(ai);
            for (std::size_t ci = 0; ci < a.chunk_count(); ++ci) work.emplace_back(ai, std::uint32_t(ci));
        }
        auto body = [&](std::size_t i) {
            const Archetype& a = world_->archetype(work[i].first);
            auto cols = columns_of(a);
            run_chunk(a, cols, work[i].second, this_run, last_run, f, std::index_sequence_for<Access...>{});
        };
        if (pool) {
            pool->parallel_for(work.size(), 1, body);
        } else {
            for (std::size_t i = 0; i < work.size(); ++i) body(i);
        }
    }

    // Number of matching rows. Never touches change ticks.
    std::size_t count(Tick last_run = 0) {
        refresh();
        std::size_t n = 0;
        bool filtered = !added_.empty() || !changed_.empty();
        for (std::uint32_t ai : matched_) {
            const Archetype& a = world_->archetype(ai);
            if (!filtered) {
                n += a.size();
                continue;
            }
            for (std::size_t ci = 0; ci < a.chunk_count(); ++ci)
                for (std::uint32_t r = 0; r < a.chunk(ci).count; ++r) n += row_passes(a, ci, r, last_run) ? 1 : 0;
        }
        return n;
    }

private:
    Query& add_filter(std::vector<ComponentId>& v, ComponentId c) {
        v.push_back(c);
        matched_.clear();
        scanned_ = 0;
        return *this;
    }

    bool matches(const Archetype& a) const {
        constexpr std::array<bool, N> optional{Access::optional...};
        for (std::size_t i = 0; i < N; ++i)
            if (!optional[i] && !a.has(ids_[i])) return false;
        for (ComponentId c : with_)
            if (!a.has(c)) return false;
        for (ComponentId c : without_)
            if (a.has(c)) return false;
        return true;
    }

    void refresh() {
        std::size_t total = world_->archetype_count();
        for (std::size_t i = scanned_; i < total; ++i)
            if (matches(world_->archetype(i))) matched_.push_back(std::uint32_t(i));
        scanned_ = total;
    }

    std::array<int, N> columns_of(const Archetype& a) const {
        std::array<int, N> cols{};
        for (std::size_t i = 0; i < N; ++i) cols[i] = a.column_of(ids_[i]);
        return cols;
    }

    bool row_passes(const Archetype& a, std::size_t ci, std::uint32_t r, Tick last_run) const {
        for (ComponentId c : added_)
            if (a.added_ticks(ci, a.column_of(c))[r] <= last_run) return false;
        for (ComponentId c : changed_)
            if (a.changed_ticks(ci, a.column_of(c))[r] <= last_run) return false;
        return true;
    }

    template <class Acc>
    static decltype(auto) arg(std::byte* base, Tick* changed, std::uint32_t r, Tick this_run) {
        using T = typename Acc::type;
        T* p = base ? reinterpret_cast<T*>(base) + r : nullptr;
        if constexpr (Acc::write) {
            if (p) changed[r] = this_run;
        }
        if constexpr (Acc::optional) {
            if constexpr (Acc::write) {
                return p;
            } else {
                return static_cast<const T*>(p);
            }
        } else if constexpr (Acc::write) {
            return static_cast<T&>(*p);
        } else {
            return static_cast<const T&>(*p);
        }
    }

    template <class F, std::size_t... I>
    void run_chunk(const Archetype& a, const std::array<int, N>& cols, std::size_t ci, Tick this_run, Tick last_run,
                   F& f, std::index_sequence<I...>) const {
        std::array<std::byte*, N> base{(cols[I] >= 0 ? a.column_data(ci, cols[I]) : nullptr)...};
        std::array<Tick*, N> changed{(cols[I] >= 0 ? a.changed_ticks(ci, cols[I]) : nullptr)...};
        const Entity* ents = a.entities(ci);
        std::uint32_t n = a.chunk(ci).count;
        bool filtered = !added_.empty() || !changed_.empty();
        for (std::uint32_t r = 0; r < n; ++r) {
            if (filtered && !row_passes(a, ci, r, last_run)) continue;
            f(ents[r], arg<Access>(base[I], changed[I], r, this_run)...);
        }
    }

    World* world_;
    std::array<ComponentId, N> ids_;
    std::vector<ComponentId> with_, without_, added_, changed_;
    std::vector<std::uint32_t> matched_;
    std::size_t scanned_ = 0;
};

}  // namespace wh
