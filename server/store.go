package main

import (
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"

	"github.com/YUStulinu/Echo/server/engine"
)

// Track is one entry of the catalogue.
type Track struct {
	ID      int    `json:"id"`
	FMA     int    `json:"fma_id,omitempty"`
	Title   string `json:"title"`
	Artist  string `json:"artist"`
	Album   string `json:"album,omitempty"`
	Genre   string `json:"genre,omitempty"`
	License string `json:"license,omitempty"`
	URL     string `json:"url,omitempty"`
	Source  string `json:"source"` // "base" (built offline) or "added" (through the API)
}

// A segment is one immutable index and the catalogue ids of its tracks.
type segment struct {
	ix  *engine.Index
	ids []int
}

// Store keeps the catalogue and the index: a base segment built offline by echo-cli, and a live
// segment holding tracks added through the API, rebuilt (it is small) on every addition and
// saved next to the base so it survives restarts.
type Store struct {
	mu       sync.RWMutex
	dir      string
	tracks   []Track
	base     *segment
	live     *segment
	liveHash [][]engine.Hash
	Min      Thresholds
}

func readJSON(path string, v any) error {
	b, err := os.ReadFile(path)
	if err != nil {
		return err
	}
	return json.Unmarshal(b, v)
}

func writeJSON(path string, v any) error {
	b, err := json.MarshalIndent(v, "", " ")
	if err != nil {
		return err
	}
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, b, 0o644); err != nil {
		return err
	}
	return os.Rename(tmp, path)
}

// Open loads data/catalogue.json + data/index.bin (if present) and the live segment.
func Open(dir string, min Thresholds) (*Store, error) {
	s := &Store{dir: dir, Min: min}
	if _, err := os.Stat(filepath.Join(dir, "index.bin")); err == nil {
		ix, err := engine.Load(filepath.Join(dir, "index.bin"))
		if err != nil {
			return nil, err
		}
		if err := readJSON(filepath.Join(dir, "catalogue.json"), &s.tracks); err != nil {
			return nil, fmt.Errorf("catalogue: %w", err)
		}
		if len(s.tracks) != ix.Tracks() {
			return nil, fmt.Errorf("catalogue has %d tracks, index %d", len(s.tracks), ix.Tracks())
		}
		ids := make([]int, len(s.tracks))
		for i := range s.tracks {
			s.tracks[i].ID, s.tracks[i].Source, ids[i] = i, "base", i
		}
		s.base = &segment{ix, ids}
	}
	var added []Track
	if err := readJSON(filepath.Join(dir, "added.json"), &added); err == nil && len(added) > 0 {
		hashes, err := readHashes(filepath.Join(dir, "added.hashes"), len(added))
		if err != nil {
			return nil, err
		}
		for i := range added {
			added[i].ID, added[i].Source = len(s.tracks), "added"
			s.tracks = append(s.tracks, added[i])
		}
		s.liveHash = hashes
		if err := s.rebuildLive(); err != nil {
			return nil, err
		}
	}
	return s, nil
}

func (s *Store) rebuildLive() error {
	if len(s.liveHash) == 0 {
		s.live = nil
		return nil
	}
	ix, err := engine.Build(s.liveHash, "")
	if err != nil {
		return err
	}
	ids := make([]int, len(s.liveHash))
	first := len(s.tracks) - len(s.liveHash)
	for i := range ids {
		ids[i] = first + i
	}
	s.live = &segment{ix, ids}
	return nil
}

func writeHashes(path string, all [][]engine.Hash) error {
	f, err := os.Create(path + ".tmp")
	if err != nil {
		return err
	}
	for _, h := range all {
		if err := binary.Write(f, binary.LittleEndian, uint32(len(h))); err != nil {
			f.Close()
			return err
		}
		if err := binary.Write(f, binary.LittleEndian, h); err != nil {
			f.Close()
			return err
		}
	}
	if err := f.Close(); err != nil {
		return err
	}
	return os.Rename(path+".tmp", path)
}

func readHashes(path string, n int) ([][]engine.Hash, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	out := make([][]engine.Hash, n)
	for i := range out {
		var k uint32
		if err := binary.Read(f, binary.LittleEndian, &k); err != nil {
			return nil, fmt.Errorf("%s: %w", path, err)
		}
		out[i] = make([]engine.Hash, k)
		if err := binary.Read(f, binary.LittleEndian, out[i]); err != nil {
			return nil, fmt.Errorf("%s: %w", path, err)
		}
	}
	if _, err := f.Read(make([]byte, 1)); err != io.EOF {
		return nil, errors.New(path + ": does not match added.json")
	}
	return out, nil
}

// Add fingerprints a track and makes it searchable at once.
func (s *Store) Add(t Track, samples []float32, rate float64) (Track, error) {
	h := engine.Fingerprint(samples, rate)
	if len(h) < 50 {
		return Track{}, errors.New("too little audio to fingerprint (a few seconds of music at least)")
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	t.ID, t.Source = len(s.tracks), "added"
	s.tracks = append(s.tracks, t)
	s.liveHash = append(s.liveHash, h)
	if err := s.rebuildLive(); err != nil {
		s.tracks, s.liveHash = s.tracks[:len(s.tracks)-1], s.liveHash[:len(s.liveHash)-1]
		return Track{}, err
	}
	added := s.tracks[len(s.tracks)-len(s.liveHash):]
	if err := writeHashes(filepath.Join(s.dir, "added.hashes"), s.liveHash); err != nil {
		return Track{}, err
	}
	if err := writeJSON(filepath.Join(s.dir, "added.json"), added); err != nil {
		return Track{}, err
	}
	return t, nil
}

// Result of an identification.
type Result struct {
	Match       bool    `json:"match"`
	Track       *Track  `json:"track,omitempty"`
	Score       uint32  `json:"score"`
	RunnerUp    uint32  `json:"runner_up_score"`
	MinScore    uint32  `json:"min_score"`
	Offset      float32 `json:"offset_s"`
	Speed       float32 `json:"speed"`
	QuerySecs   float64 `json:"query_seconds"`
	SearchMs    float64 `json:"search_ms"`
	IndexTracks int     `json:"index_tracks"`
}

// Identify searches every segment and keeps the best answer; it is a match when its score
// reaches the threshold for its length and mode (calibrated on tracks not in the index).
func (s *Store) Identify(samples []float32, rate float64, speedSearch bool) Result {
	s.mu.RLock()
	defer s.mu.RUnlock()
	t0 := time.Now()
	type cand struct {
		id int
		m  engine.Match
	}
	var all []cand
	for _, seg := range []*segment{s.base, s.live} {
		if seg == nil {
			continue
		}
		for _, m := range seg.ix.Query(samples, rate, speedSearch, 5) {
			all = append(all, cand{seg.ids[m.Track], m})
		}
	}
	sort.Slice(all, func(i, j int) bool { return all[i].m.Score > all[j].m.Score })
	secs := float64(len(samples)) / rate
	r := Result{MinScore: s.Min.At(secs, speedSearch), QuerySecs: secs, SearchMs: float64(time.Since(t0).Microseconds()) / 1000, IndexTracks: len(s.tracks)}
	if len(all) > 0 {
		r.Score, r.Offset, r.Speed = all[0].m.Score, all[0].m.Offset, all[0].m.Speed
		if len(all) > 1 {
			r.RunnerUp = all[1].m.Score
		}
		if r.Score >= r.MinScore {
			t := s.tracks[all[0].id]
			r.Match, r.Track = true, &t
		}
	}
	return r
}

// Search lists catalogue entries whose title or artist contains q (case-insensitive).
func (s *Store) Search(q string, limit int) []Track {
	s.mu.RLock()
	defer s.mu.RUnlock()
	q = strings.ToLower(q)
	var out []Track
	for _, t := range s.tracks {
		if q == "" || strings.Contains(strings.ToLower(t.Title), q) || strings.Contains(strings.ToLower(t.Artist), q) {
			out = append(out, t)
			if len(out) == limit {
				break
			}
		}
	}
	return out
}

// Stats describes the index.
func (s *Store) Stats() map[string]any {
	s.mu.RLock()
	defer s.mu.RUnlock()
	st := map[string]any{"tracks": len(s.tracks), "added": len(s.liveHash), "min_score_5s": s.Min.At(5, false)}
	if s.base != nil {
		st["base_postings"] = s.base.ix.Postings()
	}
	return st
}
