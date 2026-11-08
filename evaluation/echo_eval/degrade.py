"""Degraded versions of audio clips, as a phone might hear them.

* noise: pink noise (1/f, like most real background noise) at a given SNR
* MP3: encoded and decoded again at a low bit rate (libsndfile / LAME)
* speed: played faster or slower (pitch and tempo together, like a misadjusted turntable or a
  radio station speeding a track up)
* room: a synthetic "played on a speaker, recorded across a room" chain: a small speaker's and a
  phone microphone's band limits, a reverberant room (exponentially decaying noise impulse
  response, given RT60), and background noise. Simulated, not a real recording.
"""
from __future__ import annotations

import io
from fractions import Fraction

import numpy as np
import soundfile as sf
from scipy import signal


def power(x: np.ndarray) -> float:
    return float(np.mean(np.square(x, dtype=np.float64)))


def pink(n: int, rng: np.random.Generator) -> np.ndarray:
    """Pink noise by shaping white noise with 1/sqrt(f) in the frequency domain."""
    spec = np.fft.rfft(rng.standard_normal(n))
    f = np.arange(len(spec))
    f[0] = 1
    y = np.fft.irfft(spec / np.sqrt(f), n)
    return (y / np.sqrt(power(y))).astype(np.float32)


def add_noise(x: np.ndarray, snr_db: float, rng: np.random.Generator) -> np.ndarray:
    noise = pink(len(x), rng) * np.sqrt(power(x) / 10 ** (snr_db / 10))
    return (x + noise).astype(np.float32)


def mp3(x: np.ndarray, rate: float, level: float = 0.9) -> tuple[np.ndarray, float]:
    """MP3 round trip; returns the audio and the bit rate it took (kbit/s). libsndfile's
    compression level runs from 0 (best) to 1; 0.9 is close to its lowest quality."""
    buf = io.BytesIO()
    peak = max(1e-9, float(np.max(np.abs(x))))
    sf.write(buf, x / peak * 0.9, int(rate), format="MP3", subtype="MPEG_LAYER_III", compression_level=level, bitrate_mode="CONSTANT")
    kbps = len(buf.getvalue()) * 8 / 1000 / (len(x) / rate)
    buf.seek(0)
    y, r = sf.read(buf, dtype="float32")
    if y.ndim > 1:
        y = y.mean(axis=1)
    return (y * peak / 0.9).astype(np.float32), kbps


def speed(x: np.ndarray, factor: float) -> np.ndarray:
    """Plays x `factor` times faster (shorter and higher)."""
    frac = Fraction(factor).limit_denominator(200)
    return signal.resample_poly(x, frac.denominator, frac.numerator).astype(np.float32)


def room(x: np.ndarray, rate: float, rng: np.random.Generator, rt60: float = 0.5, snr_db: float = 10) -> np.ndarray:
    # Small speaker: little below 150 Hz; phone microphone and its processing: little above 7 kHz.
    sos = signal.butter(4, [150, min(7000, rate * 0.45)], btype="bandpass", fs=rate, output="sos")
    y = signal.sosfilt(sos, x)
    # Room: direct sound plus exponentially decaying diffuse reverberation (-60 dB at rt60),
    # with a direct-to-reverberant ratio of about 0 dB.
    n = int(rt60 * rate)
    t = np.arange(n) / rate
    tail = rng.standard_normal(n) * np.exp(-6.9 * t / rt60)
    tail[: int(0.005 * rate)] = 0  # first reflections after ~5 ms
    h = tail / np.sqrt(np.sum(tail**2))
    h[0] += 1.0
    y = signal.fftconvolve(y, h)[: len(x)]
    y = add_noise(y.astype(np.float32), snr_db, rng)
    return (y / max(1e-9, float(np.max(np.abs(y)))) * 0.5).astype(np.float32)
