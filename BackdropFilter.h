#pragma once
// A backdrop's pixels on the CPU (effects.md, Backdrop and glass): the Direct2D window's own filtering of what it has drawn,
// Backdrop.h's matrix on them. No JSON here: the canvas library includes it.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <numbers>

namespace ooidget_ui::backdrop {

// refraction's displacement map (effects.md, Backdrop and glass): straight RGBA bytes, W x H samples, sample (i, j) at the
// point (x0 + (i + 0.5) * step, y0 + (j + 0.5) * step) of the outline's space. Within width of the closed outline xy a point
// is displaced towards the inside by amount * (1 - t)^2 (t: its distance from the outline over width); R and G hold the
// displacement's x and y as Filter Effects 1's feDisplacementMap reads them with scale = 2 * amount: 0.5 + d / scale
inline std::vector<uint8_t> refractionMap(const std::vector<float>& xy, double x0, double y0, double step, int W, int H, double amount, double width)
{
    std::vector<uint8_t> px((size_t)std::max(0, W) * std::max(0, H) * 4);
    const size_t n = xy.size() / 2;
    const double scale = 2 * amount;
    for (int j = 0; j < H; ++j)
        for (int i = 0; i < W; ++i) {
            const double px_ = x0 + (i + .5) * step, py = y0 + (j + .5) * step;
            double best = 1e30, nx = 0, ny = 0;
            bool inside = false;
            for (size_t a = 0, b = n - 1; a < n; b = a++) {
                const double ax = xy[2 * a], ay = xy[2 * a + 1], bx = xy[2 * b], by = xy[2 * b + 1];
                if ((ay > py) != (by > py) && px_ < (bx - ax) * (py - ay) / (by - ay) + ax) inside = !inside;
                const double ex = bx - ax, ey = by - ay, l2 = ex * ex + ey * ey;
                const double u = l2 > 0 ? std::clamp(((px_ - ax) * ex + (py - ay) * ey) / l2, 0.0, 1.0) : 0;
                const double cx = ax + u * ex - px_, cy = ay + u * ey - py, d2 = cx * cx + cy * cy;
                if (d2 < best) {
                    best = d2;
                    nx = cx;
                    ny = cy;
                }
            }
            double dx = 0, dy = 0;
            const double dist = std::sqrt(best);
            if (inside && width > 0 && dist < width && dist > 1e-9) {   // (towards the inside: away from the nearest point of the outline)
                const double t = dist / width, k = amount * (1 - t) * (1 - t) / dist;
                dx = -nx * k;
                dy = -ny * k;
            }
            uint8_t* o = &px[((size_t)j * W + i) * 4];
            const auto q = [&](double d) { return (uint8_t)std::clamp(std::floor((scale > 0 ? .5 + d / scale : .5) * 255 + .5), 0.0, 255.0); };
            o[0] = q(dx);
            o[1] = q(dy);
            o[2] = 0;
            o[3] = 255;
        }
    return px;
}

// feDisplacementMap on premultiplied BGRA pixels: each pixel takes the one at (x + s * (R - 0.5), y + s * (G - 0.5)) of the
// input, s in its pixels; the map W x H on the same pixels; outside the input transparent
inline void displace(std::vector<uint32_t>& px, int w, int h, const std::vector<uint8_t>& map, float s)
{
    const std::vector<uint32_t> in = px;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t* m = &map[((size_t)y * w + x) * 4];
            const int sx = (int)std::floor(x + .5 + s * (m[0] / 255.0 - .5)), sy = (int)std::floor(y + .5 + s * (m[1] / 255.0 - .5));
            px[(size_t)y * w + x] = sx >= 0 && sy >= 0 && sx < w && sy < h ? in[(size_t)sy * w + sx] : 0;
        }
}

// apply's blur: moving boxes over the float RGBA pixels f (w x h), along rows (across) or columns, one line at a time
struct BoxBlur {
    std::vector<float>& f;
    const int w, h;
    std::vector<float> line, out;   // (one line's pixels, and the box over them)

    // one box of left + right + 1, moving along the n pixels of line into out
    void slide(int n, int left, int right)
    {
        float sum[4] = { 0, 0, 0, 0 };
        const float span = (float)(left + right + 1);
        for (int i = -left; i <= right; ++i)
            if (i >= 0 && i < n)
                for (int k = 0; k < 4; ++k) sum[k] += line[(size_t)i * 4 + k];
        for (int i = 0; i < n; ++i) {
            for (int k = 0; k < 4; ++k) out[(size_t)i * 4 + k] = sum[k] / span;
            const int add = i + right + 1, drop = i - left;
            for (int k = 0; k < 4; ++k) {
                if (add < n) sum[k] += line[(size_t)add * 4 + k];
                if (drop >= 0) sum[k] -= line[(size_t)drop * 4 + k];
            }
        }
    }
    // one box over every line: each copied out of f, slid, and copied back
    void pass(bool across, int left, int right)
    {
        const int n = across ? w : h, lines = across ? h : w;
        line.resize((size_t)n * 4);
        out.resize((size_t)n * 4);
        for (int l = 0; l < lines; ++l) {
            const auto at = [&](int i) { return across ? ((size_t)l * w + i) * 4 : ((size_t)i * w + l) * 4; };
            for (int i = 0; i < n; ++i)
                for (int k = 0; k < 4; ++k) line[(size_t)i * 4 + k] = f[at(i) + k];
            slide(n, left, right);
            for (int i = 0; i < n; ++i)
                for (int k = 0; k < 4; ++k) f[at(i) + k] = out[(size_t)i * 4 + k];
        }
    }
    // the three boxes of size d along each axis, rows first
    void blur(int d)
    {
        for (const bool across : { true, false }) {
            if (d % 2) {
                pass(across, d / 2, d / 2);
                pass(across, d / 2, d / 2);
                pass(across, d / 2, d / 2);
            } else {
                pass(across, d / 2, d / 2 - 1);
                pass(across, d / 2 - 1, d / 2);
                pass(across, d / 2, d / 2);
            }   // (an even size: off by half, then back, then centred)
        }
    }
};

// the window's own: premultiplied BGRA pixels (w x h) blurred by sigma device pixels (three box blurs per axis, the sizes
// Filter Effects 1 gives, as the page's engine blurs; transparent past the edges) and put through the matrix
inline void apply(std::vector<uint32_t>& px, int w, int h, float sigma, const std::array<float, 20>& m)
{
    if (w <= 0 || h <= 0) return;
    std::vector<float> f((size_t)w * h * 4);
    for (size_t i = 0; i < (size_t)w * h; ++i)
        for (int k = 0; k < 4; ++k) f[i * 4 + k] = (float)((px[i] >> (8 * k)) & 255);
    if (sigma >= .25f) {
        const int d = std::max(1, (int)std::floor(sigma * 3 * std::sqrt(2 * std::numbers::pi_v<float>) / 4 + .5f));
        BoxBlur{ f, w, h, {}, {} }.blur(d);
    }
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        const float a = f[i * 4 + 3] / 255;
        float c[3];
        for (int k = 0; k < 3; ++k) c[k] = a > 0 ? f[i * 4 + 2 - k] / 255 / a : 0;   // (straight RGB from premultiplied BGRA)
        float o[4];
        for (int r = 0; r < 4; ++r) o[r] = std::clamp(m[r * 5] * c[0] + m[r * 5 + 1] * c[1] + m[r * 5 + 2] * c[2] + m[r * 5 + 3] * a + m[r * 5 + 4], 0.f, 1.f);
        const auto q = [](float v) { return (uint32_t)std::lround(v * 255); };
        px[i] = q(o[3]) << 24 | q(o[0] * o[3]) << 16 | q(o[1] * o[3]) << 8 | q(o[2] * o[3]);
    }
}

}
