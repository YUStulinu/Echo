#include "fingerprint.hpp"

#include <algorithm>

#include "dsp.hpp"

namespace echo {

namespace {

// Sliding maximum of width 2r+1 along a strided line: van Herk / Gil-Werman, about three
// comparisons per element whatever r is. Blocks of w = 2r+1: g = running max from each block's
// start, h = running max from its end; max(x[i-r..i+r]) = max(h[i-r], g[i+r]).
void sliding_max(const float* in, float* out, int n, int stride, int r, std::vector<float>& g, std::vector<float>& h) {
    const int w = 2 * r + 1;
    const int m = n + 2 * r;  // padded with -inf on both sides
    g.resize(static_cast<size_t>(m));
    h.resize(static_cast<size_t>(m));
    auto at = [&](int i) { const int j = i - r; return (j >= 0 && j < n) ? in[static_cast<size_t>(j) * stride] : -1.0f; };
    for (int i = 0; i < m; i++) g[i] = (i % w == 0) ? at(i) : std::max(g[i - 1], at(i));
    for (int i = m - 1; i >= 0; i--) h[i] = (i % w == w - 1 || i == m - 1) ? at(i) : std::max(h[i + 1], at(i));
    for (int i = 0; i < n; i++) out[static_cast<size_t>(i) * stride] = std::max(h[i], g[i + 2 * r]);
}

}  // namespace

std::vector<Peak> peaks(const std::vector<float>& x8k) {
    int frames = 0;
    const std::vector<float> s = spectrogram(x8k, frames);
    if (frames == 0) return {};
    // Local maxima of a 2-D neighbourhood: max along frequency, then along time.
    std::vector<float> mf(s.size()), m(s.size()), g, h;
    for (int t = 0; t < frames; t++) sliding_max(&s[static_cast<size_t>(t) * kBins], &mf[static_cast<size_t>(t) * kBins], kBins, 1, kPeakNeighbourF, g, h);
    for (int f = 0; f < kBins; f++) sliding_max(&mf[f], &m[f], frames, kBins, kPeakNeighbourT, g, h);
    // Silence and near-silence give no peaks: a candidate must stand 10 dB above the frame's
    // median (a crude local noise floor) and above an absolute floor.
    std::vector<Peak> cand;
    std::vector<float> row(kBins);
    for (int t = 0; t < frames; t++) {
        const float* r = &s[static_cast<size_t>(t) * kBins];
        std::copy(r, r + kBins, row.begin());
        std::nth_element(row.begin(), row.begin() + kBins / 2, row.end());
        const float floor = std::max(row[kBins / 2] * 10.0f, 1e-4f);  // +10 dB; -40 dB absolute
        for (int f = kMinBin; f < kBins; f++) {
            const size_t i = static_cast<size_t>(t) * kBins + f;
            if (s[i] == m[i] && s[i] > floor) cand.push_back({t, f, s[i]});
        }
    }
    // Density cap: in each one-second slab keep the strongest peaks only, so loud, busy music
    // and quiet music give fingerprints of similar size.
    const int slab = static_cast<int>(kRate / kHop + 0.5);
    std::vector<Peak> out;
    size_t a = 0;
    while (a < cand.size()) {
        size_t b = a;
        const int s0 = cand[a].t / slab;
        while (b < cand.size() && cand[b].t / slab == s0) b++;
        std::vector<Peak> part(cand.begin() + static_cast<long>(a), cand.begin() + static_cast<long>(b));
        if (part.size() > static_cast<size_t>(kPeaksPerSecond)) {
            std::nth_element(part.begin(), part.begin() + kPeaksPerSecond, part.end(), [](const Peak& p, const Peak& q) { return p.mag > q.mag; });
            part.resize(kPeaksPerSecond);
        }
        out.insert(out.end(), part.begin(), part.end());
        a = b;
    }
    std::sort(out.begin(), out.end(), [](const Peak& p, const Peak& q) { return p.t != q.t ? p.t < q.t : p.f < q.f; });
    return out;
}

std::vector<echo_hash> hashes(const std::vector<Peak>& p) {
    std::vector<echo_hash> h;
    h.reserve(p.size() * kFanOut);
    for (size_t i = 0; i < p.size(); i++) {
        int made = 0;
        for (size_t j = i + 1; j < p.size() && made < kFanOut; j++) {
            const int dt = p[j].t - p[i].t;
            if (dt < 1) continue;
            if (dt > kMaxDT) break;
            const int df = p[j].f - p[i].f;
            if (df < -kMaxDF || df > kMaxDF) continue;
            h.push_back({make_hash(p[i].f, p[j].f, dt), static_cast<uint32_t>(p[i].t)});
            made++;
        }
    }
    return h;
}

std::vector<echo_hash> fingerprint(const float* x, int64_t n, double rate) {
    return hashes(peaks(resample(x, n, rate, kRate)));
}

}  // namespace echo
