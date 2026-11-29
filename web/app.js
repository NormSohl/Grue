// Page side of the web build: owns everything io_web.c delegates to
// Module.grue - speaking (synthesis via tts-worker.js, playback via
// Web Audio) and listening (typed commands for now; the microphone
// comes later behind the same listen() call).
import createGrue from "./grue.js";

const $ = (id) => document.getElementById(id);
const log = $("log"), form = $("cmd"), input = $("line"), stats = $("stats");

// ---- text shaping for speech ---------------------------------------
// Adventure's strings are hard-wrapped at 70 columns, and Kokoro
// truncates long inputs, so each utterance is cleaned up and split
// into sentences; the first sentence plays while later ones are
// still being generated. Mirrors spoken_form() in
// tools/render_narration.py - keep the two in step.
const PRONOUNCE = { xyzzy: "zizzy" };

function spokenForm(text) {
  let t = text.replace(/(\w)-\n(\w)/g, "$1$2").replace(/>>|<</g, "");
  t = t.replace(/\s+/g, " ").trim();
  for (const [word, say] of Object.entries(PRONOUNCE)) {
    t = t.replace(new RegExp(`\\b${word}\\b`, "gi"), say);
  }
  return t;
}

// Synthesis time grows with length, and the player waits for the first
// chunk only (later ones generate while earlier ones play). So a long
// first sentence is cut at its first comma or semicolon, if that still
// leaves a phrase of a few words, which makes the first sound arrive
// sooner at the cost of a pause where the text already has one.
const FIRST_CHUNK_MAX = 60;

function sentences(text) {
  const parts = text.split(/(?<=[.!?])\s+/).filter((s) => /\w/.test(s));
  if (parts.length && parts[0].length > FIRST_CHUNK_MAX) {
    const m = /^(.{15,}?[,;])\s+(.+)$/.exec(parts[0]);
    if (m) parts.splice(0, 1, m[1], m[2]);
  }
  return parts;
}

// ---- speech output ---------------------------------------------------
let audioCtx = null;
let voiceOn = true;
// The page's ?threads= / ?dtype= tuning knobs pass through to the worker.
const workerUrl = new URL("./tts-worker.js", import.meta.url);
workerUrl.search = location.search;
const worker = new Worker(workerUrl, { type: "module" });
const pending = new Map(); // id -> { resolve, reject }
let nextId = 0;
let ready = false;
const readyWaiters = [];

worker.onmessage = ({ data }) => {
  if (data.type === "ready") {
    ready = true;
    note(`voice loaded in ${(data.ms / 1000).toFixed(1)} s ` +
         `(${data.threads} thread${data.threads > 1 ? "s" : ""}, ${data.dtype})`);
    readyWaiters.splice(0).forEach((f) => f());
    return;
  }
  const p = pending.get(data.id);
  if (data.type === "skipped") {
    if (p) { pending.delete(data.id); p.reject(new Error("skipped")); }
    return;
  }
  if (data.type === "error") {
    console.error("tts:", data.message);
    if (p) { pending.delete(data.id); p.reject(new Error(data.message)); }
    else note(`voice failed to load: ${data.message}`);
    return;
  }
  pending.delete(data.id);
  p.resolve(data);
};

function synth(text) {
  const id = nextId++;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject });
    worker.postMessage({ id, text });
  });
}

const whenReady = () => (ready ? Promise.resolve() : new Promise((r) => readyWaiters.push(r)));

// Playback is a chain of AudioBufferSourceNodes scheduled back to back.
// "Stop" (or a typed command while speaking) cuts the current utterance
// short, so the player is never forced to sit through a long description.
let cutShort = null;
let stopSpeaking = null;

function play(chunk) {
  return new Promise((resolve) => {
    const buf = audioCtx.createBuffer(1, chunk.audio.length, chunk.sampleRate);
    buf.copyToChannel(chunk.audio, 0);
    const src = audioCtx.createBufferSource();
    src.buffer = buf;
    src.connect(audioCtx.destination);
    src.onended = resolve;
    cutShort = () => { try { src.stop(); } catch {} resolve(); };
    src.start();
  });
}

// Set when the player types a command while the game is still talking:
// the rest of that turn is shown but not spoken, until the engine next
// asks for input.
let skipTurn = false;

async function speak(text) {
  line(text, "out");
  if (!voiceOn || !audioCtx || skipTurn) return;
  const parts = sentences(spokenForm(text));
  if (!parts.length) return;

  await whenReady();
  const t0 = performance.now();
  let stopped = false;
  const stop = () => { stopped = true; };
  stopSpeaking = stop;

  // Queue every sentence now; the worker generates them in order while
  // earlier ones are playing.
  const chunks = parts.map(synth);
  let first = true;
  for (const c of chunks) {
    let chunk;
    try { chunk = await c; } catch { continue; }
    if (stopped) break;
    if (first) { recordLatency(performance.now() - t0, chunk.ms); first = false; }
    await play(chunk);
    if (stopped) break;
  }
  // Let any still-generating sentences finish quietly; their results
  // are discarded. (The worker can't be interrupted mid-sentence.)
  stopSpeaking = null;
  cutShort = null;
}

function interrupt() {
  if (stopSpeaking) stopSpeaking();
  if (cutShort) cutShort();
  // Drop sentences still waiting in the worker, so the next turn's
  // speech isn't queued behind audio nobody will hear.
  worker.postMessage({ cancelBelow: nextId });
}

// ---- latency numbers (what we're here to measure on the iPad) --------
const firstAudio = [];
function recordLatency(totalMs, synthMs) {
  firstAudio.push(totalMs);
  const sorted = [...firstAudio].sort((a, b) => a - b);
  const median = sorted[Math.floor(sorted.length / 2)];
  stats.textContent =
    `first sound after ${Math.round(totalMs)} ms ` +
    `(median ${Math.round(median)} ms over ${firstAudio.length})`;
  console.log(`tts first-audio ${Math.round(totalMs)} ms, synth ${synthMs} ms`);
}

// ---- input -------------------------------------------------------------
// Commands typed while the game is still talking interrupt it and are
// held until the engine asks for input, like typing ahead in a terminal.
const typedAhead = [];
let listener = null;

function listen() {
  skipTurn = false;
  if (typedAhead.length) return Promise.resolve(typedAhead.shift());
  input.focus();
  return new Promise((resolve) => { listener = resolve; });
}

form.addEventListener("submit", (e) => {
  e.preventDefault();
  const text = input.value;
  input.value = "";
  if (!text.trim()) return;
  line(text, "in");
  if (!listener) skipTurn = true;
  interrupt();
  if (listener) { const l = listener; listener = null; l(text); }
  else typedAhead.push(text);
});

$("stop").addEventListener("click", interrupt);
$("voice").addEventListener("change", (e) => {
  voiceOn = e.target.checked;
  if (!voiceOn) interrupt();
});

// ---- transcript --------------------------------------------------------
function line(text, kind) {
  const p = document.createElement("p");
  p.className = kind;
  p.textContent = text;
  log.append(p);
  p.scrollIntoView({ block: "end" });
}
function note(text) { line(text, "note"); }

// ---- start -------------------------------------------------------------
// Browsers (iOS Safari especially) only allow audio after a tap, so the
// engine doesn't start until the player presses Begin.
$("begin").addEventListener("click", async () => {
  audioCtx = new (window.AudioContext || window.webkitAudioContext)();
  await audioCtx.resume();
  document.body.classList.add("playing");
  if (!ready) note("loading the voice (about 160 MB the first time)...");
  await createGrue({
    grue: {
      speak,
      listen,
      ended: () => { note("The game has ended. Reload to play again."); form.hidden = true; },
    },
    print: (s) => console.log(s),
    printErr: (s) => console.error(s),
  });
}, { once: true });
