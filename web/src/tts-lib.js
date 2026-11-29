// Entry point for vendor/tts-lib.js, the speech library bundle
// (built by `npm run bundle`). Bundling kokoro-js from its ES module
// source together with transformers.js, rather than using kokoro-js's
// prebuilt kokoro.web.js, exposes transformers.js's full `env`: the
// ONNX runtime's thread count, and local-only model loading.
export { KokoroTTS } from "kokoro-js";
export { env } from "@huggingface/transformers";
