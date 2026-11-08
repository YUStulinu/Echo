// Fingerprints: spectrogram peaks ("constellation"), paired into combinatorial hashes.
#pragma once

#include <cstdint>
#include <vector>

#include "echo.h"

namespace echo {

struct Peak {
    int t, f;
    float mag;
};

// Parameters, chosen once (see README); changing them invalidates existing indexes.
constexpr int kPeakNeighbourT = 6;   // a peak is the maximum of +-6 frames (+-192 ms) ...
constexpr int kPeakNeighbourF = 10;  // ... and +-10 bins (+-78 Hz)
constexpr int kPeaksPerSecond = 25;  // density cap: the strongest peaks in each second
constexpr int kMinBin = 4;           // ignore below ~30 Hz
constexpr int kFanOut = 6;           // targets paired with each anchor
constexpr int kMaxDT = 63;           // target zone: up to 63 frames (2 s) after the anchor
constexpr int kMaxDF = 127;          // and within +-127 bins

// Peaks of 8 kHz mono audio.
std::vector<Peak> peaks(const std::vector<float>& x8k);

// Hashes of the peaks: (anchor bin 9 bits, target bin 9 bits, frame gap 6 bits) = 24 bits.
std::vector<echo_hash> hashes(const std::vector<Peak>& p);

// Whole pipeline from audio at any rate.
std::vector<echo_hash> fingerprint(const float* x, int64_t n, double rate);

inline uint32_t make_hash(int f1, int f2, int dt) {
    return (static_cast<uint32_t>(f1) & 511u) << 15 | (static_cast<uint32_t>(f2) & 511u) << 6 | (static_cast<uint32_t>(dt) & 63u);
}

}  // namespace echo
