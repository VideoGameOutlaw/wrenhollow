// Deterministic random numbers: SplitMix64 seeding and PCG32 output. Floats
// are built from integer bits, so every platform produces the same values.
#pragma once

#include <cstdint>

namespace wh {

inline std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

class Rng {
public:
    Rng() : Rng(0) {}
    explicit Rng(std::uint64_t seed, std::uint64_t stream = 0) {
        state_ = 0;
        inc_ = (splitmix64(stream ^ 0x5851f42d4c957f2dull) << 1) | 1u;
        next_u32();
        state_ += splitmix64(seed);
        next_u32();
    }
    std::uint32_t next_u32() {
        std::uint64_t old = state_;
        state_ = old * 6364136223846793005ull + inc_;
        auto xorshifted = std::uint32_t(((old >> 18) ^ old) >> 27);
        auto rot = std::uint32_t(old >> 59);
        return (xorshifted >> rot) | (xorshifted << ((32 - rot) & 31));
    }
    // Uniform in [0, 1) with 24 bits of precision.
    float uniform() { return float(next_u32() >> 8) * (1.0f / 16777216.0f); }
    float range(float lo, float hi) {
        float u = uniform();
        return lo + (hi - lo) * u;
    }
    // Uniform integer in [0, n).
    std::uint32_t below(std::uint32_t n) { return std::uint32_t((std::uint64_t(next_u32()) * n) >> 32); }

private:
    std::uint64_t state_, inc_;
};

}  // namespace wh
