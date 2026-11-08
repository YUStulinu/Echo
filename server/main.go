// echo-server: identifies music from a few seconds of audio.
//
//	echo-server [-data ../data] [-port 8730] [-static ../web/dist] [-min-score N]
//
//	POST /api/identify?rate=16000[&format=f32][&speed=1]   raw mono PCM (int16 LE, or float32)
//	POST /api/identify                                     an MP3 or WAV file (any other type)
//	GET  /api/tracks?q=...                                 the catalogue
//	POST /api/tracks                                       multipart: file, title, artist
//	GET  /api/stats
package main

import (
	"encoding/binary"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"math"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
	"strings"

	"github.com/YUStulinu/Echo/server/engine"
)

const maxBody = 32 << 20

func writeJSONResponse(w http.ResponseWriter, code int, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(code)
	_ = json.NewEncoder(w).Encode(v)
}

func fail(w http.ResponseWriter, code int, err error) {
	writeJSONResponse(w, code, map[string]string{"error": err.Error()})
}

// readAudio reads a request body: raw PCM when ?rate= is given, otherwise an encoded file.
func readAudio(r *http.Request) ([]float32, float64, error) {
	body, err := io.ReadAll(http.MaxBytesReader(nil, r.Body, maxBody))
	if err != nil {
		return nil, 0, err
	}
	q := r.URL.Query()
	if q.Get("rate") == "" {
		return engine.Decode(body)
	}
	rate, err := strconv.ParseFloat(q.Get("rate"), 64)
	if err != nil || rate < 4000 || rate > 192000 {
		return nil, 0, errors.New("rate: a sample rate between 4000 and 192000")
	}
	if q.Get("format") == "f32" {
		if len(body)%4 != 0 {
			return nil, 0, errors.New("float32 body length must be a multiple of 4")
		}
		out := make([]float32, len(body)/4)
		for i := range out {
			out[i] = math.Float32frombits(binary.LittleEndian.Uint32(body[4*i:]))
		}
		return out, rate, nil
	}
	if len(body)%2 != 0 {
		return nil, 0, errors.New("int16 body length must be even")
	}
	out := make([]float32, len(body)/2)
	for i := range out {
		out[i] = float32(int16(binary.LittleEndian.Uint16(body[2*i:]))) / 32768
	}
	return out, rate, nil
}

func routes(s *Store, static string) http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("POST /api/identify", func(w http.ResponseWriter, r *http.Request) {
		samples, rate, err := readAudio(r)
		if err != nil {
			fail(w, http.StatusBadRequest, err)
			return
		}
		if secs := float64(len(samples)) / rate; secs < 1 || secs > 60 {
			fail(w, http.StatusBadRequest, fmt.Errorf("send between 1 and 60 seconds of audio (got %.1f)", secs))
			return
		}
		writeJSONResponse(w, http.StatusOK, s.Identify(samples, rate, r.URL.Query().Get("speed") == "1"))
	})
	mux.HandleFunc("GET /api/tracks", func(w http.ResponseWriter, r *http.Request) {
		writeJSONResponse(w, http.StatusOK, s.Search(r.URL.Query().Get("q"), 50))
	})
	mux.HandleFunc("POST /api/tracks", func(w http.ResponseWriter, r *http.Request) {
		r.Body = http.MaxBytesReader(w, r.Body, maxBody)
		f, _, err := r.FormFile("file")
		if err != nil {
			fail(w, http.StatusBadRequest, errors.New("multipart field 'file' with an MP3 or WAV"))
			return
		}
		defer f.Close()
		data, err := io.ReadAll(f)
		if err != nil {
			fail(w, http.StatusBadRequest, err)
			return
		}
		samples, rate, err := engine.Decode(data)
		if err != nil {
			fail(w, http.StatusBadRequest, err)
			return
		}
		title := strings.TrimSpace(r.FormValue("title"))
		if title == "" {
			fail(w, http.StatusBadRequest, errors.New("a title is needed"))
			return
		}
		t, err := s.Add(Track{Title: title, Artist: strings.TrimSpace(r.FormValue("artist"))}, samples, rate)
		if err != nil {
			fail(w, http.StatusBadRequest, err)
			return
		}
		writeJSONResponse(w, http.StatusCreated, t)
	})
	mux.HandleFunc("GET /api/stats", func(w http.ResponseWriter, r *http.Request) {
		writeJSONResponse(w, http.StatusOK, s.Stats())
	})
	if static != "" {
		mux.Handle("/", http.FileServer(http.Dir(static)))
	}
	return mux
}

func main() {
	data := flag.String("data", "../data", "catalogue.json, index.bin, and where added tracks are kept")
	port := flag.Int("port", 8730, "port")
	static := flag.String("static", "", "serve the built web page from this directory")
	minScore := flag.Uint("min-score", 0, "votes needed to call a match (default: the calibrated thresholds in results/threshold.json)")
	flag.Parse()
	if err := os.MkdirAll(*data, 0o755); err != nil {
		log.Fatal(err)
	}
	min := Fixed(uint32(*minScore))
	if *minScore == 0 {
		t, err := LoadThresholds(filepath.Join(*data, "..", "results", "threshold.json"))
		if err != nil {
			log.Printf("no calibrated thresholds (%v); using 20 votes", err)
			t = Fixed(20)
		}
		min = t
	}
	s, err := Open(*data, min)
	if err != nil {
		log.Fatal(err)
	}
	log.Printf("%d tracks, a 5 s query needs %d votes; listening on http://127.0.0.1:%d", len(s.tracks), min.At(5, false), *port)
	log.Fatal(http.ListenAndServe(fmt.Sprintf("127.0.0.1:%d", *port), routes(s, *static)))
}
