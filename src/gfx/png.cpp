#include "png.hpp"

#include <array>
#include <cstdio>

namespace gfx {

std::uint32_t crc32(const std::uint8_t* p, std::size_t n, std::uint32_t crc) {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (std::size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

std::uint32_t adler32(const std::uint8_t* p, std::size_t n) {
    std::uint32_t a = 1, b = 0;
    for (std::size_t i = 0; i < n; ++i) {
        a = (a + p[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

namespace {

class BitWriter {
public:
    std::vector<std::uint8_t>& out;
    explicit BitWriter(std::vector<std::uint8_t>& o) : out(o) {}
    void bits(std::uint32_t v, int n) {  // LSB first
        for (int i = 0; i < n; ++i) put((v >> i) & 1);
    }
    void huff(std::uint32_t code, int n) {  // Huffman codes go MSB first
        for (int i = n - 1; i >= 0; --i) put((code >> i) & 1);
    }
    void flush() {
        if (nbits_) out.push_back(cur_);
        cur_ = 0;
        nbits_ = 0;
    }

private:
    void put(std::uint32_t b) {
        cur_ |= std::uint8_t(b << nbits_);
        if (++nbits_ == 8) flush();
    }
    std::uint8_t cur_ = 0;
    int nbits_ = 0;
};

void literal(BitWriter& bw, int sym) {
    if (sym < 144) bw.huff(0x30 + std::uint32_t(sym), 8);
    else if (sym < 256) bw.huff(0x190 + std::uint32_t(sym - 144), 9);
    else if (sym < 280) bw.huff(std::uint32_t(sym - 256), 7);
    else bw.huff(0xc0 + std::uint32_t(sym - 280), 8);
}

constexpr int kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr int kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void match(BitWriter& bw, int len, int dist) {
    int li = 28;
    while (kLenBase[li] > len) --li;
    literal(bw, 257 + li);
    bw.bits(std::uint32_t(len - kLenBase[li]), kLenExtra[li]);
    int di = 29;
    while (kDistBase[di] > dist) --di;
    bw.huff(std::uint32_t(di), 5);
    bw.bits(std::uint32_t(dist - kDistBase[di]), kDistExtra[di]);
}

}  // namespace

std::vector<std::uint8_t> zlib_compress(const std::vector<std::uint8_t>& in) {
    std::vector<std::uint8_t> out{0x78, 0x01};
    BitWriter bw(out);
    bw.bits(1, 1);  // final block
    bw.bits(1, 2);  // fixed Huffman
    constexpr int kWindow = 32768, kHashBits = 15, kChain = 32;
    std::vector<int> head(1 << kHashBits, -1), prev(in.size(), -1);
    auto hash = [&](std::size_t i) {
        std::uint32_t v = std::uint32_t(in[i]) | (std::uint32_t(in[i + 1]) << 8) | (std::uint32_t(in[i + 2]) << 16);
        return (v * 2654435761u) >> (32 - kHashBits);
    };
    std::size_t i = 0, n = in.size();
    while (i < n) {
        int best_len = 0, best_dist = 0;
        if (i + 2 < n) {
            std::uint32_t h = hash(i);
            int cand = head[h];
            for (int steps = 0; cand >= 0 && steps < kChain && int(i) - cand <= kWindow; ++steps, cand = prev[std::size_t(cand)]) {
                int len = 0;
                std::size_t c = std::size_t(cand);
                while (len < 258 && i + std::size_t(len) < n && in[c + std::size_t(len)] == in[i + std::size_t(len)]) ++len;
                if (len > best_len) {
                    best_len = len;
                    best_dist = int(i - c);
                }
            }
        }
        std::size_t advance = 1;
        if (best_len >= 3) {
            match(bw, best_len, best_dist);
            advance = std::size_t(best_len);
        } else {
            literal(bw, in[i]);
        }
        for (std::size_t k = 0; k < advance; ++k, ++i) {
            if (i + 2 < n) {
                std::uint32_t h = hash(i);
                prev[i] = head[h];
                head[h] = int(i);
            }
        }
    }
    literal(bw, 256);
    bw.flush();
    std::uint32_t ad = adler32(in.data(), in.size());
    for (int s = 24; s >= 0; s -= 8) out.push_back(std::uint8_t(ad >> s));
    return out;
}

namespace {
void be32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    for (int s = 24; s >= 0; s -= 8) v.push_back(std::uint8_t(x >> s));
}
void chunk(std::vector<std::uint8_t>& png, const char* type, const std::vector<std::uint8_t>& data) {
    be32(png, std::uint32_t(data.size()));
    std::size_t start = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    be32(png, crc32(png.data() + start, png.size() - start));
}
}  // namespace

std::vector<std::uint8_t> encode_png(int width, int height, const std::vector<std::uint8_t>& rgb) {
    std::vector<std::uint8_t> raw;
    std::size_t stride = std::size_t(width) * 3;
    raw.reserve((stride + 1) * std::size_t(height));
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* row = rgb.data() + stride * std::size_t(y);
        raw.push_back(1);  // Sub filter
        for (std::size_t x = 0; x < stride; ++x) raw.push_back(std::uint8_t(row[x] - (x >= 3 ? row[x - 3] : 0)));
    }
    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    std::vector<std::uint8_t> ihdr;
    be32(ihdr, std::uint32_t(width));
    be32(ihdr, std::uint32_t(height));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", zlib_compress(raw));
    chunk(png, "IEND", {});
    return png;
}

bool write_png(const std::string& path, int width, int height, const std::vector<std::uint8_t>& rgb) {
    auto png = encode_png(width, height, rgb);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
    return std::fclose(f) == 0 && ok;
}

}  // namespace gfx
