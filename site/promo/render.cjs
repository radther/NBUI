#!/usr/bin/env node
/*
 * Frame-by-frame renderer for promo.html.
 * Requires: playwright-core (NODE_PATH) + a local Chromium/Chrome + the local site server.
 *
 *   NODE_PATH=/path/to/node_modules node render.cjs
 *
 * Preview specific timestamps:
 *   TIMES=0.5,2.3,5.4 OUT_DIR=/tmp/promo-preview FMT=png node render.cjs
 *
 * Full render:
 *   FRAMES_DIR=/tmp/nbui-promo-frames node render.cjs
 */
const fs = require('fs');
const os = require('os');
const path = require('path');
const { chromium } = require('playwright-core');

const CHROME = process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
const URL = process.env.PROMO_URL || 'http://127.0.0.1:8000/promo/promo.html?capture=1';
const FRAMES_DIR = process.env.FRAMES_DIR || path.join(os.tmpdir(), 'nbui-promo-frames');
const OUT_DIR = process.env.OUT_DIR || '';
const FMT = process.env.FMT || 'jpeg';
const TIMES = process.env.TIMES ? process.env.TIMES.split(',').map(Number) : null;

function sleep(ms) { return new Promise(r => setTimeout(r, ms)); }

(async () => {
  const browser = await chromium.launch({
    executablePath: CHROME,
    headless: true,
    args: [
      '--no-sandbox',
      '--disable-gpu',
      '--hide-scrollbars',
      '--force-device-scale-factor=1',
      '--disable-background-timer-throttling',
      '--autoplay-policy=no-user-gesture-required'
    ]
  });
  const context = await browser.newContext({
    viewport: { width: 1920, height: 1080 },
    deviceScaleFactor: 1
  });
  const page = await context.newPage();
  page.on('pageerror', e => console.error('PAGE ERROR:', e.message));
  page.on('console', msg => { if (msg.type() === 'error') console.error('CONSOLE:', msg.text()); });
  await page.goto(URL, { waitUntil: 'load' });
  await page.evaluate(() => window.__promoReady);
  const meta = await page.evaluate(() => ({
    duration: window.DURATION,
    fps: window.FPS,
    width: window.WIDTH,
    height: window.HEIGHT
  }));
  console.log('meta', JSON.stringify(meta));

  const cdp = await context.newCDPSession(page);

  async function capture(t, file, fmt) {
    await page.evaluate(async (time) => {
      await window.renderFrame(time);
      await new Promise(res => requestAnimationFrame(res));
    }, t);
    const isPng = fmt === 'png';
    const shot = await cdp.send('Page.captureScreenshot', {
      format: isPng ? 'png' : 'jpeg',
      quality: isPng ? undefined : 94,
      fromSurface: true,
      captureBeyondViewport: false,
      optimizeForSpeed: !isPng
    });
    fs.writeFileSync(file, Buffer.from(shot.data, 'base64'));
  }

  if (TIMES) {
    const dir = OUT_DIR || path.join(FRAMES_DIR, 'preview');
    fs.mkdirSync(dir, { recursive: true });
    for (const t of TIMES) {
      const file = path.join(dir, `t-${t.toFixed(2).padStart(6, '0')}.${FMT === 'png' ? 'png' : 'jpg'}`);
      await capture(t, file, FMT);
      console.log('frame', t.toFixed(2), file);
    }
    await browser.close();
    return;
  }

  const total = Math.round(meta.duration * meta.fps);
  const start = Math.max(0, Math.min(total, +(process.env.START || 0)));
  const end = Math.max(start, Math.min(total, +(process.env.END || total)));
  fs.mkdirSync(FRAMES_DIR, { recursive: true });
  const started = Date.now();
  for (let i = start; i < end; i++) {
    const t = i / meta.fps;
    const file = path.join(FRAMES_DIR, `f-${String(i).padStart(5, '0')}.jpg`);
    await capture(t, file, 'jpeg');
    if ((i - start + 1) % 60 === 0 || i === end - 1) {
      const elapsed = ((Date.now() - started) / 1000).toFixed(1);
      console.log(`frame ${i + 1}/${total} (${t.toFixed(2)}s) elapsed=${elapsed}s`);
    }
  }
  console.log('DONE frames', start, '..', end - 1);
  await browser.close();
})().catch(err => { console.error(err); process.exit(1); });
