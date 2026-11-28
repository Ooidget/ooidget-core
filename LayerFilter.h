#pragma once
// Filters on a layer and grain (effects.md, Filters on the layer; Grain): the adjust effect's colour matrix - CSS's filter
// functions as Filter Effects 1 defines them, composed - and Filter Effects 1's feTurbulence (fractal noise), its reference
// algorithm, for a canvas that has no such primitive of its own. No JSON here: the canvas library includes it.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <numbers>

namespace ooidget_ui::layerfilter {

using Matrix = std::array<float, 20>;   // (4 x 5, row-major, on straight sRGB-encoded RGBA 0..1)

inline Matrix identity()
{
    Matrix m{};
    m[0] = m[6] = m[12] = m[18] = 1;
    return m;
}
// b after a: the matrix that applies a, then b
inline Matrix then(const Matrix& a, const Matrix& b)
{
    Matrix o{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += b[r * 5 + k] * a[k * 5 + c];
            o[r * 5 + c] = s;
        }
        float t = b[r * 5 + 4];
        for (int k = 0; k < 4; ++k) t += b[r * 5 + k] * a[k * 5 + 4];
        o[r * 5 + 4] = t;
    }
    return o;
}
// a linear transfer on R, G and B: v * slope + intercept
inline Matrix linear(float slope, float intercept)
{
    Matrix m = identity();
    for (int r = 0; r < 3; ++r) {
        m[r * 6] = slope;
        m[r * 5 + 4] = intercept;
    }
    return m;
}
inline Matrix saturate(float v)
{
    Matrix m = identity();
    const float s[9] = { .213f + .787f * v, .715f - .715f * v, .072f - .072f * v, .213f - .213f * v, .715f + .285f * v, .072f - .072f * v, .213f - .213f * v, .715f - .715f * v, .072f + .928f * v };
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) m[r * 5 + c] = s[r * 3 + c];
    return m;
}
inline Matrix hueRotate(float degrees)
{
    const float a = degrees * std::numbers::pi_v<float> / 180, c = std::cos(a), s = std::sin(a);
    const float h[9] = { .213f + c * .787f - s * .213f, .715f - c * .715f - s * .715f, .072f - c * .072f + s * .928f, .213f - c * .213f + s * .143f, .715f + c * .285f + s * .140f,
                         .072f - c * .072f - s * .283f, .213f - c * .213f - s * .787f, .715f - c * .715f + s * .715f, .072f + c * .928f + s * .072f };
    Matrix m = identity();
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) m[r * 5 + k] = h[r * 3 + k];
    return m;
}
inline Matrix grayscale(float amount)
{
    const float a = 1 - std::clamp(amount, 0.f, 1.f);
    const float g[9] = { .2126f + .7874f * a, .7152f - .7152f * a, .0722f - .0722f * a, .2126f - .2126f * a, .7152f + .2848f * a,
                         .0722f - .0722f * a, .2126f - .2126f * a, .7152f - .7152f * a, .0722f + .9278f * a };
    Matrix m = identity();
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) m[r * 5 + k] = g[r * 3 + k];
    return m;
}
// the adjust effect: brightness, contrast, saturate, hue-rotate, invert, grayscale - in that order
inline Matrix adjust(float brightness, float contrast, float sat, float hue, float invert, float gray)
{
    const float iv = std::clamp(invert, 0.f, 1.f);
    Matrix m = linear(brightness, 0);
    m = then(m, linear(contrast, .5f - .5f * contrast));
    m = then(m, saturate(sat));
    m = then(m, hueRotate(hue));
    m = then(m, linear(1 - 2 * iv, iv));
    return then(m, grayscale(gray));
}

// Filter Effects 1's feTurbulence: its reference code, the lattice made from a seed, fractal noise (or turbulence) summed
// over octaves at a point of the filter's space; per channel (0 R .. 3 A), -1..1 for fractal noise
class Turbulence {
public:
    explicit Turbulence(long seed)
    {
        constexpr int B = 0x100;
        seed = setupSeed(seed);
        int i = 0, j = 0, k = 0;
        for (k = 0; k < 4; ++k)
            for (i = 0; i < B; ++i) {
                lattice_[i] = i;
                for (j = 0; j < 2; ++j) grad_[k][i][j] = (double)(((seed = random(seed)) % (B + B)) - B) / B;
                const double s = std::sqrt(grad_[k][i][0] * grad_[k][i][0] + grad_[k][i][1] * grad_[k][i][1]);
                grad_[k][i][0] /= s;
                grad_[k][i][1] /= s;
            }
        while (--i) {
            k = lattice_[i];
            lattice_[i] = lattice_[j = (seed = random(seed)) % B];
            lattice_[j] = k;
        }
        for (i = 0; i < B + 2; ++i) {
            lattice_[B + i] = lattice_[i];
            for (k = 0; k < 4; ++k)
                for (j = 0; j < 2; ++j) grad_[k][B + i][j] = grad_[k][i][j];
        }
    }
    double operator()(int channel, double x, double y, double freqX, double freqY, int octaves, bool fractal) const
    {
        double sum = 0, vx = x * freqX, vy = y * freqY, ratio = 1;
        for (int o = 0; o < octaves; ++o) {
            const double n = noise2(channel, vx, vy);
            sum += (fractal ? n : std::abs(n)) / ratio;
            vx *= 2;
            vy *= 2;
            ratio *= 2;
        }
        return sum;
    }

private:
    static long setupSeed(long s)
    {
        constexpr long M = 2147483647;
        if (s <= 0) s = -(s % (M - 1)) + 1;
        if (s > M - 1) s = M - 1;
        return s;
    }
    static long random(long s)
    {
        constexpr long M = 2147483647, A = 16807, Q = 127773, R = 2836;
        long r = A * (s % Q) - R * (s / Q);
        if (r <= 0) r += M;
        return r;
    }
    double noise2(int ch, double x, double y) const
    {
        constexpr int BM = 0xff, N = 0x1000;
        double t = x + N;
        int bx0 = ((int)t) & BM, bx1 = (bx0 + 1) & BM;
        const double rx0 = t - (int)t, rx1 = rx0 - 1;
        t = y + N;
        int by0 = ((int)t) & BM, by1 = (by0 + 1) & BM;
        const double ry0 = t - (int)t, ry1 = ry0 - 1;
        const int i = lattice_[bx0], j = lattice_[bx1];
        const int b00 = lattice_[i + by0], b10 = lattice_[j + by0], b01 = lattice_[i + by1], b11 = lattice_[j + by1];
        const auto s = [](double v) { return v * v * (3. - 2. * v); };
        const auto lerp = [](double w, double a, double b) { return a + w * (b - a); };
        const double sx = s(rx0), sy = s(ry0);
        const double* q = grad_[ch][b00];
        double u = rx0 * q[0] + ry0 * q[1];
        q = grad_[ch][b10];
        double v = rx1 * q[0] + ry0 * q[1];
        const double a = lerp(sx, u, v);
        q = grad_[ch][b01];
        u = rx0 * q[0] + ry1 * q[1];
        q = grad_[ch][b11];
        v = rx1 * q[0] + ry1 * q[1];
        const double b = lerp(sx, u, v);
        return lerp(sy, a, b);
    }
    int lattice_[0x100 + 0x100 + 2] = {};
    double grad_[4][0x100 + 0x100 + 2][2] = {};
};

// grain's pixels (effects.md, Grain): premultiplied BGRA, w x h device pixels whose centres are, in the layer's units,
// (ux + (i + 0.5) / k, uy + (j + 0.5) / k); fractal noise of 2 octaves at 1 / (2 size), its channels as colour (mono: red
// as grey), at amount
inline std::vector<uint32_t> grain(double ux, double uy, double k, int w, int h, double size, long seed, bool mono, double amount)
{
    const Turbulence t(seed);
    const double f = 1 / (2 * std::max(1e-3, size));
    std::vector<uint32_t> px((size_t)std::max(0, w) * std::max(0, h));
    const double a = std::clamp(amount, 0.0, 1.0);
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const double x = ux + (i + .5) / k, y = uy + (j + .5) / k;
            const auto ch = [&](int c) { return std::clamp((t(c, x, y, f, f, 2, true) * 255 + 255) / 2 / 255, 0.0, 1.0); };
            const double r = ch(0), g = mono ? r : ch(1), b = mono ? r : ch(2);
            const auto q = [&](double v) { return (uint32_t)std::lround(v * a * 255); };
            px[(size_t)j * w + i] = (uint32_t)std::lround(a * 255) << 24 | q(r) << 16 | q(g) << 8 | q(b);
        }
    return px;
}

}
