#include "raster.hpp"

#include <algorithm>
#include <cmath>

namespace gfx {

Image::Image(int w, int h, Color bg) : w_(w), h_(h), px_(std::size_t(w) * std::size_t(h) * 3) { clear(bg); }

void Image::clear(Color c) {
    for (std::size_t i = 0; i < px_.size(); i += 3) {
        px_[i] = c.r;
        px_[i + 1] = c.g;
        px_[i + 2] = c.b;
    }
}

void Image::blend(int x, int y, Color c, int cov) {
    if (x < 0 || y < 0 || x >= w_ || y >= h_ || cov <= 0) return;
    cov = std::min(cov, 16);
    std::uint8_t* p = &px_[(std::size_t(y) * std::size_t(w_) + std::size_t(x)) * 3];
    p[0] = std::uint8_t((p[0] * (16 - cov) + c.r * cov) / 16);
    p[1] = std::uint8_t((p[1] * (16 - cov) + c.g * cov) / 16);
    p[2] = std::uint8_t((p[2] * (16 - cov) + c.b * cov) / 16);
}

namespace {
// Calls inside(sx, sy) at the 16 sample points of each pixel in the box.
template <class F>
void cover(Image& img, float x0, float y0, float x1, float y1, Color c, F inside) {
    int ix0 = std::max(0, int(std::floor(x0))), iy0 = std::max(0, int(std::floor(y0)));
    int ix1 = std::min(img.width() - 1, int(std::floor(x1))), iy1 = std::min(img.height() - 1, int(std::floor(y1)));
    for (int y = iy0; y <= iy1; ++y)
        for (int x = ix0; x <= ix1; ++x) {
            int n = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx)
                    n += inside(float(x) + (float(sx) + 0.5f) * 0.25f, float(y) + (float(sy) + 0.5f) * 0.25f) ? 1 : 0;
            img.blend(x, y, c, n);
        }
}
}  // namespace

void Image::fill_circle(float cx, float cy, float r, Color c) {
    float r2 = r * r;
    cover(*this, cx - r, cy - r, cx + r, cy + r, c, [&](float x, float y) {
        float dx = x - cx, dy = y - cy;
        return dx * dx + dy * dy <= r2;
    });
}

void Image::fill_triangle(float x0, float y0, float x1, float y1, float x2, float y2, Color c) {
    float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area == 0) return;
    float sgn = area > 0 ? 1.0f : -1.0f;
    auto edge = [](float ax, float ay, float bx, float by, float px, float py) {
        return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
    };
    cover(*this, std::min({x0, x1, x2}), std::min({y0, y1, y2}), std::max({x0, x1, x2}), std::max({y0, y1, y2}), c,
          [&](float x, float y) {
              return sgn * edge(x0, y0, x1, y1, x, y) >= 0 && sgn * edge(x1, y1, x2, y2, x, y) >= 0 &&
                     sgn * edge(x2, y2, x0, y0, x, y) >= 0;
          });
}

void Image::fill_rect(float x0, float y0, float x1, float y1, Color c) {
    cover(*this, x0, y0, x1, y1, c, [&](float x, float y) { return x >= x0 && x <= x1 && y >= y0 && y <= y1; });
}

}  // namespace gfx
