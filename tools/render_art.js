#!/usr/bin/env node
// Grue's images: the app icon, favicon and share card, all of the one
// glowing sphere the game shows on screen while it speaks.
//
// They're drawn by the same CSS as the screen's lamp (web/index.html:
// #lamp in body.speaking - a radial gradient from --lamp through
// --lamp-deep to transparent, on --bg), rendered in headless Chromium,
// so the pictures match the game exactly. The PNGs are committed (in
// web/icons/); re-run this only when the lamp's look changes:
//
//   node tools/render_art.js        (needs Playwright + Chromium)
//
// The text on the share card is set in Inter (SIL Open Font License),
// close to the iPad's own system font the page uses.
const path = require("path");
const { chromium } = require("playwright");

const OUT = path.join(__dirname, "..", "web", "icons");
const BG = "#060708", LAMP = "#e8b25a", LAMP_DEEP = "#8a5a1c", FG = "#d9dcd6", DIM = "#6f7772";

// The screen's lamp, at any size: a circle whose background is the
// gradient, exactly as #lamp's CSS has it.
const sphere = (d) => `<div style="width:${d}px;height:${d}px;border-radius:50%;flex:none;
  background:radial-gradient(circle, ${LAMP} 0%, ${LAMP_DEEP} 45%, transparent 72%)"></div>`;

const page = (w, h, body) => `<!doctype html><html><body style="margin:0;width:${w}px;height:${h}px;
  background:${BG};display:flex;align-items:center;justify-content:center;overflow:hidden;
  font-family:Inter,sans-serif">${body}</body></html>`;

// Icons: the sphere alone on the dark, a little over half the width -
// iOS rounds the corners, and at 16-32 px it still reads as a glow.
const icon = (s) => page(s, s, sphere(Math.round(s * 0.62)));

// Share card (1200 x 630, what a link to the site or the blog post
// shows): the sphere, the title as on the Begin screen (GRUE, letter-
// spaced, in the lamp's colour), and one line saying what it is.
const card = page(1200, 630, `
  <div style="display:flex;align-items:center;gap:72px">
    ${sphere(300)}
    <div>
      <div style="color:${LAMP};font-weight:600;font-size:112px;letter-spacing:.3em;line-height:1">GRUE</div>
      <div style="color:${FG};font-size:38px;margin-top:28px;line-height:1.3">Colossal Cave Adventure,<br>as radio theatre</div>
      <div style="color:${DIM};font-size:26px;margin-top:28px">grue.sohl.com</div>
    </div>
  </div>`);

const shots = [
  ["icon-512.png", 512, 512, icon(512)],   // web app manifest / large icon
  ["icon-180.png", 180, 180, icon(180)],   // apple-touch-icon (iPad home screen)
  ["icon-32.png", 32, 32, icon(32)],       // favicon
  ["card.png", 1200, 630, card],           // og:image / twitter:image
];

(async () => {
  const browser = await chromium.launch();
  for (const [name, w, h, html] of shots) {
    const p = await browser.newPage({ viewport: { width: w, height: h }, deviceScaleFactor: 1 });
    await p.setContent(html);
    await p.evaluate(() => document.fonts.ready);
    await p.screenshot({ path: path.join(OUT, name) });
    await p.close();
    console.log(`${name} ${w}x${h}`);
  }
  await browser.close();
})();
