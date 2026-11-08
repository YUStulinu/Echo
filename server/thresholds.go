package main

import (
	"encoding/json"
	"math"
	"os"
	"strconv"
)

// Thresholds: the votes needed to call a match, by query length and mode (with or without a
// speed search), calibrated on tracks that are not in the index so that about 1% of them would
// pass (results/threshold.json). Between calibrated lengths the threshold is interpolated
// linearly; outside, the nearest one is used.
type Thresholds struct {
	Lengths []float64
	Plain   []float64
	Search  []float64
}

// Fixed is one threshold for everything.
func Fixed(n uint32) Thresholds {
	return Thresholds{Lengths: []float64{1}, Plain: []float64{float64(n)}, Search: []float64{float64(n)}}
}

// At returns the threshold for a query of `seconds` of audio.
func (t Thresholds) At(seconds float64, search bool) uint32 {
	v := t.Plain
	if search {
		v = t.Search
	}
	l := t.Lengths
	switch {
	case seconds <= l[0]:
		return uint32(math.Ceil(v[0]))
	case seconds >= l[len(l)-1]:
		return uint32(math.Ceil(v[len(v)-1]))
	}
	for i := 1; i < len(l); i++ {
		if seconds <= l[i] {
			f := (seconds - l[i-1]) / (l[i] - l[i-1])
			return uint32(math.Ceil(v[i-1] + f*(v[i]-v[i-1])))
		}
	}
	return uint32(math.Ceil(v[len(v)-1]))
}

// LoadThresholds reads results/threshold.json as written by the evaluation.
func LoadThresholds(path string) (Thresholds, error) {
	var raw struct {
		Lengths []float64         `json:"lengths"`
		Plain   map[string]uint32 `json:"plain"`
		Search  map[string]uint32 `json:"search"`
	}
	b, err := os.ReadFile(path)
	if err != nil {
		return Thresholds{}, err
	}
	if err := json.Unmarshal(b, &raw); err != nil {
		return Thresholds{}, err
	}
	t := Thresholds{Lengths: raw.Lengths}
	for _, l := range raw.Lengths {
		k := strconv.FormatFloat(l, 'f', -1, 64)
		t.Plain = append(t.Plain, float64(raw.Plain[k]))
		t.Search = append(t.Search, float64(raw.Search[k]))
	}
	if len(t.Lengths) == 0 {
		return Thresholds{}, os.ErrInvalid
	}
	return t, nil
}
