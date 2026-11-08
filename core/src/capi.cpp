// The C interface over the C++ core.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>

#include "decode.hpp"
#include "dsp.hpp"
#include "echo.h"
#include "fingerprint.hpp"
#include "index.hpp"

struct echo_index {
    echo::Index ix;
};
struct echo_builder {
    echo::Builder b;
};

namespace {

int64_t to_c(const std::vector<float>& v, double rate, float** samples, double* sample_rate) {
    if (v.empty()) return 0;
    *samples = static_cast<float*>(std::malloc(v.size() * sizeof(float)));
    if (!*samples) return 0;
    std::memcpy(*samples, v.data(), v.size() * sizeof(float));
    *sample_rate = rate;
    return static_cast<int64_t>(v.size());
}

int write_matches(const std::vector<echo::Match>& ms, float speed, echo_match* out, int k) {
    const int n = std::min<int>(k, static_cast<int>(ms.size()));
    for (int i = 0; i < n; i++)
        out[i] = {ms[static_cast<size_t>(i)].track, ms[static_cast<size_t>(i)].score,
                  static_cast<float>(ms[static_cast<size_t>(i)].delta / echo_frame_rate()), speed};
    return n;
}

}  // namespace

extern "C" {

double echo_frame_rate(void) { return echo::kRate / echo::kHop; }

int64_t echo_decode(const char* path, float** samples, double* sample_rate) {
    std::vector<float> v;
    double rate = 0;
    if (!path || !samples || !sample_rate || !echo::decode_file(path, v, rate)) return 0;
    return to_c(v, rate, samples, sample_rate);
}

int64_t echo_decode_memory(const unsigned char* data, int64_t size, float** samples, double* sample_rate) {
    std::vector<float> v;
    double rate = 0;
    if (!data || size <= 0 || !samples || !sample_rate || !echo::decode_memory(data, static_cast<size_t>(size), v, rate)) return 0;
    return to_c(v, rate, samples, sample_rate);
}

void echo_free(void* p) { std::free(p); }

int64_t echo_fingerprint(const float* samples, int64_t n, double sample_rate, echo_hash* out, int64_t cap) {
    if (!samples || n <= 0 || sample_rate <= 0) return 0;
    const auto h = echo::fingerprint(samples, n, sample_rate);
    if (out && cap > 0) std::copy_n(h.begin(), std::min<int64_t>(cap, static_cast<int64_t>(h.size())), out);
    return static_cast<int64_t>(h.size());
}

echo_builder* echo_builder_new(void) { return new (std::nothrow) echo_builder(); }

int echo_builder_add(echo_builder* b, const float* samples, int64_t n, double sample_rate) {
    if (!b) return -1;
    const auto h = (samples && n > 0 && sample_rate > 0) ? echo::fingerprint(samples, n, sample_rate) : std::vector<echo_hash>{};
    return b->b.add(h.data(), static_cast<int64_t>(h.size()));
}

int echo_builder_add_hashes(echo_builder* b, const echo_hash* h, int64_t n) {
    if (!b || (n > 0 && !h)) return -1;
    return b->b.add(h, n);
}

int echo_builder_save(echo_builder* b, const char* path) {
    if (!b || !path) return -1;
    echo::Builder copy = b->b;  // keep the builder usable
    return copy.finish().save(path) ? 0 : -1;
}

echo_index* echo_builder_finish(echo_builder* b) {
    if (!b) return nullptr;
    auto* ix = new (std::nothrow) echo_index();
    if (ix) ix->ix = b->b.finish();
    delete b;
    return ix;
}

void echo_builder_free(echo_builder* b) { delete b; }

echo_index* echo_index_load(const char* path) {
    auto* ix = new (std::nothrow) echo_index();
    if (!ix || !path || !echo::Index::load(path, ix->ix)) {
        delete ix;
        return nullptr;
    }
    return ix;
}

void echo_index_free(echo_index* ix) { delete ix; }
uint32_t echo_index_tracks(const echo_index* ix) { return ix ? ix->ix.tracks : 0; }
uint64_t echo_index_postings(const echo_index* ix) { return ix ? ix->ix.postings.size() : 0; }

int echo_query_hashes(const echo_index* ix, const echo_hash* h, int64_t n, echo_match* out, int k) {
    if (!ix || !out || k <= 0 || (n > 0 && !h)) return 0;
    return write_matches(echo::search(ix->ix, std::vector<echo_hash>(h, h + n), k), 1.0f, out, k);
}

int echo_query(const echo_index* ix, const float* samples, int64_t n, double sample_rate, int speed_search, echo_match* out, int k) {
    if (!ix || !samples || n <= 0 || sample_rate <= 0 || !out || k <= 0) return 0;
    if (!speed_search) return write_matches(echo::search(ix->ix, echo::fingerprint(samples, n, sample_rate), k), 1.0f, out, k);
    // Audio played s times too fast, read as if it had been sampled at rate / s, has its original
    // timing and pitch again. Try speeds 0.90 .. 1.10 in steps of 0.01 and keep the best answer.
    // Resample to 8 kHz once; each speed is then a small rational ratio (s = 97/100, ...).
    const std::vector<float> x8 = echo::resample(samples, n, sample_rate, echo::kRate);
    std::vector<echo::Match> best;
    float best_speed = 1.0f;
    for (int i = -10; i <= 10; i++) {
        const double s = 1.0 + 0.01 * i;
        auto ms = echo::search(ix->ix, echo::fingerprint(x8.data(), static_cast<int64_t>(x8.size()), echo::kRate / s), k);
        if (!ms.empty() && (best.empty() || ms[0].score > best[0].score)) {
            best = std::move(ms);
            best_speed = static_cast<float>(s);
        }
    }
    return write_matches(best, best_speed, out, k);
}

}  // extern "C"
