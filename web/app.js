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

// ---- pre-rendered narration ------------------------------------------
// Lines the game can know in advance are rendered once, offline, in the
// same voice (tools/render_narration.py) and served as narration/<key>.mp3,
// where key is the FNV-1a 64 hash of the exact string io_speak() was
// given. A line in the bank plays as soon as its clip downloads, without
// waiting for (or even needing) the speech model; anything else falls
// through to live synthesis. narration_key() in render_narration.py is
// the other half of this contract - the two must hash identically.
//
// ?bank=0 on the page URL turns the bank off, to compare against live.
const params = new URLSearchParams(location.search);
const useBank = params.get("bank") !== "0";
let bank = new Set();
const bankLoaded = !useBank ? Promise.resolve() :
  fetch("narration/manifest.json")
    .then((r) => (r.ok ? r.json() : { lines: {} }))
    .then((m) => { bank = new Set(Object.keys(m.lines)); })
    .catch(() => {}); // no bank: everything is live, which still works

const FNV_OFFSET = 0xcbf29ce484222325n, FNV_PRIME = 0x100000001b3n;
const MASK64 = 0xffffffffffffffffn;
function narrationKey(text) {
  let h = FNV_OFFSET;
  for (const b of new TextEncoder().encode(text)) {
    h = ((h ^ BigInt(b)) * FNV_PRIME) & MASK64;
  }
  return h.toString(16).padStart(16, "0");
}

async function loadClip(key) {
  try {
    const r = await fetch(`narration/${key}.mp3`);
    if (!r.ok) return null;
    return await audioCtx.decodeAudioData(await r.arrayBuffer());
  } catch {
    return null; // a bad or missing clip just means "speak it live"
  }
}

// ---- speech output ---------------------------------------------------
let audioCtx = null;
let voiceOn = true;
// The page's ?threads= / ?dtype= / ?device= tuning knobs pass through to
// the worker.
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
    const how = data.device === "webgpu" ? "WebGPU" :
      `${data.threads} thread${data.threads > 1 ? "s" : ""}`;
    note(`live voice loaded in ${(data.ms / 1000).toFixed(1)} s (${how}, ${data.dtype})` +
         (data.fallback ? `; ${data.fallback}` : ""));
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

function bufferFrom(chunk) {
  const buf = audioCtx.createBuffer(1, chunk.audio.length, chunk.sampleRate);
  buf.copyToChannel(chunk.audio, 0);
  return buf;
}

function play(buf) {
  return new Promise((resolve) => {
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
  const t0 = performance.now();
  let stopped = false;
  stopSpeaking = () => { stopped = true; };

  await bankLoaded;
  const key = narrationKey(text);
  if (bank.has(key)) {
    const clip = await loadClip(key);
    if (clip && !stopped) {
      recordLatency("clip", performance.now() - t0);
      await play(clip);
      stopSpeaking = null;
      cutShort = null;
      return;
    }
    if (stopped) { stopSpeaking = null; return; }
  }
  await speakLive(text, t0, () => stopped);
  stopSpeaking = null;
  cutShort = null;
}

async function speakLive(text, t0, isStopped) {
  const parts = sentences(spokenForm(text));
  if (!parts.length) return;
  if (!ready) note("(waiting for the live voice to load)");
  await whenReady();

  // Queue every sentence now; the worker generates them in order while
  // earlier ones are playing.
  const chunks = parts.map(synth);
  let first = true;
  for (const c of chunks) {
    let chunk;
    try { chunk = await c; } catch { continue; }
    if (isStopped()) break;
    if (first) { recordLatency("live", performance.now() - t0, chunk.ms); first = false; }
    await play(bufferFrom(chunk));
    if (isStopped()) break;
  }
  // Any still-generating sentences finish quietly and are discarded.
  // (The worker can't be interrupted mid-sentence.)
}

function interrupt() {
  if (stopSpeaking) stopSpeaking();
  if (cutShort) cutShort();
  // Drop sentences still waiting in the worker, so the next turn's
  // speech isn't queued behind audio nobody will hear.
  worker.postMessage({ cancelBelow: nextId });
}

// ---- latency numbers (what we're here to measure on the iPad) --------
// Kept separately for clips and live synthesis: they differ by an order
// of magnitude, so one combined median would describe neither.
const firstAudio = { clip: [], live: [] };
const median = (xs) => [...xs].sort((a, b) => a - b)[Math.floor(xs.length / 2)];
function recordLatency(kind, totalMs, synthMs) {
  firstAudio[kind].push(totalMs);
  stats.textContent = ["clip", "live"]
    .filter((k) => firstAudio[k].length)
    .map((k) => `${k} ${Math.round(median(firstAudio[k]))} ms (${firstAudio[k].length})`)
    .join(" · ") + ` · last ${Math.round(totalMs)} ms`;
  console.log(`tts first-audio ${kind} ${Math.round(totalMs)} ms` +
              (synthMs !== undefined ? `, synth ${synthMs} ms` : ""));
}

// ---- speech input -----------------------------------------------------
// Vosk (vosk-browser: the same recognizer as the Mac build, compiled to
// wasm, running in its own worker), restricted to the game's vocabulary
// by speech/grammar.json from tools/make_grammar.py. Restricting it is
// what makes single words work at all: open dictation hears "enter" as
// "m too" and "south" as "xo".
//
// Turn-taking follows io.h's rule: speaking and listening never overlap.
// The mic opens only after the game has finished talking, so it can't
// hear itself, and a short rising chime says "your turn" - the only cue
// an audio-only player gets.
//
// ?mic=0 turns voice input off (typing only). ?mic=hold keeps the mic
// open between turns instead of releasing it after each command: iOS
// can route playback differently while a mic is open, so releasing is
// the default, at the cost of a few hundred ms to reopen (hidden behind
// the chime).
const micMode = params.get("mic") ?? "turn"; // "turn" | "hold" | "0"
let micOn = micMode !== "0";
let vosk = null;          // { model, grammar } once loaded
let micStream = null;     // MediaStream while the mic is open
let capture = null;       // { source, proc, sink, rec } while listening
const micEl = $("mic"), hearingEl = $("hearing");

async function loadRecognizer() {
  await new Promise((resolve, reject) => {
    const s = document.createElement("script");
    s.src = "vendor/vosk.js"; // classic script: defines window.Vosk
    s.onload = resolve;
    s.onerror = () => reject(new Error("vosk.js failed to load"));
    document.head.append(s);
  });
  const [model, grammar] = await Promise.all([
    window.Vosk.createModel("models/vosk/model.tar.gz"),
    fetch("speech/grammar.json").then((r) => r.json()),
  ]);
  vosk = { model, grammar };
}

// Recognized text -> the command the engine gets: drop "[unk]" (words
// outside the grammar), then map spoken stand-ins for non-English game
// words back ("zazi" -> "xyzzy"), longest first. Articles are left for
// the engine's parser, which skips them for typed input too.
function commandFromSpeech(text) {
  let t = text.split(/\s+/).filter((w) => w && w !== "[unk]").join(" ");
  const aliases = Object.entries(vosk.grammar.aliases).sort((a, b) => b[0].length - a[0].length);
  for (const [spoken, cmd] of aliases) {
    t = t.replace(new RegExp(`\\b${spoken}\\b`, "g"), cmd);
  }
  return t.trim();
}

function chime() {
  const t = audioCtx.currentTime;
  const gain = audioCtx.createGain();
  gain.gain.setValueAtTime(0.0001, t);
  gain.gain.exponentialRampToValueAtTime(0.15, t + 0.02);
  gain.gain.exponentialRampToValueAtTime(0.0001, t + 0.22);
  gain.connect(audioCtx.destination);
  [660, 880].forEach((f, i) => {
    const o = audioCtx.createOscillator();
    o.frequency.value = f;
    o.connect(gain);
    o.start(t + i * 0.09);
    o.stop(t + i * 0.09 + 0.12);
  });
  return new Promise((r) => setTimeout(r, 260));
}

async function openMic() {
  if (!micStream) {
    micStream = await navigator.mediaDevices.getUserMedia({
      audio: { echoCancellation: true, noiseSuppression: true, autoGainControl: true, channelCount: 1 },
    });
  }
  return micStream;
}

function releaseMic() {
  if (micStream && micMode !== "hold") {
    micStream.getTracks().forEach((t) => t.stop());
    micStream = null;
  }
}

// Start feeding the mic to a fresh recognizer; onCommand gets the first
// non-empty command heard. A new recognizer per turn means nothing heard
// in one turn can leak into the next.
async function startListening(onCommand) {
  if (!micOn || !vosk || capture) return;
  await chime();
  if (!listener) return; // a typed command arrived during the chime
  let stream;
  try {
    stream = await openMic();
  } catch (e) {
    note(`microphone unavailable (${e.name}); type commands instead`);
    micOn = false;
    micEl.checked = false;
    return;
  }
  const rec = new vosk.model.KaldiRecognizer(audioCtx.sampleRate, JSON.stringify(vosk.grammar.words));
  rec.on("partialresult", (m) => { hearingEl.textContent = m.result.partial; });
  rec.on("result", (m) => {
    const cmd = commandFromSpeech(m.result.text || "");
    if (cmd) onCommand(cmd, m.result.text);
  });
  const source = audioCtx.createMediaStreamSource(stream);
  // ScriptProcessorNode is deprecated, but it's what vosk-browser's
  // acceptWaveform(AudioBuffer) is built around and Safari supports it.
  const proc = audioCtx.createScriptProcessor(4096, 1, 1);
  proc.onaudioprocess = (e) => { if (capture) rec.acceptWaveform(e.inputBuffer); };
  const sink = audioCtx.createGain(); // processors only run when connected
  sink.gain.value = 0;
  source.connect(proc);
  proc.connect(sink);
  sink.connect(audioCtx.destination);
  capture = { source, proc, sink, rec };
  document.body.classList.add("listening");
}

function stopListening() {
  if (capture) {
    const { source, proc, sink, rec } = capture;
    capture = null;
    source.disconnect(); proc.disconnect(); sink.disconnect();
    rec.remove();
  }
  hearingEl.textContent = "";
  document.body.classList.remove("listening");
  releaseMic();
}

// ---- input -------------------------------------------------------------
// Commands typed while the game is still talking interrupt it and are
// held until the engine asks for input, like typing ahead in a terminal.
// A spoken command and a typed one race: whichever arrives first wins.
const typedAhead = [];
let listener = null;

function listen() {
  skipTurn = false;
  if (typedAhead.length) return Promise.resolve(typedAhead.shift());
  // Don't pop the on-screen keyboard over an audio-only game; focus the
  // box only when typing is the way in.
  if (!micOn || !vosk) input.focus();
  return new Promise((resolve) => {
    listener = resolve;
    startListening((cmd, heard) => {
      if (!listener) return;
      line(cmd, "in");
      if (heard.replace(/\[unk\]/g, "").trim() !== cmd) note(`heard: ${heard}`);
      const l = listener;
      listener = null;
      stopListening();
      l(cmd);
    });
  });
}

form.addEventListener("submit", (e) => {
  e.preventDefault();
  const text = input.value;
  input.value = "";
  if (!text.trim()) return;
  line(text, "in");
  if (!listener) skipTurn = true;
  interrupt();
  stopListening();
  if (listener) { const l = listener; listener = null; l(text); }
  else typedAhead.push(text);
});

micEl.checked = micOn;
micEl.addEventListener("change", (e) => {
  micOn = e.target.checked;
  if (!micOn) stopListening();
  else if (listener && vosk) {
    const l = listener;
    listener = null;
    listen().then(l); // restart this turn's listening
  }
});

// Skip ahead to the player's turn: everything still to be said this
// turn is shown but not spoken. The intro tells players to "tap the
// screen", so any tap counts, except on the controls themselves (the
// command box, checkboxes, buttons), which keep their own meaning.
function skipToTurn() {
  if (!listener) skipTurn = true;
  interrupt();
}
$("stop").addEventListener("click", skipToTurn);
document.addEventListener("pointerdown", (e) => {
  if (!document.body.classList.contains("playing")) return;
  if (e.target.closest("form, header, button, input, label")) return;
  skipToTurn();
});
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
  if (!ready) note("loading the live voice in the background (about 160 MB the first time)");
  if (micOn) {
    // Ask for the mic now, inside the tap: Safari prompts once per page.
    openMic().then(releaseMic).catch((e) => {
      note(`no microphone (${e.name}); type commands instead`);
      micOn = false;
      micEl.checked = false;
    });
    loadRecognizer()
      .then(() => {
        note("listening for spoken commands (chime = your turn)");
        if (listener && micOn) { const l = listener; listener = null; listen().then(l); }
      })
      .catch((e) => { note(`speech input failed to load: ${e.message}`); micOn = false; });
  }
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
