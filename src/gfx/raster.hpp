// A small software rasterizer for headless frames: filled circles, triangles
// and rectangles with 4x4 supersampled coverage, alpha-blended into an
// 8-bit RGB buffer. Integer and plain float arithmetic only.
#pragma once

#include <cstdint>
#include <vector>

namespace gfx {

struct Color {
    std::uint8_t r = 0, g = 0, b = 0;
};

class Image {
public:
    Image(int w, int h, Color bg = {});
    int width() const { return w_; }
    int height() const { return h_; }
    const std::vector<std::uint8_t>& rgb() const { return px_; }
    void clear(Color c);
    void blend(int x, int y, Color c, int coverage16);  // coverage in [0, 16]
    void fill_circle(float cx, float cy, float r, Color c);
    void fill_triangle(float x0, float y0, float x1, float y1, float x2, float y2, Color c);
    void fill_rect(float x0, float y0, float x1, float y1, Color c);

private:
    int w_, h_;
    std::vector<std::uint8_t> px_;
};

}  // namespace gfx
