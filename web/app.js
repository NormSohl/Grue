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

// ---- settings ------------------------------------------------------------
// Remembered on this device (best effort: storage can be unavailable in
// private browsing), and overridable from the URL for testing:
// ?log=1 shows the dialog, ?mic=0 starts with the microphone off.
const store = {
  get(k, dflt) { try { const v = localStorage.getItem(`grue.${k}`); return v === null ? dflt : v === "1"; } catch { return dflt; } },
  set(k, v) { try { localStorage.setItem(`grue.${k}`, v ? "1" : "0"); } catch {} },
  getStr(k) { try { return localStorage.getItem(`grue.${k}`); } catch { return null; } },
  setStr(k, v) { try { localStorage.setItem(`grue.${k}`, v); } catch {} },
};
const settings = {
  voice: store.get("voice", true),
  dialog: params.get("log") === "1" || store.get("dialog", false),
  stats: store.get("stats", false),
  lampOnly: params.get("lamp") === "1" || store.get("lampOnly", false),
  pocket: false, // never restored on load: wake lock and media need a tap first
};
let bank = new Set();
// The player's own voice (see echo() below): which voices exist, and
// which commands have a pre-rendered clip in each.
let player = { voices: {}, default: null, lines: new Set() };
const bankLoaded = fetch("narration/manifest.json")
  .then((r) => (r.ok ? r.json() : { lines: {} }))
  .then((m) => {
    if (useBank) bank = new Set(Object.keys(m.lines));
    if (m.player) {
      player = { voices: m.player.voices, default: m.player.default,
                 lines: useBank ? new Set(Object.keys(m.player.lines)) : new Set() };
    }
    fillVoiceMenu();
  })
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

async function loadClip(key, dir = "narration") {
  try {
    const r = await fetch(`${dir}/${key}.mp3`);
    if (!r.ok) return null;
    return await audioCtx.decodeAudioData(await r.arrayBuffer());
  } catch {
    return null; // a bad or missing clip just means "speak it live"
  }
}

// ---- speech output ---------------------------------------------------
let audioCtx = null;
let voiceOn = settings.voice;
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

function synth(text, voice) {
  const id = nextId++;
  return new Promise((resolve, reject) => {
    pending.set(id, { resolve, reject });
    worker.postMessage({ id, text, voice });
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
  document.body.classList.add("speaking");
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

// Lines spoken since the player's last turn, kept for "repeat".
let turnLines = [], lastTurn = [];

async function speak(text) {
  line(text, "out");
  learnWords(text);
  turnLines.push(text);
  await pendingEcho; // the player's command is heard before the answer
  if (!voiceOn || !audioCtx || skipTurn) return;
  await voiceOut(text);
}

// Say one line: its pre-rendered clip if there is one, else live.
async function voiceOut(text) {
  await bluetoothLeadIn();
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
  repeatAborted = true; // a skip ends a whole "repeat", not just its current line
  if (stopSpeaking) stopSpeaking();
  if (cutShort) cutShort();
  // Drop sentences still waiting in the worker, so the next turn's
  // speech isn't queued behind audio nobody will hear.
  worker.postMessage({ cancelBelow: nextId });
}

// ---- the player's voice -------------------------------------------------
// A command the player taps or types (rather than says) is spoken aloud
// in a voice they chose, before the narrator answers: "Take lamp." -
// "Taken." Spoken commands aren't echoed; the player just said them.
// Tappable commands are pre-rendered per voice (render_narration.py,
// narration/voices/<voice>/<key>.mp3); anything else typed is
// synthesized live in the same voice, if the live voice has loaded.
let pendingEcho = Promise.resolve();
let playerVoice = null; // set by fillVoiceMenu once the manifest is in

function fillVoiceMenu() {
  const sel = $("opt-player");
  const saved = store.getStr("playerVoice");
  playerVoice = saved === "silent" || (saved && player.voices[saved]) ? saved : player.default || "silent";
  sel.replaceChildren(
    ...Object.entries(player.voices).map(([id, label]) => new Option(label, id)),
    new Option("Silent", "silent"));
  sel.value = playerVoice;
}
$("opt-player").addEventListener("change", (e) => {
  playerVoice = e.target.value;
  store.setStr("playerVoice", playerVoice);
  if (playerVoice !== "silent") pendingEcho = echo("look"); // a sample
});

function commandKey(cmd) {
  return narrationKey(cmd.toLowerCase().trim().replace(/\s+/g, " "));
}

async function echo(cmd) {
  if (!voiceOn || !audioCtx || !playerVoice || playerVoice === "silent") return;
  const key = commandKey(cmd);
  if (player.lines.has(key)) {
    const clip = await loadClip(key, `narration/voices/${playerVoice}`);
    if (clip) { await play(clip); return; }
  }
  if (!ready) return; // don't hold the game up waiting for the live voice
  const said = spokenForm(cmd.trim()[0].toUpperCase() + cmd.trim().slice(1) + ".");
  try {
    const chunk = await synth(said, playerVoice);
    await play(bufferFrom(chunk));
  } catch { /* skipped or failed: the command still goes through */ }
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
let micOn = micMode !== "0" && store.get("mic", true);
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
  vosk = { model, grammar, words: new Set(grammar.words) };
}

// Recognized text -> the command the engine gets: drop "[unk]" (words
// outside the grammar), then map spoken stand-ins for non-English game
// words back ("zazi" -> "xyzzy"), longest first. Articles are left for
// the engine's parser, which skips them for typed input too.
function commandFromSpeech(text) {
  const fillers = new Set(vosk.grammar.fillers || []);
  let t = text.split(/\s+/).filter((w) => w && w !== "[unk]" && !fillers.has(w)).join(" ");
  const aliases = Object.entries(vosk.grammar.aliases).sort((a, b) => b[0].length - a[0].length);
  for (const [spoken, cmd] of aliases) {
    t = t.replace(new RegExp(`\\b${spoken}\\b`, "g"), cmd);
  }
  t = t.trim();
  // Whole-utterance aliases: a bare "lock" is a misheard "look" (you
  // can't lock nothing), but "lock grate" means what it says.
  return vosk.grammar.whole?.[t] ?? t;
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
    micUnavailable(`microphone unavailable (${e.name}); type commands instead`);
    return;
  }
  const rec = new vosk.model.KaldiRecognizer(audioCtx.sampleRate, JSON.stringify(vosk.grammar.words));
  rec.on("partialresult", (m) => {
    hearingEl.textContent = m.result.partial;
    if (m.result.partial) armSleep(); // someone is talking: not asleep yet
  });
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
  armSleep();
}

function stopListening() {
  clearTimeout(sleepTimer);
  if (capture) {
    const { source, proc, sink, rec } = capture;
    capture = null;
    source.disconnect(); proc.disconnect(); sink.disconnect();
    rec.remove();
  }
  hearingEl.textContent = "";
  document.body.classList.remove("listening");
  releaseMic();
  leadInUntil = performance.now() + (settings.pocket ? BLUETOOTH_LEAD_IN_MS : 0);
}

// ---- sleeping ---------------------------------------------------------------
// An open mic in a pocket hears cloth, footsteps and traffic, and costs
// battery. After SLEEP_AFTER_MS without speech the mic closes with a
// falling chime; a headset button press (or a tap, outside pocket mode,
// or saying nothing at all while typing) wakes it with the usual rising
// one. "sleep" puts it to sleep on purpose.
const SLEEP_AFTER_MS = 30000;
let sleepTimer = null, asleep = false;

function armSleep() {
  clearTimeout(sleepTimer);
  sleepTimer = setTimeout(goToSleep, SLEEP_AFTER_MS);
}

function fallingChime() {
  const t = audioCtx.currentTime;
  const gain = audioCtx.createGain();
  gain.gain.setValueAtTime(0.0001, t);
  gain.gain.exponentialRampToValueAtTime(0.12, t + 0.02);
  gain.gain.exponentialRampToValueAtTime(0.0001, t + 0.4);
  gain.connect(audioCtx.destination);
  [880, 660, 440].forEach((f, i) => {
    const o = audioCtx.createOscillator();
    o.frequency.value = f;
    o.connect(gain);
    o.start(t + i * 0.11);
    o.stop(t + i * 0.11 + 0.14);
  });
}

function goToSleep() {
  if (!listener || asleep) return;
  stopListening();
  asleep = true;
  document.body.classList.add("asleep");
  fallingChime();
}

function wake() {
  if (!asleep) return false;
  asleep = false;
  document.body.classList.remove("asleep");
  if (listener) beginListening();
  return true;
}

// ---- Bluetooth lead-in --------------------------------------------------------
// While the mic is open, iOS switches a Bluetooth headset to its call
// profile; when the mic closes it switches back, which takes long enough
// to swallow the first syllable that follows. In pocket mode (where a
// headset is the point) speech waits a moment after the mic closes.
const BLUETOOTH_LEAD_IN_MS = 450;
let leadInUntil = 0;
function bluetoothLeadIn() {
  const wait = leadInUntil - performance.now();
  return wait > 0 ? new Promise((r) => setTimeout(r, wait)) : Promise.resolve();
}

// ---- what can I say? ----------------------------------------------------
// The engine offers every command possible right now (io_suggest in
// io.h); this decides which the player may see. The rule: never show a
// word the game hasn't spoken to the player. The lamp appears in the
// list once "There is a shiny brass lamp nearby" has been heard; xyzzy
// only after "MAGIC WORD XYZZY" has been read out, and then only where
// it does something; a way out only if a description has used its word.
const heardWords = new Set();
// The recognizer's vocabulary, used to show plain whole words in the
// list ("unlock", not "unlocked"). Loaded even with the mic off.
let knownWords = new Set();
fetch("speech/grammar.json").then((r) => r.json())
  .then((g) => { knownWords = new Set(g.words); }).catch(() => {});
let offered = [];
const sayEl = $("say"), sayBtn = $("say-btn");

function learnWords(text) {
  for (const w of text.toLowerCase().match(/[a-z0-9]+/g) || []) heardWords.add(w);
}

// The engine's words may be open-adventure's 5-letter truncations
// ("lante"); show the whole word as it was heard ("lantern"), preferring
// a form the speech recognizer knows, so saying what's shown works. A
// stub that was itself heard (the inventory speaks "batte") loses to a
// heard whole word unless the stub is a word in its own right ("north").
function heardForm(word) {
  const longer = word.length === 5
    ? [...heardWords].filter((h) => h.length > 5 && h.startsWith(word)) : [];
  const exactOk = heardWords.has(word) &&
    (word.length < 5 || !longer.length || knownWords.has(word));
  if (exactOk) return word;
  if (!longer.length) return heardWords.has(word) ? word : null;
  // The stub is confirmed by something heard ("unlocked" for "unloc");
  // show its plainest whole form the recognizer knows ("unlock"), not
  // whatever inflection happened to be spoken.
  let best = null;
  for (const g of knownWords) {
    if (g.startsWith(word) && g.length > 5 && (!best || g.length < best.length)) best = g;
  }
  return best || longer[0];
}

// Of several words for the same way out, show a compass direction if
// the player has heard one: "west" reads better than "road" or "hill".
const COMPASS = ["north", "south", "east", "west", "up", "down", "in", "out",
  "northeast", "northwest", "southeast", "southwest", "enter", "outside"];

function firstHeard(words) {
  const ordered = [...words].sort((a, b) =>
    (COMPASS.includes(b) ? 1 : 0) - (COMPASS.includes(a) ? 1 : 0));
  for (const w of ordered) {
    if (w.length < 2 || !/^[a-z]+$/.test(w)) continue; // "n", "y2": say the word
    const f = heardForm(w);
    if (f) return f;
  }
  return null;
}

function visibleSuggestions() {
  const go = [], take = [], drop = [], use = [], say = [];
  for (const item of offered) {
    const [kind, rest] = item.split(/:(.*)/s);
    if (kind === "use") {   // a scripted action: "verb|syn;object|syn"
      const [verbs, objs] = rest.split(";").map((p) => p.split("|").map((w) => w.toLowerCase()));
      // "light lamp", never "on lamp": a particle reads oddly as the verb
      // of an object phrase, so until a real verb has been heard the
      // action isn't offered.
      const PARTICLES = new Set(["on", "off", "in", "out", "up", "down"]);
      const v = firstHeard(verbs.filter((w) => !PARTICLES.has(w)));
      const o = firstHeard(objs);
      if (v && o) use.push(`${v} ${o}`);
      continue;
    }
    const words = rest.split("|").map((w) => w.toLowerCase());
    if (kind === "say") { say.push(words[0]); continue; }
    const w = firstHeard(words);
    if (!w) continue;
    if (kind === "go") go.push(w);
    else if (kind === "take") take.push(`take ${w}`);
    else if (kind === "drop") drop.push(`drop ${w}`);
  }
  say.push("repeat", "help");
  return [...new Set([...go, ...take, ...use, ...drop, ...say])];
}

function renderSuggestions() {
  if (!document.body.classList.contains("show-say")) return;
  sayEl.replaceChildren(...visibleSuggestions().map((cmd) => {
    const b = document.createElement("button");
    b.type = "button";
    b.textContent = cmd;
    b.addEventListener("click", () => submitCommand(cmd)); // same as saying it
    return b;
  }));
}

function suggest(list) {
  offered = list;
  renderSuggestions();
}

sayBtn.addEventListener("click", () => {
  const on = document.body.classList.toggle("show-say");
  sayBtn.setAttribute("aria-expanded", on);
  sayBtn.textContent = on ? "Hide" : "What can I say?";
  renderSuggestions();
});

// ---- input -------------------------------------------------------------
// Commands typed (or tapped from the list) while the game is still
// talking interrupt it and are held until the engine asks for input,
// like typing ahead in a terminal. A spoken command and a typed one
// race: whichever arrives first wins.
const typedAhead = [];
let listener = null;

function listen() {
  skipTurn = false;
  document.body.classList.remove("speaking");
  // listen() is also re-entered to restart a turn's listening (the
  // recognizer finished loading, the mic was switched back on); only a
  // turn that actually said something replaces what "repeat" plays.
  if (turnLines.length) { lastTurn = turnLines; turnLines = []; }
  if (typedAhead.length) return Promise.resolve(typedAhead.shift());
  // Don't pop the on-screen keyboard over an audio-only game; focus the
  // box only when typing is the way in.
  if (settings.dialog && (!micOn || !vosk)) input.focus();
  return new Promise((resolve) => {
    listener = resolve;
    beginListening();
  });
}

function beginListening() {
  startListening((cmd, heard) => {
    if (!listener) return;
    line(cmd, "in");
    if (heard.replace(/\[unk\]/g, "").trim() !== cmd) note(`heard: ${heard}`);
    if (control(cmd)) return;
    const l = listener;
    listener = null;
    stopListening();
    l(cmd);
  });
}

// ---- spoken controls ----------------------------------------------------------
// Words for the player rather than the game, handled here and never
// sent to the engine: with the phone in a pocket there is nothing to
// tap, so everything the screen offers has to be sayable. They're in
// the recognizer's grammar via web/speech-aliases.json ("controls").
//   repeat  - say again everything from the last turn
//   sleep   - close the mic until a headset press (or a tap) wakes it
function control(cmd) {
  if (cmd === "repeat") { repeatLastTurn(); return true; }
  if (cmd === "sleep") { goToSleep(); return true; }
  return false;
}

let repeating = false, repeatAborted = false;
async function repeatLastTurn() {
  if (repeating || !listener) return;
  repeating = true;
  repeatAborted = false;
  stopListening();
  asleep = false;
  document.body.classList.remove("asleep");
  for (const text of lastTurn) {
    if (repeatAborted) break;
    await voiceOut(text);
  }
  document.body.classList.remove("speaking");
  repeating = false;
  if (listener) beginListening();
}

function submitCommand(text) {
  if (!text.trim()) return;
  if (listener && control(text.trim().toLowerCase())) { line(text, "in"); return; }
  if (asleep) { asleep = false; document.body.classList.remove("asleep"); }
  line(text, "in");
  if (!listener) skipTurn = true;
  interrupt();
  stopListening();
  pendingEcho = echo(text);
  if (listener) { const l = listener; listener = null; l(text); }
  else typedAhead.push(text);
}

form.addEventListener("submit", (e) => {
  e.preventDefault();
  const text = input.value;
  input.value = "";
  submitCommand(text);
});

// Skip ahead to the player's turn: everything still to be said this
// turn is recorded but not spoken. The intro tells players to "tap the
// screen", so any tap counts, except on the controls themselves (the
// menu, the suggestion list, the command box), which keep their meaning.
function skipToTurn() {
  if (!listener) skipTurn = true;
  interrupt();
}
$("stop").addEventListener("click", skipToTurn);
document.addEventListener("pointerdown", (e) => {
  if (!document.body.classList.contains("playing") || settings.pocket) return;
  if (e.target.closest("form, header, button, input, label, #menu, #say")) return;
  if (!wake()) skipToTurn();
});

// ---- menu ----------------------------------------------------------------
const menu = $("menu"), menuBtn = $("menu-btn");
menuBtn.addEventListener("click", () => {
  menu.hidden = !menu.hidden;
  menuBtn.setAttribute("aria-expanded", !menu.hidden);
});
document.addEventListener("pointerdown", (e) => {
  if (!menu.hidden && !e.target.closest("#menu, #menu-btn")) menu.hidden = true;
});

function setDialog(on) {
  settings.dialog = on;
  document.body.classList.toggle("show-dialog", on);
  $("opt-dialog").checked = on;
}
function setStats(on) {
  settings.stats = on;
  document.body.classList.toggle("show-stats", on);
  $("opt-stats").checked = on;
}
// Lamp only: nothing on screen but the glow. With no controls left to
// tap, pressing and holding anywhere (~1 s) brings them back; a plain
// tap keeps meaning "skip ahead".
let hintTimer = null;
function hint(text) {
  const el = $("hint");
  el.textContent = text;
  el.classList.add("on");
  clearTimeout(hintTimer);
  hintTimer = setTimeout(() => el.classList.remove("on"), 3500);
}
function setLampOnly(on) {
  settings.lampOnly = on;
  document.body.classList.toggle("lamp-only", on);
  $("opt-lamp").checked = on;
  store.set("lampOnly", on);
  if (on) { menu.hidden = true; hint("Press and hold anywhere to bring the controls back."); }
}
$("opt-lamp").addEventListener("change", (e) => setLampOnly(e.target.checked));

let holdTimer = null, holdStart = null;
document.addEventListener("pointerdown", (e) => {
  if (!settings.lampOnly && !settings.pocket) return;
  holdStart = { x: e.clientX, y: e.clientY };
  // A pocket brushes the screen, so leaving pocket mode takes a longer,
  // deliberate hold than leaving lamp-only.
  const ms = settings.pocket ? 1500 : 900;
  holdTimer = setTimeout(() => {
    holdTimer = null;
    if (settings.pocket) { setPocket(false); wake(); } else setLampOnly(false);
  }, ms);
});
const cancelHold = () => { clearTimeout(holdTimer); holdTimer = null; };
document.addEventListener("pointerup", cancelHold);
document.addEventListener("pointercancel", cancelHold);
document.addEventListener("pointermove", (e) => {
  if (holdTimer && Math.hypot(e.clientX - holdStart.x, e.clientY - holdStart.y) > 20) cancelHold();
});
// iOS shows a callout / selection on long press; nothing here needs it.
document.addEventListener("contextmenu", (e) => { if (settings.lampOnly || settings.pocket) e.preventDefault(); });

// ---- pocket mode ----------------------------------------------------------------
// For playing over a Bluetooth headset with the phone in a pocket. A web
// page can't listen while the phone is locked (iOS suspends its mic), so
// the screen stays on: dark, kept awake, ignoring touches (hold ~1.5 s to
// leave). Control moves to the headset's button, via the Media Session
// API, which iOS only routes to a page that is playing media - hence a
// silent looping <audio> element while pocket mode is on:
//   one press    - while the game talks: skip to your turn
//                  while it listens: repeat the last turn
//                  while asleep: wake up and listen
//   double press - skip to your turn
//   triple press - repeat the last turn
let wakeLock = null, keepalive = null;

function silentWavUrl(seconds = 2, rate = 8000) {
  const n = seconds * rate, buf = new ArrayBuffer(44 + n * 2), v = new DataView(buf);
  const str = (o, s) => [...s].forEach((c, i) => v.setUint8(o + i, c.charCodeAt(0)));
  str(0, "RIFF"); v.setUint32(4, 36 + n * 2, true); str(8, "WAVEfmt ");
  v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, 1, true);
  v.setUint32(24, rate, true); v.setUint32(28, rate * 2, true);
  v.setUint16(32, 2, true); v.setUint16(34, 16, true); str(36, "data"); v.setUint32(40, n * 2, true);
  return URL.createObjectURL(new Blob([buf], { type: "audio/wav" }));
}

function headsetPress() {
  if (wake()) return;
  if (document.body.classList.contains("speaking")) skipToTurn(); // incl. during a repeat
  else if (listener) repeatLastTurn();
}

function startPocketMedia() {
  if (!keepalive) {
    keepalive = new Audio(silentWavUrl());
    keepalive.loop = true;
    keepalive.setAttribute("playsinline", "");
  }
  keepalive.play().catch(() => {});
  const ms = navigator.mediaSession;
  if (!ms) return;
  ms.metadata = new MediaMetadata({ title: "Grue", artist: "Colossal Cave Adventure" });
  const h = (fn) => () => { fn(); keepalive.play().catch(() => {}); ms.playbackState = "playing"; };
  ms.setActionHandler("play", h(headsetPress));
  ms.setActionHandler("pause", h(headsetPress));
  ms.setActionHandler("nexttrack", h(skipToTurn));
  ms.setActionHandler("previoustrack", h(() => { if (!wake() && listener) repeatLastTurn(); }));
  ms.playbackState = "playing";
}

function stopPocketMedia() {
  if (keepalive) keepalive.pause();
  const ms = navigator.mediaSession;
  if (ms) for (const a of ["play", "pause", "nexttrack", "previoustrack"]) ms.setActionHandler(a, null);
}

async function holdWakeLock() {
  try { wakeLock = await navigator.wakeLock?.request("screen"); } catch { wakeLock = null; }
}

function setPocket(on) {
  settings.pocket = on;
  document.body.classList.toggle("pocket", on);
  document.body.classList.toggle("lamp-only", on || settings.lampOnly);
  $("opt-pocket").checked = on;
  store.set("pocket", on);
  if (on) {
    menu.hidden = true;
    holdWakeLock();
    startPocketMedia();
    hint("Pocket mode. Hold anywhere for a moment to leave it.");
  } else {
    wakeLock?.release().catch(() => {});
    wakeLock = null;
    stopPocketMedia();
  }
}
$("opt-pocket").addEventListener("change", (e) => setPocket(e.target.checked));

// The screen wake lock is dropped whenever the page is hidden; take it
// back on return. Calls, Siri and other apps can also take the audio
// away (AudioContext "interrupted"/"suspended"); resume when possible.
document.addEventListener("visibilitychange", () => {
  if (document.visibilityState !== "visible") return;
  if (settings.pocket) { holdWakeLock(); keepalive?.play().catch(() => {}); }
  audioCtx?.resume().catch(() => {});
});

setDialog(settings.dialog);
setStats(settings.stats);
document.body.classList.toggle("lamp-only", settings.lampOnly);
$("opt-lamp").checked = settings.lampOnly;
$("voice").checked = voiceOn;
micEl.checked = micOn;

$("opt-dialog").addEventListener("change", (e) => { setDialog(e.target.checked); store.set("dialog", e.target.checked); });
$("opt-stats").addEventListener("change", (e) => { setStats(e.target.checked); store.set("stats", e.target.checked); });
$("voice").addEventListener("change", (e) => {
  voiceOn = e.target.checked;
  store.set("voice", voiceOn);
  if (!voiceOn) interrupt();
});
micEl.addEventListener("change", (e) => {
  micOn = e.target.checked;
  store.set("mic", micOn);
  if (!micOn) stopListening();
  else if (listener && vosk) {
    const l = listener;
    listener = null;
    listen().then(l); // restart this turn's listening
  }
});

// Without a microphone the game can only be played by typing, so the
// dialog (with its command box) turns itself on.
function micUnavailable(why) {
  note(why);
  micOn = false;
  micEl.checked = false;
  setDialog(true);
}

// ---- saved game -------------------------------------------------------------
// The engine saves at the start of every turn (io_save_state in io.h);
// it lives in this browser's storage, so closing the page, a locked
// phone or a call loses at most the command being spoken. Best effort:
// in a private window storage may be unavailable, and then every visit
// starts afresh.
const SAVE_KEY = "grue.save.adventure";
function saveState(text) {
  try { if (text) localStorage.setItem(SAVE_KEY, text); else localStorage.removeItem(SAVE_KEY); } catch {}
}
function loadState() {
  try { return localStorage.getItem(SAVE_KEY); } catch { return null; }
}

// "Start over" asks for a second tap rather than a dialog (the page
// can't rely on one), then forgets the saved game and reloads.
const startOver = $("start-over");
let startOverArmed = null;
startOver.addEventListener("click", () => {
  if (!startOverArmed) {
    startOver.textContent = "Tap again to start over";
    startOverArmed = setTimeout(() => { startOver.textContent = "Start over"; startOverArmed = null; }, 4000);
    return;
  }
  saveState("");
  location.reload();
});

// ---- transcript (the dialog) ---------------------------------------------
// Always recorded, shown only with "Show dialog" on.
function line(text, kind) {
  const p = document.createElement("p");
  p.className = kind;
  p.textContent = text;
  log.append(p);
  if (settings.dialog) p.scrollIntoView({ block: "end" });
}
function note(text) { line(text, "note"); }

// ---- start -------------------------------------------------------------
// Browsers (iOS Safari especially) only allow audio after a tap, so the
// engine doesn't start until the player presses Begin.
// "Begin in pocket mode" exists because that first tap is the one moment
// the page may take the wake lock and start media; once the phone is in
// a pocket there's no tapping the menu.
$("begin-pocket").addEventListener("click", () => { setPocket(true); $("begin").click(); }, { once: true });

$("begin").addEventListener("click", async () => {
  audioCtx = new (window.AudioContext || window.webkitAudioContext)();
  await audioCtx.resume();
  // iOS suspends ("interrupted") the audio for calls, Siri and alarms.
  audioCtx.addEventListener("statechange", () => {
    if (audioCtx.state !== "running" && document.visibilityState === "visible")
      audioCtx.resume().catch(() => {});
  });
  document.body.classList.add("playing");
  if (!ready) note("loading the live voice in the background (about 160 MB the first time)");
  if (micOn) {
    // Ask for the mic now, inside the tap: Safari prompts once per page.
    openMic().then(releaseMic).catch((e) => micUnavailable(`no microphone (${e.name}); type commands instead`));
    loadRecognizer()
      .then(() => {
        note("listening for spoken commands (chime = your turn)");
        if (listener && micOn) { const l = listener; listener = null; listen().then(l); }
      })
      .catch((e) => micUnavailable(`speech input failed to load: ${e.message}`));
  }
  await createGrue({
    grue: {
      speak,
      listen,
      suggest,
      saveState,
      loadState,
      ended: () => {
        note("The game has ended. Reload to play again.");
        form.hidden = true;
        document.body.classList.remove("speaking", "listening");
      },
    },
    print: (s) => console.log(s),
    printErr: (s) => console.error(s),
  });
}, { once: true });
