// Audio helpers, apart from the page so they can be tested.

/** Downsamples by averaging (a box filter) for integer ratios, else by linear interpolation
 * after a box filter of the nearest integer width; enough for an 8 kHz fingerprint. */
export function downsample(x: Float32Array, from: number, to: number): Float32Array {
  if (to >= from) return x.slice();
  const ratio = from / to;
  const n = Math.floor(x.length / ratio);
  const out = new Float32Array(n);
  const w = Math.max(1, Math.round(ratio));
  for (let i = 0; i < n; i++) {
    const c = i * ratio;
    const a = Math.max(0, Math.floor(c - (w - 1) / 2));
    const b = Math.min(x.length, a + w);
    let s = 0;
    for (let k = a; k < b; k++) s += x[k];
    out[i] = s / (b - a);
  }
  return out;
}

/** Little-endian 16-bit PCM, clipped. */
export function toPCM16(x: Float32Array): ArrayBuffer {
  const buf = new ArrayBuffer(x.length * 2);
  const v = new DataView(buf);
  for (let i = 0; i < x.length; i++) {
    const s = Math.max(-1, Math.min(1, x[i]));
    v.setInt16(2 * i, Math.round(s * 32767), true);
  }
  return buf;
}

/** Keeps the last `seconds` of a stream of chunks. */
export class Recorder {
  private chunks: Float32Array[] = [];
  private total = 0;
  constructor(
    readonly rate: number,
    readonly seconds: number,
  ) {}
  push(chunk: Float32Array) {
    this.chunks.push(chunk);
    this.total += chunk.length;
    const keep = Math.ceil(this.rate * this.seconds);
    while (this.chunks.length > 1 && this.total - this.chunks[0].length >= keep) this.total -= this.chunks.shift()!.length;
  }
  /** Samples heard so far (at most `seconds` worth), oldest first. */
  samples(): Float32Array {
    const keep = Math.min(this.total, Math.ceil(this.rate * this.seconds));
    const out = new Float32Array(keep);
    let o = keep;
    for (let i = this.chunks.length - 1; i >= 0 && o > 0; i--) {
      const c = this.chunks[i];
      const take = Math.min(c.length, o);
      out.set(c.subarray(c.length - take), o - take);
      o -= take;
    }
    return out;
  }
  duration(): number {
    return Math.min(this.total, this.rate * this.seconds) / this.rate;
  }
  /** Root mean square level of the last 0.2 s, for the meter. */
  level(): number {
    const x = this.samples();
    const n = Math.min(x.length, Math.round(this.rate * 0.2));
    let s = 0;
    for (let i = x.length - n; i < x.length; i++) s += x[i] * x[i];
    return n ? Math.sqrt(s / n) : 0;
  }
}

/** When to ask: after 3, 5, 7 and 10 seconds of listening. */
export const CHECKPOINTS = [3, 5, 7, 10];

export function nextCheckpoint(heard: number, asked: number[]): number | undefined {
  return CHECKPOINTS.find((c) => heard >= c && !asked.includes(c));
}

export function clock(seconds: number): string {
  const s = Math.max(0, Math.round(seconds));
  return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;
}
