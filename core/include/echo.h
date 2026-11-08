/* Echo: audio fingerprinting and search, C interface.
 *
 * Shared by the command-line tools, the Python evaluation (ctypes) and the Go server (cgo).
 * Audio is mono float samples in [-1, 1] at any sample rate; it is resampled to 8 kHz inside.
 */
#ifndef ECHO_H
#define ECHO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && defined(ECHO_SHARED)
#define ECHO_API __declspec(dllexport)
#else
#define ECHO_API
#endif

/* One hash of a fingerprint: 24 bits (anchor frequency, target frequency, time gap) and the
 * anchor's time in frames of 32 ms. */
typedef struct {
    uint32_t hash;
    uint32_t time;
} echo_hash;

/* A candidate answer. `score` counts the hashes that agree on one time offset; `offset` is where
 * the query starts in the track, in seconds; `speed` is the playback speed that matched best
 * (1 unless a speed search was asked for). */
typedef struct {
    uint32_t track;
    uint32_t score;
    float offset;
    float speed;
} echo_match;

typedef struct echo_index echo_index;
typedef struct echo_builder echo_builder;

/* Frames per second of the fingerprint's time axis (8000 / 256). */
ECHO_API double echo_frame_rate(void);

/* Decodes an MP3 or WAV file to mono floats. Returns the number of samples (0 on failure); the
 * buffer is freed with echo_free. */
ECHO_API int64_t echo_decode(const char* path, float** samples, double* sample_rate);
ECHO_API int64_t echo_decode_memory(const unsigned char* data, int64_t size, float** samples, double* sample_rate);
ECHO_API void echo_free(void* p);

/* Fingerprints audio. Writes up to `cap` hashes; returns how many there are in total (call with
 * cap 0 to size the buffer). */
ECHO_API int64_t echo_fingerprint(const float* samples, int64_t n, double sample_rate, echo_hash* out, int64_t cap);

/* Building an index: add tracks (numbered from 0 in the order added), then save or finish. */
ECHO_API echo_builder* echo_builder_new(void);
ECHO_API int echo_builder_add(echo_builder* b, const float* samples, int64_t n, double sample_rate);  /* track id, or -1 */
ECHO_API int echo_builder_add_hashes(echo_builder* b, const echo_hash* h, int64_t n);                   /* track id, or -1 */
ECHO_API int echo_builder_save(echo_builder* b, const char* path);                                       /* 0 on success */
ECHO_API echo_index* echo_builder_finish(echo_builder* b);                                               /* frees the builder */
ECHO_API void echo_builder_free(echo_builder* b);

ECHO_API echo_index* echo_index_load(const char* path);
ECHO_API void echo_index_free(echo_index* ix);
ECHO_API uint32_t echo_index_tracks(const echo_index* ix);
ECHO_API uint64_t echo_index_postings(const echo_index* ix);

/* Searches the index. Returns the number of matches written (best first, at most k).
 * With speed_search, the query is also tried at playback speeds from 0.90 to 1.10 (steps of
 * 0.01; 21 searches). */
ECHO_API int echo_query(const echo_index* ix, const float* samples, int64_t n, double sample_rate, int speed_search, echo_match* out, int k);
ECHO_API int echo_query_hashes(const echo_index* ix, const echo_hash* h, int64_t n, echo_match* out, int k);

#ifdef __cplusplus
}
#endif

#endif
