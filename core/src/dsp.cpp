#include "dsp.hpp"

#include <algorithm>
#include <cmath>

namespace echo {

namespace {
constexpr double kPi = 3.14159265358979323846;

double kernel(double d, double cutoff, double half) {
    d = std::abs(d);
    if (d >= half) return 0.0;
    const double arg = cutoff * d;
    const double s = arg < 1e-12 ? 1.0 : std::sin(kPi * arg) / (kPi * arg);
    return s * (0.5 + 0.5 * std::cos(kPi * d / half));
}

// to/from as up/down with down <= 2000, if it is (almost exactly) such a fraction.
bool rational(double from, double to, int64_t& up, int64_t& down) {
    const double r = to / from;
    // Continued fraction convergents of r.
    int64_t h0 = 0, h1 = 1, k0 = 1, k1 = 0;
    double v = r;
    for (int i = 0; i < 40; i++) {
        const auto a = static_cast<int64_t>(std::floor(v));
        const int64_t h2 = a * h1 + h0, k2 = a * k1 + k0;
        if (k2 > 2000) break;
        h0 = h1, h1 = h2, k0 = k1, k1 = k2;
        if (std::abs(static_cast<double>(h1) / static_cast<double>(k1) - r) <= 1e-9 * r) {
            up = h1, down = k1;
            return true;
        }
        if (v - a < 1e-12) break;
        v = 1.0 / (v - a);
    }
    return false;
}

}  // namespace

std::vector<float> resample(const float* x, int64_t n, double from, double to) {
    if (n <= 0 || from <= 0 || to <= 0) return {};
    if (std::abs(from - to) < 1e-9) return std::vector<float>(x, x + n);
    const double ratio = from / to;                 // input samples per output sample
    const double cutoff = std::min(1.0, to / from) * 0.95;  // fraction of the input Nyquist
    const int zeros = 16;
    const double half = zeros / cutoff;            // filter half-width in input samples
    const int64_t m = static_cast<int64_t>(std::floor(n / ratio));
    int64_t up = 0, down = 0;
    if (rational(from, to, up, down) && up <= 2000) {
        // Polyphase: output j sits at input position j * down / up = base + phase / up, so
        // there are only `up` distinct sets of filter taps; compute each once, normalised.
        const int64_t taps = static_cast<int64_t>(std::ceil(half)) + 1;  // each side
        const int64_t width = 2 * taps + 1;
        std::vector<float> bank(static_cast<size_t>(up * width));
        for (int64_t ph = 0; ph < up; ph++) {
            double sum = 0;
            for (int64_t k = -taps; k <= taps; k++) sum += kernel(static_cast<double>(ph) / up - k, cutoff, half);
            for (int64_t k = -taps; k <= taps; k++)
                bank[static_cast<size_t>(ph * width + k + taps)] = static_cast<float>(kernel(static_cast<double>(ph) / up - k, cutoff, half) / sum);
        }
        std::vector<float> y(static_cast<size_t>(m));
        for (int64_t j = 0; j < m; j++) {
            const int64_t pos = j * down;
            const int64_t base = pos / up, ph = pos % up;
            const float* c = &bank[static_cast<size_t>(ph * width)];
            float acc = 0;
            if (base - taps >= 0 && base + taps < n) {
                // Eight independent partial sums: lets the compiler use SIMD without fast-math.
                const float* xs = x + base - taps;
                float a8[8] = {0, 0, 0, 0, 0, 0, 0, 0};
                int64_t k = 0;
                for (; k + 8 <= width; k += 8)
                    for (int l = 0; l < 8; l++) a8[l] += c[k + l] * xs[k + l];
                for (; k < width; k++) acc += c[k] * xs[k];
                acc += ((a8[0] + a8[1]) + (a8[2] + a8[3])) + ((a8[4] + a8[5]) + (a8[6] + a8[7]));
            } else {
                for (int64_t k = -taps; k <= taps; k++) {
                    const int64_t i = base + k;
                    if (i >= 0 && i < n) acc += c[k + taps] * x[i];
                }
            }
            y[static_cast<size_t>(j)] = acc;
        }
        return y;
    }
    std::vector<float> y(static_cast<size_t>(m));
    // The kernel, tabulated at 1/128 of an input sample and interpolated linearly.
    constexpr int kSteps = 128;
    const int tn = static_cast<int>(std::ceil(half * kSteps)) + 2;
    std::vector<float> table(static_cast<size_t>(tn));
    for (int i = 0; i < tn; i++) {
        const double d = static_cast<double>(i) / kSteps;
        const double arg = cutoff * d;
        const double s = arg < 1e-12 ? 1.0 : std::sin(kPi * arg) / (kPi * arg);
        const double w = d >= half ? 0.0 : 0.5 + 0.5 * std::cos(kPi * d / half);
        table[static_cast<size_t>(i)] = static_cast<float>(s * w);
    }
    for (int64_t j = 0; j < m; j++) {
        const double t = j * ratio;
        const int64_t lo = std::max<int64_t>(0, static_cast<int64_t>(std::ceil(t - half)));
        const int64_t hi = std::min<int64_t>(n - 1, static_cast<int64_t>(std::floor(t + half)));
        float acc = 0, wsum = 0;
        for (int64_t k = lo; k <= hi; k++) {
            const double pos = std::abs(t - k) * kSteps;
            const int i = static_cast<int>(pos);
            const float fr = static_cast<float>(pos - i);
            const float c = table[static_cast<size_t>(i)] + fr * (table[static_cast<size_t>(i) + 1] - table[static_cast<size_t>(i)]);
            acc += c * x[k];
            wsum += c;
        }
        y[static_cast<size_t>(j)] = wsum != 0 ? acc / wsum : 0.0f;
    }
    return y;
}

void fft(std::vector<std::complex<float>>& a) {
    const size_t n = a.size();
    // Bit-reversal permutation and twiddle factors, cached for the last size used per thread.
    thread_local size_t cached = 0;
    thread_local std::vector<uint32_t> rev;
    thread_local std::vector<std::complex<float>> tw;
    if (cached != n) {
        rev.assign(n, 0);
        for (size_t i = 1, j = 0; i < n; i++) {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            rev[i] = static_cast<uint32_t>(j);
        }
        tw.resize(n / 2);
        for (size_t k = 0; k < n / 2; k++) tw[k] = std::polar(1.0f, static_cast<float>(-2 * kPi * k / n));
        cached = n;
    }
    for (size_t i = 1; i < n; i++)
        if (i < rev[i]) std::swap(a[i], a[rev[i]]);
    for (size_t len = 2; len <= n; len <<= 1) {
        const size_t step = n / len;
        for (size_t i = 0; i < n; i += len) {
            for (size_t k = 0; k < len / 2; k++) {
                const std::complex<float> w = tw[k * step];
                const std::complex<float> u = a[i + k], t = a[i + k + len / 2];
                // complex multiply written out (std::complex's operator* checks for NaN/inf)
                const std::complex<float> v(t.real() * w.real() - t.imag() * w.imag(), t.real() * w.imag() + t.imag() * w.real());
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}

std::vector<float> spectrogram(const std::vector<float>& x, int& frames) {
    frames = x.size() < static_cast<size_t>(kFFT) ? 0 : static_cast<int>((x.size() - kFFT) / kHop + 1);
    std::vector<float> s(static_cast<size_t>(frames) * kBins);
    static const std::vector<float> window = [] {
        std::vector<float> w(kFFT);
        for (int i = 0; i < kFFT; i++) w[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * kPi * i / kFFT));
        return w;
    }();
    std::vector<std::complex<float>> buf(kFFT);
    for (int f = 0; f < frames; f++) {
        const float* src = x.data() + static_cast<size_t>(f) * kHop;
        for (int i = 0; i < kFFT; i++) buf[i] = {src[i] * window[i], 0};
        fft(buf);
        float* row = s.data() + static_cast<size_t>(f) * kBins;
        for (int b = 0; b < kBins; b++) row[b] = std::norm(buf[b]);
    }
    return s;
}

}  // namespace echo
