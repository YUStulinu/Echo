// Package engine wraps the C++ fingerprinting and search core (compiled in by cgo).
package engine

/*
#cgo CXXFLAGS: -O3 -std=c++20 -I${SRCDIR}/../../core/include -I${SRCDIR}/../../core/src -I${SRCDIR}/../../third_party
#cgo CFLAGS: -I${SRCDIR}/../../core/include
#cgo windows LDFLAGS: -static
#cgo !windows LDFLAGS: -lstdc++ -lm
#include <stdlib.h>
#include "echo.h"
*/
import "C"

import (
	"errors"
	"runtime"
	"unsafe"
)

// Hash is one fingerprint hash: 24 bits and the anchor's time in 32 ms frames.
type Hash struct {
	Hash uint32
	Time uint32
}

// Match is a candidate track within one index.
type Match struct {
	Track  uint32
	Score  uint32
	Offset float32 // seconds into the track
	Speed  float32
}

// FrameRate is the fingerprint's frames per second.
func FrameRate() float64 { return float64(C.echo_frame_rate()) }

func floats(p *C.float, n C.int64_t) []float32 {
	out := make([]float32, int(n))
	copy(out, unsafe.Slice((*float32)(unsafe.Pointer(p)), int(n)))
	return out
}

// Decode decodes MP3 or WAV bytes to mono samples.
func Decode(data []byte) ([]float32, float64, error) {
	if len(data) == 0 {
		return nil, 0, errors.New("no audio")
	}
	var p *C.float
	var rate C.double
	n := C.echo_decode_memory((*C.uchar)(unsafe.Pointer(&data[0])), C.int64_t(len(data)), &p, &rate)
	if n == 0 {
		return nil, 0, errors.New("could not decode the audio (MP3 or WAV expected)")
	}
	defer C.echo_free(unsafe.Pointer(p))
	return floats(p, n), float64(rate), nil
}

// Fingerprint computes the hashes of audio at any sample rate.
func Fingerprint(samples []float32, rate float64) []Hash {
	if len(samples) == 0 {
		return nil
	}
	ptr := (*C.float)(unsafe.Pointer(&samples[0]))
	n := C.echo_fingerprint(ptr, C.int64_t(len(samples)), C.double(rate), nil, 0)
	if n == 0 {
		return nil
	}
	out := make([]Hash, int(n))
	C.echo_fingerprint(ptr, C.int64_t(len(samples)), C.double(rate), (*C.echo_hash)(unsafe.Pointer(&out[0])), n)
	return out
}

// Index is an immutable, searchable index.
type Index struct{ p *C.echo_index }

func wrap(p *C.echo_index) *Index {
	ix := &Index{p}
	runtime.SetFinalizer(ix, func(ix *Index) { C.echo_index_free(ix.p) })
	return ix
}

// Load reads an index written by echo-cli or Build.Save.
func Load(path string) (*Index, error) {
	cs := C.CString(path)
	defer C.free(unsafe.Pointer(cs))
	p := C.echo_index_load(cs)
	if p == nil {
		return nil, errors.New("cannot load index " + path)
	}
	return wrap(p), nil
}

// Tracks is the number of tracks in the index.
func (ix *Index) Tracks() int { return int(C.echo_index_tracks(ix.p)) }

// Postings is the number of (hash, track, time) entries.
func (ix *Index) Postings() uint64 { return uint64(C.echo_index_postings(ix.p)) }

func matches(m []C.echo_match, n C.int) []Match {
	out := make([]Match, int(n))
	for i := range out {
		out[i] = Match{uint32(m[i].track), uint32(m[i].score), float32(m[i].offset), float32(m[i].speed)}
	}
	return out
}

// Query searches with audio; speedSearch also tries playback speeds 0.90-1.10.
func (ix *Index) Query(samples []float32, rate float64, speedSearch bool, k int) []Match {
	if len(samples) == 0 || k <= 0 {
		return nil
	}
	m := make([]C.echo_match, k)
	s := C.int(0)
	if speedSearch {
		s = 1
	}
	n := C.echo_query(ix.p, (*C.float)(unsafe.Pointer(&samples[0])), C.int64_t(len(samples)), C.double(rate), s, &m[0], C.int(k))
	runtime.KeepAlive(samples)
	return matches(m, n)
}

// QueryHashes searches with an already computed fingerprint.
func (ix *Index) QueryHashes(h []Hash, k int) []Match {
	if len(h) == 0 || k <= 0 {
		return nil
	}
	m := make([]C.echo_match, k)
	n := C.echo_query_hashes(ix.p, (*C.echo_hash)(unsafe.Pointer(&h[0])), C.int64_t(len(h)), &m[0], C.int(k))
	runtime.KeepAlive(h)
	return matches(m, n)
}

// Build makes an index from fingerprints (track ids follow their order) and optionally saves it.
func Build(prints [][]Hash, save string) (*Index, error) {
	b := C.echo_builder_new()
	for _, h := range prints {
		var ptr *C.echo_hash
		if len(h) > 0 {
			ptr = (*C.echo_hash)(unsafe.Pointer(&h[0]))
		}
		if C.echo_builder_add_hashes(b, ptr, C.int64_t(len(h))) < 0 {
			C.echo_builder_free(b)
			return nil, errors.New("index full")
		}
	}
	if save != "" {
		cs := C.CString(save)
		rc := C.echo_builder_save(b, cs)
		C.free(unsafe.Pointer(cs))
		if rc != 0 {
			C.echo_builder_free(b)
			return nil, errors.New("cannot write " + save)
		}
	}
	return wrap(C.echo_builder_finish(b)), nil
}
