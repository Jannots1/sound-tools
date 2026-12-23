#pragma once
// Complex FFT, radix 4, without reordering (Stockham), two values at a time. Sizes are powers of two.
#include <cmath>
#include <complex>
#include <cstddef>
#include <utility>
#include <vector>
#include <emmintrin.h>

namespace undertow {

using Complex = std::complex<float>;

// cos and sin of `turns` whole turns, exact to 1e-7.
inline Complex turned(float turns) {
    const float q = std::floor(turns * 4 + 0.5f), x = (turns - q * 0.25f) * 6.283185307f, x2 = x * x;   // within an eighth of a turn
    const float s = x * (1 + x2 * (-1.6666667e-1f + x2 * (8.3333310e-3f + x2 * (-1.9840874e-4f + x2 * 2.7525562e-6f))));
    const float c = 1 + x2 * (-0.5f + x2 * (4.1666668e-2f + x2 * (-1.3888889e-3f + x2 * 2.4760495e-5f)));
    switch (int(q) & 3) { case 0: return {c, s}; case 1: return {-s, c}; case 2: return {-c, -s}; default: return {s, -c}; }
}

class Fft {
public:
    explicit Fft(std::size_t size = 1) : n_(size), work_(size) {
        for (std::size_t n = n_; n >= 4; n /= 4)                 // w, w^2 and w^3 of every pass, in pairs
            for (std::size_t p = 0; p < n / 4; p += 2)
                for (int k = 1; k <= 3; ++k) for (std::size_t i = p; i < p + 2; ++i) {
                    const double a = -2 * 3.14159265358979323846 * double(k) * double(i) / double(n);
                    tw_.push_back({float(std::cos(a)), float(std::sin(a))});
                }
    }
    std::size_t size() const { return n_; }

    void forward(Complex *x) { run<false>(x); }
    void inverse(Complex *x) { run<true>(x); }              // not scaled

private:
    using V = __m128;                                            // two complex values
    static V load(const Complex *p) { return _mm_loadu_ps(reinterpret_cast<const float *>(p)); }
    static void store(Complex *p, V v) { _mm_storeu_ps(reinterpret_cast<float *>(p), v); }
    static V swap(V v) { return _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1)); }
    template <bool INV> static V turn(V v) {                     // times -j, or j for the inverse
        return _mm_xor_ps(swap(v), INV ? _mm_setr_ps(-0.f, 0.f, -0.f, 0.f) : _mm_setr_ps(0.f, -0.f, 0.f, -0.f));
    }
    template <bool INV> static V times(V v, V w) {               // times w, or its conjugate for the inverse
        const V re = _mm_shuffle_ps(w, w, _MM_SHUFFLE(2, 2, 0, 0)), im = _mm_shuffle_ps(w, w, _MM_SHUFFLE(3, 3, 1, 1));
        const V sign = INV ? _mm_setr_ps(0.f, -0.f, 0.f, -0.f) : _mm_setr_ps(-0.f, 0.f, -0.f, 0.f);
        return _mm_add_ps(_mm_mul_ps(v, re), _mm_xor_ps(_mm_mul_ps(swap(v), im), sign));
    }
    static V first(V a, V b) { return _mm_movelh_ps(a, b); }     // a0 b0
    static V second(V a, V b) { return _mm_movehl_ps(b, a); }    // a1 b1

    template <bool INV> void run(Complex *data) {
        Complex *x = data, *y = work_.data();
        const Complex *tw = tw_.data();
        std::size_t n = n_, s = 1;
        for (; n >= 4; n /= 4, s *= 4, std::swap(x, y)) {
            const std::size_t m = n / 4, h = s * m;
            if (m == 1) {                                        // last pass: no twiddles
                if (s == 1) { four<INV>(x, y); continue; }
                for (std::size_t q = 0; q < s; q += 2) {
                    const V a = load(x + q), b = load(x + q + h), c = load(x + q + 2 * h), d = load(x + q + 3 * h);
                    const V ac = _mm_add_ps(a, c), am = _mm_sub_ps(a, c), bd = _mm_add_ps(b, d), bm = turn<INV>(_mm_sub_ps(b, d));
                    store(y + q, _mm_add_ps(ac, bd)); store(y + q + s, _mm_add_ps(am, bm)); store(y + q + 2 * s, _mm_sub_ps(ac, bd)); store(y + q + 3 * s, _mm_sub_ps(am, bm));
                }
                continue;
            }
            for (std::size_t p = 0; p < m; p += 2, tw += 6) {
                const V w1 = load(tw), w2 = load(tw + 2), w3 = load(tw + 4);
                if (s == 1) {                                    // first pass: neighbours go to different places
                    const V a = load(x + p), b = load(x + p + h), c = load(x + p + 2 * h), d = load(x + p + 3 * h);
                    const V ac = _mm_add_ps(a, c), am = _mm_sub_ps(a, c), bd = _mm_add_ps(b, d), bm = turn<INV>(_mm_sub_ps(b, d));
                    const V r0 = _mm_add_ps(ac, bd), r1 = times<INV>(_mm_add_ps(am, bm), w1), r2 = times<INV>(_mm_sub_ps(ac, bd), w2), r3 = times<INV>(_mm_sub_ps(am, bm), w3);
                    Complex *o = y + 4 * p;
                    store(o, first(r0, r1)); store(o + 2, first(r2, r3)); store(o + 4, second(r0, r1)); store(o + 6, second(r2, r3));
                    continue;
                }
                for (std::size_t i = 0; i < 2; ++i) {
                    const V u1 = i ? second(w1, w1) : first(w1, w1), u2 = i ? second(w2, w2) : first(w2, w2), u3 = i ? second(w3, w3) : first(w3, w3);
                    const Complex *in = x + s * (p + i); Complex *o = y + 4 * s * (p + i);
                    for (std::size_t q = 0; q < s; q += 2) {
                        const V a = load(in + q), b = load(in + q + h), c = load(in + q + 2 * h), d = load(in + q + 3 * h);
                        const V ac = _mm_add_ps(a, c), am = _mm_sub_ps(a, c), bd = _mm_add_ps(b, d), bm = turn<INV>(_mm_sub_ps(b, d));
                        store(o + q, _mm_add_ps(ac, bd)); store(o + q + s, times<INV>(_mm_add_ps(am, bm), u1));
                        store(o + q + 2 * s, times<INV>(_mm_sub_ps(ac, bd), u2)); store(o + q + 3 * s, times<INV>(_mm_sub_ps(am, bm), u3));
                    }
                }
            }
        }
        if (n == 2) {                                            // sizes that are not powers of four
            for (std::size_t q = 0; q < s; ++q) {
                const Complex a = x[q], b = x[q + s];
                y[q] = {a.real() + b.real(), a.imag() + b.imag()}; y[q + s] = {a.real() - b.real(), a.imag() - b.imag()};
            }
            std::swap(x, y);
        }
        if (x != data) for (std::size_t i = 0; i < n_; ++i) data[i] = x[i];
    }
    template <bool INV> static void four(const Complex *x, Complex *y) {
        const Complex ac = x[0] + x[2], am = x[0] - x[2], bd = x[1] + x[3], d = x[1] - x[3], bm = INV ? Complex{-d.imag(), d.real()} : Complex{d.imag(), -d.real()};
        y[0] = ac + bd; y[1] = am + bm; y[2] = ac - bd; y[3] = am - bm;
    }

    std::size_t n_;
    std::vector<Complex> tw_, work_;
};

} // namespace undertow
