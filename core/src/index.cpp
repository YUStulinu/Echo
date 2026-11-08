#include "index.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace echo {

namespace {
constexpr char kMagic[8] = {'E', 'C', 'H', 'O', 'I', 'D', 'X', '1'};
}

int Builder::add(const echo_hash* h, int64_t n) {
    if (tracks >= kMaxTracks) return -1;
    const uint32_t id = tracks++;
    // No reserve() here: reserving the exact size on every call would reallocate (and copy) the
    // whole array once per track; push_back's geometric growth is linear overall.
    for (int64_t i = 0; i < n; i++) {
        if (h[i].time > kMaxTime) break;  // beyond 524 s: not indexed
        const uint32_t posting = id << kTimeBits | h[i].time;
        entries.push_back(static_cast<uint64_t>(h[i].hash & (kHashes - 1)) << 32 | posting);
    }
    return static_cast<int>(id);
}

Index Builder::finish() {
    std::sort(entries.begin(), entries.end());
    entries.erase(std::unique(entries.begin(), entries.end()), entries.end());
    Index ix;
    ix.tracks = tracks;
    ix.offsets.assign(kHashes + 1, 0);
    ix.postings.resize(entries.size());
    for (size_t i = 0; i < entries.size(); i++) {
        ix.offsets[(entries[i] >> 32) + 1]++;
        ix.postings[i] = static_cast<uint32_t>(entries[i]);
    }
    for (uint32_t h = 0; h < kHashes; h++) ix.offsets[h + 1] += ix.offsets[h];
    entries.clear();
    entries.shrink_to_fit();
    return ix;
}

bool Index::save(const std::string& path) const {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint64_t n = postings.size();
    bool ok = std::fwrite(kMagic, 1, 8, f) == 8 && std::fwrite(&tracks, 4, 1, f) == 1 && std::fwrite(&n, 8, 1, f) == 1 &&
              std::fwrite(offsets.data(), 4, offsets.size(), f) == offsets.size() && std::fwrite(postings.data(), 4, n, f) == n;
    ok = std::fclose(f) == 0 && ok;
    return ok;
}

bool Index::load(const std::string& path, Index& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char magic[8];
    uint64_t n = 0;
    bool ok = std::fread(magic, 1, 8, f) == 8 && std::memcmp(magic, kMagic, 8) == 0 && std::fread(&out.tracks, 4, 1, f) == 1 &&
              std::fread(&n, 8, 1, f) == 1;
    if (ok) {
        out.offsets.resize(kHashes + 1);
        out.postings.resize(n);
        ok = std::fread(out.offsets.data(), 4, out.offsets.size(), f) == out.offsets.size() && std::fread(out.postings.data(), 4, n, f) == n &&
             out.offsets.back() == n;
    }
    std::fclose(f);
    return ok;
}

std::vector<Match> search(const Index& ix, const std::vector<echo_hash>& q, int k) {
    // Votes per (track, offset) in a hash map; the offset is shifted to be non-negative.
    constexpr int32_t kShift = 1 << 15;
    std::unordered_map<uint64_t, uint32_t> votes;
    size_t expected = 0;
    for (const auto& h : q) expected += ix.offsets[(h.hash & (kHashes - 1)) + 1] - ix.offsets[h.hash & (kHashes - 1)];
    votes.reserve(std::min<size_t>(expected, 1u << 22));
    for (const auto& h : q) {
        const uint32_t hh = h.hash & (kHashes - 1);
        for (uint32_t i = ix.offsets[hh]; i < ix.offsets[hh + 1]; i++) {
            const uint32_t p = ix.postings[i];
            const uint32_t track = p >> kTimeBits;
            const int32_t delta = static_cast<int32_t>(p & kMaxTime) - static_cast<int32_t>(h.time) + kShift;
            votes[static_cast<uint64_t>(track) << 32 | static_cast<uint32_t>(delta)]++;
        }
    }
    // Best offset per track, counting the neighbouring offsets too.
    std::unordered_map<uint32_t, Match> best;
    for (const auto& [key, v] : votes) {
        if (v < 2) continue;  // a lone vote never decides anything
        const uint32_t track = static_cast<uint32_t>(key >> 32);
        const uint32_t d = static_cast<uint32_t>(key);
        uint32_t s = v;
        for (int nb : {-1, 1}) {
            auto it = votes.find(static_cast<uint64_t>(track) << 32 | static_cast<uint32_t>(static_cast<int32_t>(d) + nb));
            if (it != votes.end()) s += it->second;
        }
        auto& m = best[track];
        if (s > m.score) m = {track, s, static_cast<int32_t>(d) - kShift};
    }
    std::vector<Match> out;
    out.reserve(best.size());
    for (const auto& [t, m] : best) out.push_back(m);
    const size_t kk = std::min<size_t>(static_cast<size_t>(std::max(k, 0)), out.size());
    std::partial_sort(out.begin(), out.begin() + static_cast<long>(kk), out.end(),
                      [](const Match& a, const Match& b) { return a.score != b.score ? a.score > b.score : a.track < b.track; });
    out.resize(kk);
    return out;
}

}  // namespace echo
