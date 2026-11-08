package main

import (
	"bytes"
	"encoding/binary"
	"encoding/json"
	"math"
	"math/rand"
	"mime/multipart"
	"net/http"
	"net/http/httptest"
	"testing"

	"github.com/YUStulinu/Echo/server/engine"
)

// song makes synthetic music: random notes with harmonics and a decaying envelope.
func song(seed int64, seconds, rate float64) []float32 {
	rng := rand.New(rand.NewSource(seed))
	x := make([]float32, int(seconds*rate))
	for t := 0.0; t < seconds; {
		l := 0.12 + 0.28*rng.Float64()
		for v := 0; v < 1+rng.Intn(3); v++ {
			f0 := 110 * math.Pow(2, float64(rng.Intn(36))/12)
			a, b := int(t*rate), min(len(x), int((t+l)*rate))
			for i := a; i < b; i++ {
				tt := float64(i-a) / rate
				s := 0.0
				for h := 1.0; h <= 3; h++ {
					s += math.Sin(2*math.Pi*f0*h*tt) / h
				}
				x[i] += float32(0.2 * math.Exp(-6*tt) * s)
			}
		}
		t += l
	}
	return x
}

func TestEngineFindsAnExcerpt(t *testing.T) {
	var prints [][]engine.Hash
	songs := make([][]float32, 10)
	for i := range songs {
		songs[i] = song(int64(10+i), 20, 16000)
		prints = append(prints, engine.Fingerprint(songs[i], 16000))
	}
	ix, err := engine.Build(prints, "")
	if err != nil {
		t.Fatal(err)
	}
	if ix.Tracks() != 10 {
		t.Fatalf("tracks %d", ix.Tracks())
	}
	q := songs[4][16000*6 : 16000*11]
	m := ix.Query(q, 16000, false, 3)
	if len(m) == 0 || m[0].Track != 4 || math.Abs(float64(m[0].Offset)-6) > 0.1 {
		t.Fatalf("got %+v", m)
	}
}

func newStore(t *testing.T) *Store {
	s, err := Open(t.TempDir(), Fixed(20))
	if err != nil {
		t.Fatal(err)
	}
	for i := 0; i < 3; i++ {
		if _, err := s.Add(Track{Title: "song " + string(rune('A'+i)), Artist: "synth"}, song(int64(100+i), 20, 22050), 22050); err != nil {
			t.Fatal(err)
		}
	}
	return s
}

func TestStoreAddsIdentifiesAndPersists(t *testing.T) {
	s := newStore(t)
	q := song(101, 20, 22050)[22050*3 : 22050*8]
	r := s.Identify(q, 22050, false)
	if !r.Match || r.Track.Title != "song B" || r.Track.Source != "added" {
		t.Fatalf("got %+v", r)
	}
	if r := s.Identify(song(999, 5, 22050), 22050, false); r.Match {
		t.Fatalf("an unknown piece matched: %+v (track %+v)", r, r.Track)
	}
	again, err := Open(s.dir, Fixed(20))
	if err != nil {
		t.Fatal(err)
	}
	if r := again.Identify(q, 22050, false); !r.Match || r.Track.Title != "song B" {
		t.Fatalf("after reopening: %+v", r)
	}
	if got := again.Search("song c", 10); len(got) != 1 || got[0].ID != 2 {
		t.Fatalf("search: %+v", got)
	}
}

func TestHTTPIdentifyPCMAndAddTrack(t *testing.T) {
	s := newStore(t)
	srv := httptest.NewServer(routes(s, ""))
	defer srv.Close()
	q := song(102, 20, 22050)[22050*10 : 22050*15]
	var body bytes.Buffer
	for _, v := range q {
		_ = binary.Write(&body, binary.LittleEndian, int16(max(-32768, min(32767, v*32767))))
	}
	resp, err := http.Post(srv.URL+"/api/identify?rate=22050", "application/octet-stream", &body)
	if err != nil {
		t.Fatal(err)
	}
	var r Result
	_ = json.NewDecoder(resp.Body).Decode(&r)
	resp.Body.Close()
	if !r.Match || r.Track.Title != "song C" || math.Abs(float64(r.Offset)-10) > 0.1 {
		t.Fatalf("got %+v", r)
	}
	// Too short.
	resp, _ = http.Post(srv.URL+"/api/identify?rate=22050", "application/octet-stream", bytes.NewReader(make([]byte, 100)))
	if resp.StatusCode != http.StatusBadRequest {
		t.Fatalf("status %d for 50 samples", resp.StatusCode)
	}
	resp.Body.Close()
	// A WAV upload adds a track.
	var mp bytes.Buffer
	w := multipart.NewWriter(&mp)
	_ = w.WriteField("title", "new one")
	fw, _ := w.CreateFormFile("file", "x.wav")
	_, _ = fw.Write(wav(song(103, 15, 16000), 16000))
	w.Close()
	resp, err = http.Post(srv.URL+"/api/tracks", w.FormDataContentType(), &mp)
	if err != nil || resp.StatusCode != http.StatusCreated {
		t.Fatalf("add: %v %d", err, resp.StatusCode)
	}
	resp.Body.Close()
	if r := s.Identify(song(103, 15, 16000)[16000*2:16000*7], 16000, false); !r.Match || r.Track.Title != "new one" {
		t.Fatalf("added track not found: %+v", r)
	}
}

func wav(x []float32, rate int) []byte {
	var b bytes.Buffer
	n := len(x)
	b.WriteString("RIFF")
	_ = binary.Write(&b, binary.LittleEndian, uint32(36+2*n))
	b.WriteString("WAVEfmt ")
	_ = binary.Write(&b, binary.LittleEndian, []uint32{16})
	_ = binary.Write(&b, binary.LittleEndian, []uint16{1, 1})
	_ = binary.Write(&b, binary.LittleEndian, []uint32{uint32(rate), uint32(2 * rate)})
	_ = binary.Write(&b, binary.LittleEndian, []uint16{2, 16})
	b.WriteString("data")
	_ = binary.Write(&b, binary.LittleEndian, uint32(2*n))
	for _, v := range x {
		_ = binary.Write(&b, binary.LittleEndian, int16(max(-32768, min(32767, v*32767))))
	}
	return b.Bytes()
}

func TestThresholdsInterpolate(t *testing.T) {
	th := Thresholds{Lengths: []float64{3, 5, 10}, Plain: []float64{12, 14, 18}, Search: []float64{16, 20, 30}}
	cases := []struct {
		secs   float64
		search bool
		want   uint32
	}{{2, false, 12}, {3, false, 12}, {4, false, 13}, {7.5, false, 16}, {10, false, 18}, {30, false, 18}, {5, true, 20}, {7.5, true, 25}}
	for _, c := range cases {
		if got := th.At(c.secs, c.search); got != c.want {
			t.Errorf("At(%v, %v) = %d, want %d", c.secs, c.search, got, c.want)
		}
	}
	if Fixed(9).At(100, true) != 9 {
		t.Error("fixed threshold")
	}
}
