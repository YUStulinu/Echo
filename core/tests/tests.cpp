// Tests on synthetic "music": random note sequences with harmonics and envelopes.
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "dsp.hpp"
#include "echo.h"
#include "fingerprint.hpp"
#include "index.hpp"

static int failures = 0;
#define CHECK(cond, ...)                              \
    do {                                              \
        if (!(cond)) {                                \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);                 \
            std::printf("\n");                        \
            failures++;                               \
        }                                             \
    } while (0)

static const double kPi = 3.14159265358979323846;

// A synthetic piece: notes of 120-400 ms from a random scale, three harmonics, decaying envelope.
static std::vector<float> song(unsigned seed, double seconds, double rate) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0, 1);
    std::vector<float> x(static_cast<size_t>(seconds * rate), 0.0f);
    double t = 0;
    while (t < seconds) {
        const double len = 0.12 + 0.28 * u(rng);
        const int voices = 1 + static_cast<int>(u(rng) * 3);
        for (int v = 0; v < voices; v++) {
            const double f0 = 110.0 * std::pow(2.0, std::floor(u(rng) * 36) / 12.0);
            const size_t a = static_cast<size_t>(t * rate), b = std::min(x.size(), static_cast<size_t>((t + len) * rate));
            for (size_t i = a; i < b; i++) {
                const double tt = (i - a) / rate;
                const double env = std::exp(-tt * 6);
                double s = 0;
                for (int h = 1; h <= 3; h++) s += std::sin(2 * kPi * f0 * h * tt) / h;
                x[i] += static_cast<float>(0.2 * env * s);
            }
        }
        t += len;
    }
    return x;
}

static void add_noise(std::vector<float>& x, double snr_db, unsigned seed) {
    double p = 0;
    for (float v : x) p += v * v;
    p /= x.size();
    std::mt19937 rng(seed);
    std::normal_distribution<double> g(0, std::sqrt(p / std::pow(10, snr_db / 10)));
    for (float& v : x) v += static_cast<float>(g(rng));
}

static void test_fft() {
    std::vector<std::complex<float>> a(64);
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> u(-1, 1);
    for (auto& v : a) v = {u(rng), u(rng)};
    auto b = a;
    echo::fft(b);
    double err = 0;
    for (int k = 0; k < 64; k++) {
        std::complex<double> s = 0;
        for (int n = 0; n < 64; n++) s += std::complex<double>(a[n]) * std::polar(1.0, -2 * kPi * k * n / 64);
        err = std::max(err, std::abs(s - std::complex<double>(b[k])));
    }
    CHECK(err < 1e-4, "fft differs from the DFT by %g", err);
}

static void test_resample() {
    // A 1 kHz tone at 44.1 kHz comes out at 8 kHz with the same frequency and amplitude; a
    // 6 kHz tone (above the new Nyquist) is removed.
    const double r = 44100;
    std::vector<float> a(44100), b(44100);
    for (size_t i = 0; i < a.size(); i++) {
        a[i] = static_cast<float>(0.5 * std::sin(2 * kPi * 1000 * i / r));
        b[i] = static_cast<float>(0.5 * std::sin(2 * kPi * 6000 * i / r));
    }
    auto ya = echo::resample(a.data(), static_cast<int64_t>(a.size()), r, 8000);
    auto yb = echo::resample(b.data(), static_cast<int64_t>(b.size()), r, 8000);
    double err = 0, pb = 0;
    for (size_t i = 200; i + 200 < ya.size(); i++) {
        err = std::max(err, std::abs(ya[i] - 0.5 * std::sin(2 * kPi * 1000 * i / 8000.0)));
        pb += yb[i] * yb[i];
    }
    pb /= ya.size();
    CHECK(ya.size() == 8000, "length %zu", ya.size());
    CHECK(err < 0.01, "1 kHz tone error %g", err);
    CHECK(pb < 1e-4, "6 kHz tone leaked, power %g", pb);
}

static void test_peaks_are_stable() {
    // The same audio gives the same hashes; a gain change gives the same hashes too.
    auto x = song(3, 6, 8000);
    auto h1 = echo::fingerprint(x.data(), static_cast<int64_t>(x.size()), 8000);
    for (float& v : x) v *= 0.3f;
    auto h2 = echo::fingerprint(x.data(), static_cast<int64_t>(x.size()), 8000);
    CHECK(!h1.empty() && h1.size() == h2.size(), "sizes %zu %zu", h1.size(), h2.size());
    size_t same = 0;
    for (size_t i = 0; i < std::min(h1.size(), h2.size()); i++) same += h1[i].hash == h2[i].hash && h1[i].time == h2[i].time;
    CHECK(same == h1.size(), "%zu of %zu hashes survive a gain change", same, h1.size());
    const double per_s = h1.size() / 6.0;
    CHECK(per_s > 30 && per_s <= echo::kPeaksPerSecond * echo::kFanOut, "%.0f hashes per second", per_s);
}

struct Db {
    echo_index* ix;
    std::vector<std::vector<float>> songs;
};

static Db make_db(int n, double rate) {
    Db db;
    echo_builder* b = echo_builder_new();
    for (int i = 0; i < n; i++) {
        db.songs.push_back(song(100 + i, 30, rate));
        const int id = echo_builder_add(b, db.songs.back().data(), static_cast<int64_t>(db.songs.back().size()), rate);
        CHECK(id == i, "track id %d for %d", id, i);
    }
    db.ix = echo_builder_finish(b);
    return db;
}

static void test_search(const Db& db) {
    const double rate = 22050;
    // 5 s from track 7 starting at 12.3 s.
    const auto& s = db.songs[7];
    std::vector<float> q(s.begin() + static_cast<long>(12.3 * rate), s.begin() + static_cast<long>(17.3 * rate));
    echo_match m[3];
    int k = echo_query(db.ix, q.data(), static_cast<int64_t>(q.size()), rate, 0, m, 3);
    CHECK(k >= 1 && m[0].track == 7, "clean: got track %u", k ? m[0].track : 999);
    CHECK(k >= 1 && std::abs(m[0].offset - 12.3) < 0.1, "offset %.2f", k ? m[0].offset : -1.0f);
    CHECK(k < 2 || m[0].score > 3 * m[1].score, "clean: no clear winner (%u vs %u)", m[0].score, k > 1 ? m[1].score : 0);
    // Noise at 0 dB SNR.
    auto qn = q;
    add_noise(qn, 0, 5);
    k = echo_query(db.ix, qn.data(), static_cast<int64_t>(qn.size()), rate, 0, m, 3);
    CHECK(k >= 1 && m[0].track == 7, "0 dB noise: got track %u", k ? m[0].track : 999);
    // An unknown piece: the best score stays low.
    auto other = song(999, 5, rate);
    k = echo_query(db.ix, other.data(), static_cast<int64_t>(other.size()), rate, 0, m, 3);
    CHECK(k == 0 || m[0].score < 15, "unknown piece scored %u", m[0].score);
}

static void test_speed(const Db& db) {
    // Played 4% fast: same samples, read at a 4% higher rate. Plain search fails, the speed
    // search finds it and reports the speed.
    const double rate = 22050;
    const auto& s = db.songs[11];
    std::vector<float> q(s.begin() + static_cast<long>(5 * rate), s.begin() + static_cast<long>(15 * rate));
    auto fast = echo::resample(q.data(), static_cast<int64_t>(q.size()), rate * 1.04, rate);
    echo_match m[3];
    int k = echo_query(db.ix, fast.data(), static_cast<int64_t>(fast.size()), rate, 0, m, 3);
    const unsigned plain = (k && m[0].track == 11) ? m[0].score : 0;
    k = echo_query(db.ix, fast.data(), static_cast<int64_t>(fast.size()), rate, 1, m, 3);
    CHECK(k >= 1 && m[0].track == 11, "speed search: got track %u", k ? m[0].track : 999);
    CHECK(k >= 1 && std::abs(m[0].speed - 1.04f) < 0.011f, "speed %.2f", k ? m[0].speed : 0.0f);
    CHECK(k >= 1 && m[0].score > 3 * plain, "speed search score %u vs plain %u", k ? m[0].score : 0, plain);
}

static void test_save_load(const Db& db) {
    echo_builder* b = echo_builder_new();
    for (int i = 0; i < 3; i++) echo_builder_add(b, db.songs[static_cast<size_t>(i)].data(), static_cast<int64_t>(db.songs[static_cast<size_t>(i)].size()), 22050);
    const std::string path = "echo_test_index.bin";
    CHECK(echo_builder_save(b, path.c_str()) == 0, "save failed");
    echo_index* mem = echo_builder_finish(b);
    echo_index* disk = echo_index_load(path.c_str());
    CHECK(disk && echo_index_tracks(disk) == 3 && echo_index_postings(disk) == echo_index_postings(mem), "reloaded index differs");
    std::remove(path.c_str());
    echo_index_free(mem);
    echo_index_free(disk);
}

static void test_wav_roundtrip() {
    // A 16-bit stereo WAV with different channels decodes to their average.
    const char* path = "echo_test.wav";
    FILE* f = std::fopen(path, "wb");
    const int n = 1000;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f);
    w32(36 + n * 4);
    std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16), w16(1), w16(2), w32(16000), w32(16000 * 4), w16(4), w16(16);
    std::fwrite("data", 1, 4, f);
    w32(n * 4);
    for (int i = 0; i < n; i++) w16(static_cast<uint16_t>(static_cast<int16_t>(8192))), w16(static_cast<uint16_t>(static_cast<int16_t>(-4096)));
    std::fclose(f);
    float* pcm = nullptr;
    double rate = 0;
    const int64_t got = echo_decode(path, &pcm, &rate);
    CHECK(got == n && rate == 16000 && pcm && std::abs(pcm[10] - 0.0625f) < 1e-6, "wav: %lld samples at %g, first %g", static_cast<long long>(got), rate, pcm ? pcm[10] : -1.0f);
    echo_free(pcm);
    std::remove(path);
}

int main() {
    test_fft();
    test_resample();
    test_peaks_are_stable();
    Db db = make_db(40, 22050);
    test_search(db);
    test_speed(db);
    test_save_load(db);
    test_wav_roundtrip();
    echo_index_free(db.ix);
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("all tests passed\n");
    return 0;
}
