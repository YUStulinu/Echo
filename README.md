# Echo

Recognises a song from a few seconds of audio, in the manner of Shazam. It finds spectrogram
peaks, pairs them into combinatorial hashes, and looks them up in an inverted index, where a
match is a pile of hashes agreeing on one time offset. The parts:

* **C++ core.** Decoding (MP3, WAV), fingerprinting, the index and the matching. It is exposed
  through a C interface (`core/include/echo.h`).
* **Go server.** The HTTP API and the index: a base index built offline, plus tracks added
  through the API, kept and searched alongside it. It calls the C++ core through cgo.
* **Python evaluation.** Degraded queries (noise, MP3, speed, a simulated room), recognition and
  false-match rates, threshold calibration, and search time against index size. It calls the C++
  core through ctypes.
* **TypeScript page.** It listens to the microphone and names the song.

```
core/         C++: dsp (resampling, FFT), fingerprint, index + search, decode, C API, echo-cli, tests
server/       Go: HTTP API, catalogue, index segments, thresholds; engine/ = cgo binding
evaluation/   Python: prepare (split + index), degrade, evaluate, scaling, tests
web/          TypeScript: microphone page (AudioWorklet), helpers + tests
results/      evaluation.json, threshold.json, scaling.json, index_build.json
docs/         figures
```

## How it works

1. **Audio to 8 kHz mono.** A polyphase windowed-sinc resampler does the conversion. Rational
   rate ratios such as 44.1 → 8 kHz (80/441) get their filter taps precomputed per phase.
2. **Spectrogram.** A 1024-point FFT (128 ms) with a 256-sample hop (32 ms), giving 512 bins of
   7.8 Hz.
3. **Peaks.** A peak is the largest value within ±6 frames and ±10 bins: a 2-D maximum filter,
   separable, using van Herk / Gil-Werman, about three comparisons per value. It must also stand
   10 dB above its frame's median. At most 25 peaks per second are kept, the strongest, so loud
   and quiet music give fingerprints of similar size.
4. **Hashes.** Each peak (the anchor) is paired with the next 6 peaks within 2 s and ±127 bins.
   The hash is the anchor bin (9 bits), the target bin (9 bits) and the gap (6 bits): 24 bits.
   Each hash is stored with the anchor's time. That gives about 140 hashes per second of music.
5. **Index.** It is CSR: an offset table over all 2²⁴ hashes, and one array of 32-bit postings
   (18 bits of track, 14 bits of time). Up to 262,144 tracks of up to 8.7 minutes fit.
6. **Search.** Each query hash votes for (track, track time − query time). A track's score is
   its best offset's votes plus the offsets either side. A match is the best track if its score
   reaches a threshold that depends on the query's length; see below.
7. **Speed search (optional).** It handles audio played too fast or too slow, such as a radio
   speed-up or a turntable. The query is resampled once to 8 kHz, then treated as if played at
   each speed from 0.90 to 1.10 in steps of 0.01. That is 21 searches, and the best one wins.

## Data

The data is **FMA small** from the Free Music Archive (Defferrard et al., ISMIR 2017): 8,000
clips of 30 s across eight genres. Each track is under the licence its artist chose, mostly
Creative Commons. The audio is not in this repository. `evaluation/echo_eval/prepare.py` expects
`fma_small.zip` and `fma_metadata.zip` (7.7 GB) unpacked in `data/`.

**The split is by artist, not by track.** FMA holds the same recording under several ids:
re-uploads, "Album Version" twins, instrumental and vocal versions, remixes. A first split by
track left 46 of the 1,000 "unknown" tracks matching an indexed one, with scores up to 4,469.
They were duplicates, not false matches. With every artist wholly on one side of the split:

* 7,000 tracks are indexed (2 of them do not decode);
* 501 tracks by other artists are kept for calibration;
* 499 tracks by yet other artists are kept to measure false matches.

Building the index: fingerprinting 7,000 tracks (58 hours of audio) takes 68 s on 16 threads,
about 3,100× real time. Building the index takes 3.4 s. It has 29.5 M postings, and the file is
177 MB.

## Results

All of this is in `results/`. Measured on a 16-thread CPU (Windows 11, MSVC); one query at a
time per thread, 12 threads in parallel.

### Method

* **Queries.** 400 indexed tracks, each with a random 10 s window. The 3 s and 5 s queries are
  the start of that window. Each window is degraded several ways.
* **Degradations:**
  * **Noise:** pink noise at a given SNR.
  * **MP3:** encoded at about 56 kbit/s and decoded again.
  * **Speed:** both pitch and tempo changed by a random 0.5–2% or 2–5%, up or down. The speeds
    are random, so the speed search's 1% grid gets no help from the test.
  * **Room:** a simulated room, described below.
* **Recognised** means the right track was found with a score above the threshold.
* **Thresholds.** They are calibrated only on the 501 calibration tracks: the lowest score that
  at most 1% of their queries reach, one threshold per length and mode. They are 11 / 12 / 13
  votes for 3 / 5 / 10 s, and 14 / 15 / 19 with the speed search, which tries 21 times and so
  gives an absent track more chances. The server uses the same table, interpolating for other
  lengths.

### Recognition rate by query length and noise

| condition | 3 s | 5 s | 10 s |
|---|---:|---:|---:|
| clean | 99.5% | 99.5% | 99.8% |
| pink noise, SNR 15 dB | 98.5% | 99.2% | 99.5% |
| 10 dB | 96.8% | 98.0% | 99.0% |
| 5 dB | 94.0% | 97.0% | 97.5% |
| 0 dB | 85.8% | 91.5% | 95.0% |
| −5 dB | 59.0% | 71.2% | 84.2% |
| MP3, ~56 kbit/s | 99.8% | 99.8% | 99.5% |
| simulated room (below) | 82.5% | 94.2% | 98.2% |
| speed ±0.5–2% | 28.0% | 43.2% | 60.8% |
| speed ±2–5% | 0.0% | 0.2% | 0.8% |
| speed ±0.5–2%, with speed search | 98.5% | 99.2% | 99.2% |
| speed ±2–5%, with speed search | 98.5% | 99.2% | 99.2% |

![recognition](docs/recognition.png)

* **Clean queries.** The 0.2–0.5% of clean queries "wrongly" matched are two tracks the index
  holds twice, under different ids by the same artist: "Bird Of Prey" with "Bird Of Prey (Album
  Version)", and "Glimmer" with "Glimmer (Album Version)". The answer is the same recording, so
  clean recognition is effectively complete.
* **Noise.** Peaks survive noise well. At 0 dB, the noise as loud as the music, a 10 s query is
  still recognised 95% of the time. Length matters most when it is hard: at −5 dB, 59% at 3 s
  but 84% at 10 s.
* **The simulated room** chains a small speaker and a phone microphone (150 Hz–7 kHz),
  reverberation with RT60 of 0.5 s and a direct-to-reverberant ratio near 0 dB, and pink noise at
  10 dB. This is a simulation: I have no way of playing music and recording it in a real room
  here. Short queries suffer most, 82.5% at 3 s.
* **Speed is the weak point of this kind of fingerprint.** Peak frequencies and time gaps both
  scale with speed, so a 2% speed-up moves a 1.5 kHz peak by 4 bins and the hashes no longer
  agree. Above 2%, nothing is found. The speed search brings both ranges back to about 99%, at
  about 15× the cost (180 ms instead of 12 ms for a 3 s query). It is therefore an option
  (`?speed=1`), not the default.
* **Offset.** For clean queries, the position found in the track is off by a median of 8 ms.

### False matches on tracks not in the database

These are the 499 unknown tracks, by artists with nothing indexed, under the same 36 conditions
and lengths: 17,964 queries.

* **Overall:** 1.02% are called a match, against 0.75% on the calibration tracks the thresholds
  were set on. Per cell it ranges from 0.2% to 2.2%. Longer clean queries are a little worse: 2.0%
  at 10 s against 1.2% at 3 s.
* **One track gives the highest scores.** "Mystic riddim" by Volfoniq (unknown) matches "Manifesto"
  by Bankil (indexed) with up to 164 votes, in nearly every condition. That is not chance. In
  reggae a riddim is an instrumental that many artists sing over, and both come from the same
  label: Bankil's album is called "Money No Mystic". The audio really is shared. It still counts
  as a false match in the numbers above. Without it, the overall rate is 0.86%.
* **Most unknown queries score low.** The median is 6 votes and the 99th percentile 13, so the
  thresholds sit at the edge of chance agreement. Raising them trades recognition for fewer false
  matches. A threshold set at 0.1% instead of 1% would need a calibration set ten times larger to
  estimate.

### Search time against index size

These are 5 s queries, the search alone, median of 200 queries. A whole 5 s query, fingerprinting
included, takes about 11 ms on one thread against the 7,000-track index.

| tracks | hours | postings | index in memory | clean | noise 5 dB | p95 (clean) |
|---:|---:|---:|---:|---:|---:|---:|
| 500 | 4 | 2.1 M | 72 MB | 0.24 ms | 0.20 ms | 0.6 ms |
| 1,000 | 8 | 4.2 M | 80 MB | 0.45 ms | 0.38 ms | 1.2 ms |
| 2,000 | 17 | 8.5 M | 96 MB | 0.99 ms | 0.85 ms | 3.1 ms |
| 4,000 | 33 | 16.9 M | 128 MB | 1.80 ms | 1.56 ms | 6.2 ms |
| 7,000 | 58 | 29.5 M | 177 MB | 3.41 ms | 2.86 ms | 12.8 ms |
| 14,000\* | 117 | 59 M | 289 MB | 5.10 ms | 4.56 ms | 14.8 ms |
| 28,000\* | 233 | 118 M | 514 MB | 7.34 ms | 6.27 ms | 18.2 ms |
| 56,000\* | 467 | 236 M | 965 MB | 12.6 ms | 11.8 ms | 28.0 ms |

\* Synthetic. These are copies of the 7,000 real fingerprints with every frequency bin shifted:
new hashes with the same statistics, not music. They show how the cost grows; recognition on
them stayed at 99%.

![scaling](docs/scaling.png)

* **Growth.** Search time grows linearly with the real index, because every posting of a query
  hash is visited. It grows more slowly with the synthetic copies, because the shifted hashes
  spread over more of the hash space.
* **The fixed cost.** The 64 MB offset table, one entry per possible hash, is a fixed cost that
  dominates small indexes.
* **Through the HTTP API.** A query is about 35 ms on a 5 s WAV upload, decoding included.

Two performance bugs were found by measuring:

* **Index build.** Building the index took 213 s instead of 3. A `reserve()` of the exact size
  on every added track made the posting array reallocate, and copy itself, 7,000 times.
* **Fingerprinting.** It was 55 ms for a 5 s query, mostly resampling. Polyphase filter banks,
  partial sums the compiler can vectorise, cached FFT tables, peak picking on power instead of
  dB, and the van Herk maximum filter brought it to 10–15 ms, with identical hashes.

## Running it

```bash
cmake -S . -B build && cmake --build build --config Release && ctest --test-dir build -C Release
python -m venv .venv && .venv/Scripts/pip install -r evaluation/requirements.txt     # .venv/bin on Linux
# put fma_small.zip and fma_metadata.zip in data/ and unzip them there, then:
cd evaluation
../.venv/Scripts/python -m echo_eval.prepare      # split, index.bin, catalogue.json (about 1.5 min)
../.venv/Scripts/python -m echo_eval.evaluate     # about 10 min; writes results/threshold.json
../.venv/Scripts/python -m echo_eval.scaling
```

The server needs cgo, so gcc must be on the PATH (on Windows, MSYS2 UCRT64's gcc).

```bash
cd server && go run . -data ../data             # :8730, thresholds from results/threshold.json
cd web && npm install && npm run dev            # :5181, open it and press Listen
```

API:

* `POST /api/identify?rate=16000` takes raw 16-bit mono PCM (`&format=f32` for floats,
  `&speed=1` for the speed search). Any other body is taken as an MP3 or WAV file.
* `GET /api/tracks?q=` searches the catalogue.
* `POST /api/tracks` (multipart: file, title, artist) adds a song. It is searchable at once and
  kept across restarts.

The page:

* It asks for the microphone with the browser's voice processing off. Echo cancellation and noise
  suppression treat music as noise.
* It sends the last 3, 5, 7 and then 10 seconds, downsampled to 16 kHz, and stops at the first
  confident match.
* I could only test it with a file upload. It names the track, the offset and the evidence.
  Listening through a microphone needs someone to play music to it.

## Tests

* **C++ (ctest),** on synthetic music: the FFT against a DFT, the resampler (tone kept, aliasing
  removed), fingerprints stable under gain, search finding the right track and offset at 0 dB
  SNR, an unknown piece scoring low, the speed search, the index saved and reloaded, and WAV
  decoding.
* **Go:** the engine through cgo, the store (adding, identifying, persistence, catalogue search),
  HTTP with raw PCM and a WAV upload, and threshold interpolation.
* **Python:** the noise SNR and pinkness, speed (length and pitch), the MP3 round trip, the room
  chain, the index through ctypes, and the synthetic copies used for scaling.
* **TypeScript:** downsampling, PCM encoding, the rolling recorder, and the checkpoints.

CI runs all of it on Ubuntu, and the C++ also on Windows.

## Credits and licences

* Music: the Free Music Archive dataset (Defferrard, Benzi, Vandergheynst, Bresson, "FMA: A
  Dataset for Music Analysis", ISMIR 2017). Metadata is under CC BY 4.0, and each audio track is
  under its artist's licence. Only fingerprints and identifiers are derived here; no audio is
  redistributed.
* Method: Avery Wang, "An Industrial-Strength Audio Search Algorithm" (ISMIR 2003).
* MP3 decoding: minimp3 by lieff (CC0), in `third_party/`.
* Code: MIT.

---

[Commit history](https://github.com/YUStulinu/Echo/commits/main/) · [Contributors](https://github.com/YUStulinu/Echo/graphs/contributors)
