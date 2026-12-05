// Little-endian byte writer and reader used by save files and snapshots.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace wh {

class ByteWriter {
public:
    std::vector<std::uint8_t> data;

    void u8(std::uint8_t v) { data.push_back(v); }
    void u16(std::uint16_t v) { for (int i = 0; i < 2; ++i) data.push_back(std::uint8_t(v >> (8 * i))); }
    void u32(std::uint32_t v) { for (int i = 0; i < 4; ++i) data.push_back(std::uint8_t(v >> (8 * i))); }
    void u64(std::uint64_t v) { for (int i = 0; i < 8; ++i) data.push_back(std::uint8_t(v >> (8 * i))); }
    void bytes(const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        data.insert(data.end(), b, b + n);
    }
    void str(const std::string& s) {
        u32(std::uint32_t(s.size()));
        bytes(s.data(), s.size());
    }
};

class ByteReader {
public:
    ByteReader(const std::uint8_t* p, std::size_t n) : p_(p), n_(n) {}
    explicit ByteReader(const std::vector<std::uint8_t>& v) : p_(v.data()), n_(v.size()) {}

    std::uint8_t u8() { need(1); return p_[pos_++]; }
    std::uint16_t u16() { return std::uint16_t(le(2)); }
    std::uint32_t u32() { return std::uint32_t(le(4)); }
    std::uint64_t u64() { return le(8); }
    void bytes(void* out, std::size_t n) {
        need(n);
        if (n == 0) return;  // out may be null for an empty destination; memcpy forbids null even for 0 bytes
        std::memcpy(out, p_ + pos_, n);
        pos_ += n;
    }
    std::string str() {
        std::uint32_t n = u32();
        need(n);
        std::string s(reinterpret_cast<const char*>(p_ + pos_), n);
        pos_ += n;
        return s;
    }
    bool done() const { return pos_ == n_; }
    std::size_t remaining() const { return n_ - pos_; }
    // Reads a u32 element count and checks that `n` elements of at least
    // `min_bytes` each still fit in the input, so a corrupt count can never
    // trigger a huge allocation.
    std::uint32_t count(std::size_t min_bytes) {
        std::uint32_t n = u32();
        if (min_bytes != 0 && n > remaining() / min_bytes) throw std::runtime_error("element count exceeds data");
        return n;
    }
    // Points at the next `n` bytes and skips them.
    const std::uint8_t* view(std::size_t n) {
        need(n);
        const std::uint8_t* p = p_ + pos_;
        pos_ += n;
        return p;
    }

private:
    std::uint64_t le(int k) {
        need(std::size_t(k));
        std::uint64_t v = 0;
        for (int i = 0; i < k; ++i) v |= std::uint64_t(p_[pos_ + std::size_t(i)]) << (8 * i);
        pos_ += std::size_t(k);
        return v;
    }
    void need(std::size_t k) const {
        if (n_ - pos_ < k) throw std::runtime_error("unexpected end of data");
    }
    const std::uint8_t* p_;
    std::size_t n_;
    std::size_t pos_ = 0;
};

}  // namespace wh
