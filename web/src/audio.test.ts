import { describe, expect, it } from "vitest";
import { Recorder, clock, downsample, nextCheckpoint, toPCM16 } from "./audio";

describe("downsample", () => {
  it("keeps a low tone and its level at a third of the rate", () => {
    const from = 48000, to = 16000;
    const x = new Float32Array(from);
    for (let i = 0; i < x.length; i++) x[i] = Math.sin((2 * Math.PI * 500 * i) / from);
    const y = downsample(x, from, to);
    expect(y.length).toBe(16000);
    let err = 0;
    for (let i = 10; i < y.length - 10; i++) err = Math.max(err, Math.abs(y[i] - Math.sin((2 * Math.PI * 500 * i) / to)));
    expect(err).toBeLessThan(0.05);
  });
  it("handles non-integer ratios", () => {
    expect(downsample(new Float32Array(44100), 44100, 16000).length).toBe(16000);
  });
});

describe("PCM", () => {
  it("is little-endian and clipped", () => {
    const v = new DataView(toPCM16(new Float32Array([0, 1, -1, 2, 0.5])));
    expect([0, 1, 2, 3, 4].map((i) => v.getInt16(2 * i, true))).toEqual([0, 32767, -32767, 32767, 16384]);
  });
});

describe("recorder", () => {
  it("keeps only the last seconds, in order", () => {
    const r = new Recorder(10, 2); // 10 Hz, keep 2 s = 20 samples
    for (let k = 0; k < 5; k++) r.push(Float32Array.from({ length: 10 }, (_, i) => k * 10 + i));
    const s = r.samples();
    expect(s.length).toBe(20);
    expect(s[0]).toBe(30);
    expect(s[19]).toBe(49);
    expect(r.duration()).toBe(2);
  });
  it("asks at each checkpoint once", () => {
    expect(nextCheckpoint(2.9, [])).toBeUndefined();
    expect(nextCheckpoint(3.1, [])).toBe(3);
    expect(nextCheckpoint(5.2, [3])).toBe(5);
    expect(nextCheckpoint(5.2, [3, 5])).toBeUndefined();
  });
  it("formats times", () => {
    expect(clock(0)).toBe("0:00");
    expect(clock(75.4)).toBe("1:15");
  });
});
