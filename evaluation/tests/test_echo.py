"""Tests of the degradations and of the C++ core through ctypes (no FMA data needed)."""
from __future__ import annotations

import numpy as np
import pytest

from echo_eval import degrade
from echo_eval.engine import HASH_DTYPE, Index, fingerprint
from echo_eval.scaling import shifted


def song(seed: int, seconds: float, rate: float) -> np.ndarray:
    rng = np.random.default_rng(seed)
    x = np.zeros(int(seconds * rate), np.float32)
    t = 0.0
    while t < seconds:
        length = 0.12 + 0.28 * rng.random()
        for _ in range(1 + rng.integers(3)):
            f0 = 110 * 2 ** (rng.integers(36) / 12)
            a, b = int(t * rate), min(len(x), int((t + length) * rate))
            tt = np.arange(b - a) / rate
            x[a:b] += (0.2 * np.exp(-6 * tt) * sum(np.sin(2 * np.pi * f0 * h * tt) / h for h in (1, 2, 3))).astype(np.float32)
        t += length
    return x


def test_noise_has_the_asked_snr():
    rng = np.random.default_rng(0)
    x = song(1, 5, 16000)
    y = degrade.add_noise(x, 5, rng)
    snr = 10 * np.log10(degrade.power(x) / degrade.power(y - x))
    assert snr == pytest.approx(5, abs=0.05)
    # Pink: more energy at low frequencies than white noise.
    n = degrade.pink(1 << 16, rng)
    spec = np.abs(np.fft.rfft(n)) ** 2
    assert spec[100:1000].mean() > 10 * spec[10000:20000].mean()


def test_speed_changes_length_and_pitch():
    rate = 16000
    t = np.arange(rate) / rate
    x = np.sin(2 * np.pi * 1000 * t).astype(np.float32)
    y = degrade.speed(x, 1.05)
    assert len(y) == pytest.approx(len(x) / 1.05, abs=2)
    f = np.argmax(np.abs(np.fft.rfft(y))) * rate / len(y)
    assert f == pytest.approx(1050, abs=3)


def test_mp3_round_trip_keeps_the_sound():
    x = song(2, 4, 44100)
    y, kbps = degrade.mp3(x, 44100, 0.9)
    assert 8 < kbps < 400
    n = min(len(x), len(y))
    # Encoder delay shifts the signal; compare spectra, not samples.
    a, b = np.abs(np.fft.rfft(x[:n])), np.abs(np.fft.rfft(y[:n]))
    assert np.corrcoef(a[: n // 8], b[: n // 8])[0, 1] > 0.9


def test_room_is_band_limited_and_normalised():
    rng = np.random.default_rng(1)
    x = song(3, 4, 16000)
    y = degrade.room(x, 16000, rng)
    assert len(y) == len(x) and np.max(np.abs(y)) == pytest.approx(0.5)


def test_index_finds_excerpts_through_ctypes():
    rate = 22050
    songs = [song(10 + i, 20, rate) for i in range(8)]
    ix = Index.build([fingerprint(s, rate) for s in songs])
    assert ix.tracks == 8 and ix.postings > 0
    q = songs[5][rate * 4 : rate * 9]
    m = ix.query(q, rate)
    assert m[0][0] == 5 and abs(m[0][2] - 4) < 0.1
    fast = degrade.speed(songs[2][rate * 3 : rate * 13], 1.03)
    assert ix.query(fast, rate, speed_search=True)[0][0] == 2


def test_shifted_fingerprints_keep_gaps_and_change_hashes():
    h = np.zeros(3, HASH_DTYPE)
    h["hash"] = [(10 << 15) | (20 << 6) | 5, (500 << 15) | (505 << 6) | 63, (4 << 15) | (4 << 6) | 1]
    h["time"] = [1, 2, 3]
    s = shifted(h, 10)
    assert list(s["hash"] & 63) == [5, 63, 1]
    assert list((s["hash"] >> 15) & 511) == [20, 4 + (496 + 10) % 508, 14]
    assert list(s["time"]) == [1, 2, 3]
