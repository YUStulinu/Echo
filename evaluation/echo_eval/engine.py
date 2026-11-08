"""ctypes binding to the C++ core (build/Release/echo.dll, build/libecho.so or build/libecho.dylib)."""
from __future__ import annotations

import ctypes as C
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]


class Hash(C.Structure):
    _fields_ = [("hash", C.c_uint32), ("time", C.c_uint32)]


class Match(C.Structure):
    _fields_ = [("track", C.c_uint32), ("score", C.c_uint32), ("offset", C.c_float), ("speed", C.c_float)]


HASH_DTYPE = np.dtype([("hash", "<u4"), ("time", "<u4")])


def _library() -> C.CDLL:
    names = {"win32": ["Release/echo.dll", "echo.dll"], "darwin": ["libecho.dylib"]}.get(sys.platform, ["libecho.so"])
    for n in names:
        p = ROOT / "build" / n
        if p.exists():
            return C.CDLL(str(p))
    raise FileNotFoundError("build the C++ core first: cmake -S . -B build && cmake --build build --config Release")


_lib = _library()
_f = C.POINTER(C.c_float)
_lib.echo_frame_rate.restype = C.c_double
_lib.echo_decode.argtypes = [C.c_char_p, C.POINTER(_f), C.POINTER(C.c_double)]
_lib.echo_decode.restype = C.c_int64
_lib.echo_free.argtypes = [C.c_void_p]
_lib.echo_fingerprint.argtypes = [_f, C.c_int64, C.c_double, C.POINTER(Hash), C.c_int64]
_lib.echo_fingerprint.restype = C.c_int64
_lib.echo_builder_new.restype = C.c_void_p
_lib.echo_builder_add_hashes.argtypes = [C.c_void_p, C.POINTER(Hash), C.c_int64]
_lib.echo_builder_add_hashes.restype = C.c_int
_lib.echo_builder_save.argtypes = [C.c_void_p, C.c_char_p]
_lib.echo_builder_finish.argtypes = [C.c_void_p]
_lib.echo_builder_finish.restype = C.c_void_p
_lib.echo_index_load.argtypes = [C.c_char_p]
_lib.echo_index_load.restype = C.c_void_p
_lib.echo_index_free.argtypes = [C.c_void_p]
_lib.echo_index_tracks.argtypes = [C.c_void_p]
_lib.echo_index_tracks.restype = C.c_uint32
_lib.echo_index_postings.argtypes = [C.c_void_p]
_lib.echo_index_postings.restype = C.c_uint64
_lib.echo_query.argtypes = [C.c_void_p, _f, C.c_int64, C.c_double, C.c_int, C.POINTER(Match), C.c_int]
_lib.echo_query.restype = C.c_int
_lib.echo_query_hashes.argtypes = [C.c_void_p, C.POINTER(Hash), C.c_int64, C.POINTER(Match), C.c_int]
_lib.echo_query_hashes.restype = C.c_int

FRAME_RATE = _lib.echo_frame_rate()


def _ptr(x: np.ndarray):
    return x.ctypes.data_as(_f)


def decode(path: str | Path) -> tuple[np.ndarray, float]:
    """Mono float32 samples and the sample rate (empty array if the file cannot be decoded)."""
    p, rate = _f(), C.c_double()
    n = _lib.echo_decode(str(path).encode(), C.byref(p), C.byref(rate))
    if n == 0:
        return np.zeros(0, np.float32), 0.0
    out = np.ctypeslib.as_array(p, shape=(n,)).copy()
    _lib.echo_free(p)
    return out, rate.value


def fingerprint(x: np.ndarray, rate: float) -> np.ndarray:
    x = np.ascontiguousarray(x, np.float32)
    n = _lib.echo_fingerprint(_ptr(x), len(x), rate, None, 0)
    out = np.zeros(n, HASH_DTYPE)
    if n:
        _lib.echo_fingerprint(_ptr(x), len(x), rate, out.ctypes.data_as(C.POINTER(Hash)), n)
    return out


class Index:
    def __init__(self, handle: int):
        if not handle:
            raise RuntimeError("no index")
        self._h = C.c_void_p(handle)

    @staticmethod
    def load(path: str | Path) -> "Index":
        return Index(_lib.echo_index_load(str(path).encode()))

    @staticmethod
    def build(prints: list[np.ndarray], save: str | Path | None = None) -> "Index":
        b = _lib.echo_builder_new()
        for h in prints:
            h = np.ascontiguousarray(h, HASH_DTYPE)
            if _lib.echo_builder_add_hashes(b, h.ctypes.data_as(C.POINTER(Hash)), len(h)) < 0:
                raise RuntimeError("index full")
        if save is not None and _lib.echo_builder_save(b, str(save).encode()) != 0:
            raise RuntimeError(f"cannot write {save}")
        return Index(_lib.echo_builder_finish(b))

    def __del__(self):
        if getattr(self, "_h", None):
            _lib.echo_index_free(self._h)
            self._h = None

    @property
    def tracks(self) -> int:
        return _lib.echo_index_tracks(self._h)

    @property
    def postings(self) -> int:
        return _lib.echo_index_postings(self._h)

    def query(self, x: np.ndarray, rate: float, speed_search: bool = False, k: int = 3) -> list[tuple[int, int, float, float]]:
        x = np.ascontiguousarray(x, np.float32)
        m = (Match * k)()
        n = _lib.echo_query(self._h, _ptr(x), len(x), rate, int(speed_search), m, k)
        return [(m[i].track, m[i].score, m[i].offset, m[i].speed) for i in range(n)]

    def query_hashes(self, h: np.ndarray, k: int = 3) -> list[tuple[int, int, float, float]]:
        h = np.ascontiguousarray(h, HASH_DTYPE)
        m = (Match * k)()
        n = _lib.echo_query_hashes(self._h, h.ctypes.data_as(C.POINTER(Hash)), len(h), m, k)
        return [(m[i].track, m[i].score, m[i].offset, m[i].speed) for i in range(n)]


def read_dump(path: str | Path) -> tuple[list[np.ndarray], np.ndarray]:
    """Fingerprints written by `echo-cli index --dump`: (hashes per track, seconds per track)."""
    b = Path(path).read_bytes()
    n = int.from_bytes(b[:4], "little")
    o, prints, secs = 4, [], np.zeros(n, np.float32)
    for i in range(n):
        k = int.from_bytes(b[o : o + 4], "little")
        secs[i] = np.frombuffer(b, "<f4", 1, o + 4)[0]
        o += 8
        prints.append(np.frombuffer(b, HASH_DTYPE, k, o).copy())
        o += 8 * k
    return prints, secs
