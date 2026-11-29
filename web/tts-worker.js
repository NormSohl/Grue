// Speech synthesis worker: turns one sentence of text into audio with
// Kokoro-82M (voice bm_george), off the main thread so the page never
// stalls while a sentence is being generated.
//
// Protocol (postMessage):
//   in:  { id, text, voice? }             one sentence to synthesize
//                                         (voice: a Kokoro voice id; the
//                                         narrator's if omitted)
//   out: { type: "ready", ms, threads, dtype }
//        { type: "audio", id, audio, sampleRate, ms }
//        { type: "skipped", id }           cancelled before it started
//        { type: "error", id, message }
//   in:  { cancelBelow: n }               drop queued requests with id < n
//
// Self-hosting: gameplay must work offline and must not depend on a
// third-party host, so the model, the voice and the ONNX runtime are
// all served from our own origin (`make web` copies them in;
// tools/fetch_kokoro_model.sh fetches the model once).
//
// Tuning knobs for trying things on a real device without a rebuild,
// passed through from the page URL:
//   ?threads=N        wasm threads (default: cores, max 4)
//   ?device=webgpu    run on the GPU instead; falls back to wasm, with a
//                     note, if the browser or the model can't
//   ?dtype=fp16       the only model variant the server ships; others
//                     need tools/fetch_kokoro_model.sh changed first
//
// Why fp16 by default: measured in headless Chromium on 4 cores, the
// ONNX runtime's wasm backend is slow at int8 math, so the 92MB q8
// model was 2.5x slower than fp32. fp16 matched fp32's speed at half
// its download (163MB vs 326MB).
import { KokoroTTS, env } from "./vendor/tts-lib.js";

const params = new URL(import.meta.url).searchParams;
const THREADS = Number(params.get("threads")) ||
  Math.min(4, navigator.hardwareConcurrency || 1);
const DTYPE = params.get("dtype") || "fp16";
const DEVICE = params.get("device") === "webgpu" ? "webgpu" : "wasm";
const VOICE = "bm_george";

env.allowRemoteModels = false;
env.allowLocalModels = true;
env.localModelPath = new URL("./models/", import.meta.url).href;
env.backends.onnx.wasm.wasmPaths = new URL("./vendor/", import.meta.url).href;
// More than one thread needs SharedArrayBuffer, which the browser only
// allows on a cross-origin isolated page (COOP/COEP headers; see
// tools/serve_web.py). Otherwise the runtime quietly uses one thread.
env.backends.onnx.wasm.numThreads = self.crossOriginIsolated ? THREADS : 1;

// kokoro-js fetches voice files from a hardcoded Hugging Face URL; send
// those to our copy instead. Everything else goes through untouched.
const HF_VOICES =
  "https://huggingface.co/onnx-community/Kokoro-82M-v1.0-ONNX/resolve/main/voices/";
const LOCAL_VOICES = new URL("./models/kokoro/voices/", import.meta.url).href;
const realFetch = globalThis.fetch.bind(globalThis);
globalThis.fetch = (input, init) => {
  const url = typeof input === "string" ? input : input.url;
  return url.startsWith(HF_VOICES)
    ? realFetch(LOCAL_VOICES + url.slice(HF_VOICES.length), init)
    : realFetch(input, init);
};

async function load(device) {
  const tts = await KokoroTTS.from_pretrained("kokoro", { dtype: DTYPE, device });
  await tts.generate("Ready.", { voice: VOICE }); // warm-up: first run is slow
  return tts;
}

// WebGPU is opt-in and experimental (Kokoro is reported to misbehave on
// some GPU backends), so any failure to start falls back to wasm rather
// than leaving the game without a voice.
const t0 = performance.now();
const ttsPromise = (async () => {
  let device = DEVICE, fallback = null, tts;
  try {
    if (device === "webgpu" && !navigator.gpu) throw new Error("no WebGPU in this browser");
    tts = await load(device);
  } catch (e) {
    if (device === "wasm") throw e;
    fallback = `WebGPU failed (${e.message ?? e}), using wasm`;
    device = "wasm";
    tts = await load(device);
  }
  postMessage({ type: "ready", ms: Math.round(performance.now() - t0), device, fallback,
                threads: env.backends.onnx.wasm.numThreads, dtype: DTYPE });
  return tts;
})();
ttsPromise.catch((e) => postMessage({ type: "error", id: null, message: String(e) }));

// Requests are handled strictly in arrival order: the main thread
// queues a whole utterance's sentences at once and plays them in order.
// A { cancelBelow } message drops every queued request with a smaller
// id (the player interrupted); a sentence already being generated
// can't be stopped and simply finishes.
let queue = Promise.resolve();
let cancelBelow = 0;
onmessage = ({ data }) => {
  if ("cancelBelow" in data) { cancelBelow = data.cancelBelow; return; }
  const { id, text, voice } = data;
  queue = queue.then(async () => {
    if (id < cancelBelow) { postMessage({ type: "skipped", id }); return; }
    try {
      const tts = await ttsPromise;
      const t = performance.now();
      const out = await tts.generate(text, { voice: voice || VOICE });
      const audio = out.audio; // Float32Array, mono
      postMessage(
        { type: "audio", id, audio, sampleRate: out.sampling_rate,
          ms: Math.round(performance.now() - t) },
        [audio.buffer],
      );
    } catch (e) {
      postMessage({ type: "error", id, message: String(e) });
    }
  });
};
