// Signal processing: resampling, FFT, spectrogram.
#pragma once

#include <complex>
#include <cstdint>
#include <vector>

namespace echo {

constexpr double kRate = 8000.0;  // everything is analysed at 8 kHz
constexpr int kFFT = 1024;        // 128 ms window, 7.8 Hz per bin
constexpr int kHop = 256;         // 32 ms per frame
constexpr int kBins = kFFT / 2;   // bins 0..511 are used

// Band-limited resampling (Hann-windowed sinc, 16 zero crossings each side).
std::vector<float> resample(const float* x, int64_t n, double from, double to);

// In-place radix-2 FFT; size must be a power of two.
void fft(std::vector<std::complex<float>>& a);

// Power spectrogram (|X|^2, Hann window), frames x kBins, row-major.
std::vector<float> spectrogram(const std::vector<float>& x, int& frames);

}  // namespace echo
