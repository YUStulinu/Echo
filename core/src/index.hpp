// The index: for every 24-bit hash, the (track, time) places where it occurs, as one sorted
// array (CSR). Postings pack the track into 18 bits and the anchor time into 14 bits, so an index
// holds up to 262,144 tracks of up to 524 s each (16,384 frames of 32 ms).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "echo.h"

namespace echo {

constexpr uint32_t kHashBits = 24;
constexpr uint32_t kHashes = 1u << kHashBits;
constexpr uint32_t kTimeBits = 14;
constexpr uint32_t kMaxTracks = 1u << (32 - kTimeBits);
constexpr uint32_t kMaxTime = (1u << kTimeBits) - 1;

struct Index {
    uint32_t tracks = 0;
    std::vector<uint32_t> offsets;   // kHashes + 1
    std::vector<uint32_t> postings;  // track << 14 | time

    bool save(const std::string& path) const;
    static bool load(const std::string& path, Index& out);
};

struct Builder {
    std::vector<uint64_t> entries;  // hash << 32 | posting
    uint32_t tracks = 0;
    int add(const echo_hash* h, int64_t n);  // returns the track id
    Index finish();
};

struct Match {
    uint32_t track, score;
    int32_t delta;  // frames: track time - query time
};

// Best-scoring tracks for a query, best first. Votes are counted per (track, time offset); the
// score of a track is its best offset's votes plus those of the offsets either side (timing
// jitter of one frame).
std::vector<Match> search(const Index& ix, const std::vector<echo_hash>& q, int k);

}  // namespace echo
