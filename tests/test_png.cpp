// PNG writer tests, including a small inflate for fixed-Huffman blocks that
// decodes our zlib stream back to the original bytes.
#include <cstring>
#include <string>

#include "check.hpp"
#include "gfx/png.hpp"
#include "gfx/raster.hpp"
#include "wh/rng.hpp"

namespace {

struct BitReader {
    const std::vector<std::uint8_t>& d;
    std::size_t pos = 2;  // skip the zlib header
    int bit = 0;
    int get() {
        int b = (d.at(pos) >> bit) & 1;
        if (++bit == 8) {
            bit = 0;
            ++pos;
        }
        return b;
    }
    int bits(int n) {
        int v = 0;
        for (int i = 0; i < n; ++i) v |= get() << i;
        return v;
    }
};

// Decodes one fixed-Huffman literal/length symbol.
int fixed_symbol(BitReader& br) {
    int code = 0;
    for (int len = 1; len <= 9; ++len) {
        code = (code << 1) | br.get();
        if (len == 7 && code <= 0x17) return 256 + code;
        if (len == 8 && code >= 0x30 && code <= 0xbf) return code - 0x30;
        if (len == 8 && code >= 0xc0 && code <= 0xc7) return 280 + code - 0xc0;
        if (len == 9 && code >= 0x190) return 144 + code - 0x190;
    }
    return -1;
}

std::vector<std::uint8_t> inflate_fixed(const std::vector<std::uint8_t>& z, bool& ok) {
    static const int lb[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int le[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int db[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int de[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    std::vector<std::uint8_t> out;
    BitReader br{z};
    ok = br.bits(1) == 1 && br.bits(2) == 1;
    while (ok) {
        int sym = fixed_symbol(br);
        if (sym < 0) ok = false;
        else if (sym < 256) out.push_back(std::uint8_t(sym));
        else if (sym == 256) break;
        else {
            int len = lb[sym - 257] + br.bits(le[sym - 257]);
            int dc = 0;
            for (int i = 0; i < 5; ++i) dc = (dc << 1) | br.get();
            int dist = db[dc] + br.bits(de[dc]);
            if (dist > int(out.size())) {
                ok = false;
                break;
            }
            for (int i = 0; i < len; ++i) out.push_back(out[out.size() - std::size_t(dist)]);
        }
    }
    return out;
}

}  // namespace

int main() {
    const char* digits = "123456789";
    CHECK_EQ(gfx::crc32(reinterpret_cast<const std::uint8_t*>(digits), 9), 0xCBF43926u);
    const char* wiki = "Wikipedia";
    CHECK_EQ(gfx::adler32(reinterpret_cast<const std::uint8_t*>(wiki), 9), 0x11E60398u);

    // Round trips: random bytes, long runs, and text.
    wh::Rng rng(1);
    std::vector<std::vector<std::uint8_t>> inputs(4);
    for (int i = 0; i < 5000; ++i) inputs[0].push_back(std::uint8_t(rng.next_u32()));
    inputs[1].assign(70000, 7);
    std::string text;
    for (int i = 0; i < 300; ++i) text += "the archetype table holds chunks of columns " + std::to_string(i % 17);
    inputs[2].assign(text.begin(), text.end());
    for (auto& in : inputs) {
        auto z = gfx::zlib_compress(in);
        bool ok = false;
        auto back = inflate_fixed(z, ok);
        CHECK(ok);
        CHECK(back == in);
        std::uint32_t ad = gfx::adler32(in.data(), in.size());
        std::uint32_t stored = (std::uint32_t(z[z.size() - 4]) << 24) | (std::uint32_t(z[z.size() - 3]) << 16) |
                               (std::uint32_t(z[z.size() - 2]) << 8) | z[z.size() - 1];
        CHECK_EQ(stored, ad);
    }
    CHECK(gfx::zlib_compress(inputs[1]).size() < 2000);  // runs compress

    // A rendered image survives encode + decode, and its chunks are well formed.
    gfx::Image img(64, 48, {10, 20, 30});
    img.fill_circle(32, 24, 10, {250, 200, 100});
    img.fill_triangle(2, 2, 20, 4, 6, 30, {0, 255, 0});
    auto png = gfx::encode_png(img.width(), img.height(), img.rgb());
    CHECK(std::memcmp(png.data(), "\x89PNG\r\n\x1a\n", 8) == 0);
    std::size_t p = 8;
    std::vector<std::uint8_t> idat;
    bool crc_ok = true;
    int chunks = 0;
    while (p + 12 <= png.size()) {
        std::uint32_t len = (std::uint32_t(png[p]) << 24) | (std::uint32_t(png[p + 1]) << 16) | (std::uint32_t(png[p + 2]) << 8) | png[p + 3];
        std::string type(reinterpret_cast<const char*>(&png[p + 4]), 4);
        std::uint32_t crc = gfx::crc32(&png[p + 4], len + 4);
        std::size_t c = p + 8 + len;
        std::uint32_t stored = (std::uint32_t(png[c]) << 24) | (std::uint32_t(png[c + 1]) << 16) | (std::uint32_t(png[c + 2]) << 8) | png[c + 3];
        crc_ok = crc_ok && crc == stored;
        if (type == "IDAT") idat.assign(png.begin() + long(p + 8), png.begin() + long(p + 8 + len));
        p = c + 4;
        ++chunks;
    }
    CHECK(crc_ok);
    CHECK_EQ(chunks, 3);
    bool ok = false;
    auto raw = inflate_fixed(idat, ok);
    CHECK(ok);
    CHECK_EQ(raw.size(), std::size_t((64 * 3 + 1) * 48));
    // Undo the Sub filter and compare with the image.
    bool same = true;
    for (int y = 0; y < 48; ++y) {
        const std::uint8_t* row = &raw[std::size_t(y) * (64 * 3 + 1)];
        same = same && row[0] == 1;
        std::vector<std::uint8_t> rec(64 * 3);
        for (int x = 0; x < 64 * 3; ++x) rec[std::size_t(x)] = std::uint8_t(row[x + 1] + (x >= 3 ? rec[std::size_t(x - 3)] : 0));
        same = same && std::memcmp(rec.data(), &img.rgb()[std::size_t(y) * 64 * 3], 64 * 3) == 0;
    }
    CHECK(same);
    // The circle centre has the circle colour; a corner keeps the background.
    const auto& px = img.rgb();
    CHECK(px[(24 * 64 + 32) * 3] == 250);
    CHECK(px[(47 * 64 + 63) * 3] == 10);
    return check_report("png");
}
