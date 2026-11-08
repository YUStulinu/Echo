import "./style.css";
import { CHECKPOINTS, Recorder, clock, downsample, nextCheckpoint, toPCM16 } from "./audio";

interface Track {
  title: string;
  artist: string;
  album?: string;
  genre?: string;
  license?: string;
  url?: string;
}

interface Result {
  match: boolean;
  track?: Track;
  score: number;
  runner_up_score: number;
  min_score: number;
  offset_s: number;
  speed: number;
  search_ms: number;
  query_seconds: number;
}

const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;
const SEND_RATE = 16000;

// Collects microphone samples on the audio thread and posts them in chunks.
const WORKLET = `
class Tap extends AudioWorkletProcessor {
  process(inputs) {
    const ch = inputs[0];
    if (ch && ch[0]) {
      const mono = new Float32Array(ch[0].length);
      for (const c of ch) for (let i = 0; i < mono.length; i++) mono[i] += c[i] / ch.length;
      this.port.postMessage(mono, [mono.buffer]);
    }
    return true;
  }
}
registerProcessor("tap", Tap);`;

let ctx: AudioContext | null = null;
let stream: MediaStream | null = null;
let rec: Recorder | null = null;
let asked: number[] = [];
let busy = false;
let done = false;
let timer = 0;

function status(text: string) {
  $("status").textContent = text;
}

function escape(s: string): string {
  return s.replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]!);
}

function show(r: Result, heard: number) {
  const el = $("result");
  el.hidden = false;
  if (r.match && r.track) {
    const t = r.track;
    const confidence = Math.min(1, r.score / (3 * r.min_score));
    el.className = "found";
    el.innerHTML = `
      <p class="kicker">Found it after ${heard.toFixed(0)} s</p>
      <h2>${escape(t.title || "Untitled")}</h2>
      <p class="artist">${escape(t.artist || "Unknown artist")}${t.album ? ` · <span>${escape(t.album)}</span>` : ""}</p>
      <dl>
        ${t.genre ? `<dt>Genre</dt><dd>${escape(t.genre)}</dd>` : ""}
        <dt>Heard at</dt><dd>${clock(r.offset_s)} into the track${Math.abs(r.speed - 1) > 0.005 ? `, playing ${((r.speed - 1) * 100).toFixed(0)}% ${r.speed > 1 ? "fast" : "slow"}` : ""}</dd>
        <dt>Evidence</dt><dd><span class="bar"><i style="width:${(confidence * 100).toFixed(0)}%"></i></span> ${r.score} matching hashes (needs ${r.min_score}; next best track ${r.runner_up_score})</dd>
        ${t.license ? `<dt>Licence</dt><dd>${escape(t.license)}</dd>` : ""}
      </dl>
      ${t.url ? `<a href="${escape(t.url)}" target="_blank" rel="noopener">Open on the Free Music Archive ↗</a>` : ""}`;
  } else {
    el.className = "missing";
    el.innerHTML = `<h2>No match</h2><p>Nothing in the index agreed strongly enough (best ${r.score} matching hashes, ${r.min_score} needed). Try closer to the speaker, or a louder part of the song.</p>`;
  }
}

async function identify(body: ArrayBuffer, query: string): Promise<Result> {
  const resp = await fetch(`/api/identify${query}`, { method: "POST", body });
  if (!resp.ok) throw new Error((await resp.json().catch(() => ({ error: resp.statusText }))).error);
  return resp.json();
}

async function ask(seconds: number) {
  if (!rec || busy || done) return;
  busy = true;
  asked.push(seconds);
  try {
    const x = downsample(rec.samples(), rec.rate, SEND_RATE);
    const r = await identify(toPCM16(x), `?rate=${SEND_RATE}`);
    if (r.match || seconds === CHECKPOINTS[CHECKPOINTS.length - 1]) {
      done = true;
      show(r, seconds);
      status(r.match ? `Matched in ${r.search_ms.toFixed(0)} ms of searching.` : "Listened for 10 seconds.");
      stop();
    } else {
      status(`Listening… nothing certain after ${seconds} s (best ${r.score}/${r.min_score}).`);
    }
  } catch (e) {
    status(`The server said: ${(e as Error).message}`);
    stop();
  } finally {
    busy = false;
  }
}

function tick() {
  if (!rec) return;
  const heard = rec.duration();
  $("meter-bar").style.width = `${Math.min(100, rec.level() * 400)}%`;
  if (!done) {
    if (!busy) status(`Listening… ${heard.toFixed(1)} s`);
    const c = nextCheckpoint(heard, asked);
    if (c !== undefined) void ask(c);
  }
  timer = requestAnimationFrame(tick);
}

async function start() {
  $("result").hidden = true;
  asked = [];
  done = false;
  try {
    // The browser's voice processing (echo cancellation, noise suppression, gain control)
    // treats music as noise; turn it off.
    stream = await navigator.mediaDevices.getUserMedia({ audio: { echoCancellation: false, noiseSuppression: false, autoGainControl: false } });
  } catch {
    status("No microphone (or permission refused).");
    return;
  }
  ctx = new AudioContext();
  const url = URL.createObjectURL(new Blob([WORKLET], { type: "text/javascript" }));
  await ctx.audioWorklet.addModule(url);
  URL.revokeObjectURL(url);
  const src = ctx.createMediaStreamSource(stream);
  const tap = new AudioWorkletNode(ctx, "tap");
  rec = new Recorder(ctx.sampleRate, 10);
  tap.port.onmessage = (e) => rec?.push(e.data as Float32Array);
  src.connect(tap);
  $("listen").classList.add("on");
  $("listen-label").textContent = "Stop";
  timer = requestAnimationFrame(tick);
}

function stop() {
  cancelAnimationFrame(timer);
  stream?.getTracks().forEach((t) => t.stop());
  void ctx?.close();
  ctx = null;
  stream = null;
  $("listen").classList.remove("on");
  $("listen-label").textContent = "Listen";
  $("meter-bar").style.width = "0%";
}

$("listen").addEventListener("click", () => (ctx ? (stop(), status("Stopped.")) : void start()));
$<HTMLInputElement>("file").addEventListener("change", async (e) => {
  const f = (e.target as HTMLInputElement).files?.[0];
  if (!f) return;
  status(`Looking up ${f.name}…`);
  try {
    const r = await identify(await f.arrayBuffer(), "");
    show(r, r.query_seconds);
    status(r.match ? `Matched in ${r.search_ms.toFixed(0)} ms.` : "");
  } catch (err) {
    status(`The server said: ${(err as Error).message}`);
  }
});

fetch("/api/stats")
  .then((r) => r.json())
  .then((s: { tracks: number }) => ($("count").textContent = s.tracks.toLocaleString("en-US")))
  .catch(() => status("The server is not running (go run . in server/)."));
