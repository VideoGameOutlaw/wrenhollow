// Basic identifiers shared by the whole engine.
#pragma once

#include <cstddef>
#include <cstdint>
#include <concepts>
#include <type_traits>

namespace wh {

using ComponentId = std::uint16_t;
using Tick = std::uint32_t;

inline constexpr std::uint32_t kInvalidIndex = 0xffffffffu;
// A slot whose generation reaches this value is retired for good instead of
// wrapping to 0 (which would let a very old handle alias a new entity). The
// value is also reserved for command-buffer placeholder handles.
inline constexpr std::uint32_t kRetiredGen = 0xffffffffu;

// A generational handle. The index names a slot; the generation says which
// occupant of that slot this handle refers to. Despawning bumps the slot's
// generation, so old handles stop resolving.
struct Entity {
    std::uint32_t index = kInvalidIndex;
    std::uint32_t gen = 0;

    constexpr std::uint64_t bits() const { return (std::uint64_t(gen) << 32) | index; }
    static constexpr Entity from_bits(std::uint64_t b) {
        return Entity{std::uint32_t(b & 0xffffffffu), std::uint32_t(b >> 32)};
    }
    constexpr bool valid() const { return index != kInvalidIndex; }
    friend constexpr bool operator==(Entity a, Entity b) { return a.index == b.index && a.gen == b.gen; }
    friend constexpr bool operator!=(Entity a, Entity b) { return !(a == b); }
    friend constexpr bool operator<(Entity a, Entity b) { return a.bits() < b.bits(); }
};

// A unique address per type, stable for the life of the process. Used as a key
// for component and resource registration and for scheduler access sets.
template <class T>
inline const void* type_tag() {
    static const char tag = 0;
    return &tag;
}

// ---- padding detection --------------------------------------------------
// Saves and world hashes copy component bytes verbatim, so a padding byte
// (whose value is unspecified) would make two equal worlds hash differently.
// std::has_unique_object_representations rejects every float, so instead we
// count an aggregate's members by brace-initialising it with one braced
// "anything" per member, bind the members with structured bindings, and check
// that their sizes add up to sizeof(T), recursing into nested aggregates and
// arrays of aggregates.
namespace detail {

struct AnyField {
    template <class U>
    constexpr operator U() const noexcept;  // never defined: unevaluated use only
};

template <class T, class... Fields>
constexpr std::size_t count_fields() {
    if constexpr (requires { T{{Fields{}}..., {AnyField{}}}; }) {
        return count_fields<T, Fields..., AnyField>();
    } else {
        return sizeof...(Fields);
    }
}

template <class T>
constexpr bool padding_free();

template <class... Ms>
struct Members {
    static constexpr bool padding_free(std::size_t total) {
        return (detail::padding_free<Ms>() && ...) && (sizeof(Ms) + ... + std::size_t(0)) == total;
    }
};

// Only named inside member_types(), which is never called: its deduced return
// type names the member types. Defined so types with internal linkage work.
template <class T>
T& unevaluated_ref() noexcept {
    alignas(T) static unsigned char storage[sizeof(T)];
    return *reinterpret_cast<T*>(storage);
}

#define WH_DETAIL_BIND(N, ...)                                                    \
    else if constexpr (n == N) {                                                  \
        auto& [__VA_ARGS__] = unevaluated_ref<T>();                               \
        return [](auto&... m) { return Members<std::remove_cvref_t<decltype(m)>...>{}; }(__VA_ARGS__); \
    }

template <class T>
auto member_types() {
    constexpr std::size_t n = count_fields<T>();
    if constexpr (n == 0) {
        return Members<>{};
    }
    WH_DETAIL_BIND(1, a)
    WH_DETAIL_BIND(2, a, b)
    WH_DETAIL_BIND(3, a, b, c)
    WH_DETAIL_BIND(4, a, b, c, d)
    WH_DETAIL_BIND(5, a, b, c, d, e)
    WH_DETAIL_BIND(6, a, b, c, d, e, f)
    WH_DETAIL_BIND(7, a, b, c, d, e, f, g)
    WH_DETAIL_BIND(8, a, b, c, d, e, f, g, h)
    WH_DETAIL_BIND(9, a, b, c, d, e, f, g, h, i)
    WH_DETAIL_BIND(10, a, b, c, d, e, f, g, h, i, j)
    WH_DETAIL_BIND(11, a, b, c, d, e, f, g, h, i, j, k)
    WH_DETAIL_BIND(12, a, b, c, d, e, f, g, h, i, j, k, l)
    else {
        static_assert(n <= 12, "padding check supports at most 12 members; group fields into nested structs");
        return Members<>{};
    }
}
#undef WH_DETAIL_BIND

template <class T>
constexpr bool padding_free() {
    if constexpr (std::is_array_v<T>) {
        return padding_free<std::remove_all_extents_t<T>>();
    } else if constexpr (std::is_scalar_v<T>) {
        return !std::is_same_v<std::remove_cv_t<T>, long double>;  // x87 long double has 6 padding bytes
    } else if constexpr (std::is_aggregate_v<T> && !std::is_union_v<T>) {
        if constexpr (std::is_empty_v<T>) {
            return false;  // one byte of nothing
        } else {
            return decltype(member_types<T>())::padding_free(sizeof(T));
        }
    } else {
        return std::has_unique_object_representations_v<T>;
    }
}

}  // namespace detail

// True when every byte of T belongs to a member (no padding anywhere).
template <class T>
inline constexpr bool padding_free_v = detail::padding_free<T>();

// Components are plain data: trivially copyable, with a stable schema name.
template <class T>
concept Component = std::is_trivially_copyable_v<T> && requires {
    { T::kName } -> std::convertible_to<const char*>;
};

// Checked where a component type is registered or stored.
template <class T>
constexpr void assert_padding_free() {
    static_assert(padding_free_v<T>,
                  "component or saved resource has padding bytes: they would leak unspecified values into "
                  "saves and world hashes; add explicit fields (e.g. std::uint32_t reserved = 0)");
}

}  // namespace wh

#define WH_COMPONENT(Name) static constexpr const char* kName = #Name
