// A self-contained PNG encoder: 8-bit RGB, filter type 1 (Sub) on every row,
// and a DEFLATE stream with LZ77 matching and the fixed Huffman code.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gfx {

std::uint32_t crc32(const std::uint8_t* p, std::size_t n, std::uint32_t crc = 0);
std::uint32_t adler32(const std::uint8_t* p, std::size_t n);
// zlib stream (RFC 1950) around a fixed-Huffman DEFLATE block (RFC 1951).
std::vector<std::uint8_t> zlib_compress(const std::vector<std::uint8_t>& in);
std::vector<std::uint8_t> encode_png(int width, int height, const std::vector<std::uint8_t>& rgb);
bool write_png(const std::string& path, int width, int height, const std::vector<std::uint8_t>& rgb);

}  // namespace gfx
