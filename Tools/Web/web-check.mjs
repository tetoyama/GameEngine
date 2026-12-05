// =======================================================================
//
// web-check.mjs
//
// Tools/Web/Invoke-WebCheck.ps1 から emsdk 同梱の Node (24, 組み込み WebSocket) で動かす。
//   1. サイトのフォルダを 127.0.0.1 の空きポートで配信する (.wasm は application/wasm)
//   2. Chrome / Edge を --headless=new (窓もフォーカスも無し) と WebGPU 有効で起動し、DevTools Protocol で操作する
//   3. index.html?capture=N を開き、Player が N Frame 目の Output を書いたら (window.geResult) PNG に保存する
//      併せて Canvas (Present 結果) の Screenshot も撮る
//   4. Console / 例外をログへ書き、最後の行に `[web-check] result: {json}` を出す
//
// 使い方: node web-check.mjs --site <dir> --browser <exe> --capture <png> [--canvas <png>] [--log <txt>]
//                            [--capture-frame 60] [--size 1280x720] [--timeout 180]
//
// =======================================================================
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { mkdtempSync, readFileSync, writeFileSync, appendFileSync, existsSync, rmSync, statSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, extname, normalize, resolve, sep } from 'node:path';

const args = {};
for (let i = 2; i < process.argv.length; i += 2) args[process.argv[i].replace(/^--/, '')] = process.argv[i + 1];
const site = resolve(args.site ?? '.');
const captureFrame = Number(args['capture-frame'] ?? 60);
const size = args.size ?? '1280x720';
const timeoutSeconds = Number(args.timeout ?? 180);
const logPath = args.log;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const log = (line) => { console.log(line); if (logPath) appendFileSync(logPath, line + '\n'); };
if (logPath) writeFileSync(logPath, '');

function finish(result, code) {
  console.log('[web-check] result: ' + JSON.stringify(result));
  process.exitCode = code;
}

// ---- 静的サーバー --------------------------------------------------------------------------
const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.wasm': 'application/wasm', '.gepak': 'application/octet-stream', '.png': 'image/png' };
const server = createServer((request, response) => {
  const path = normalize(join(site, decodeURIComponent(new URL(request.url, 'http://x').pathname)));
  const file = path.endsWith(sep) ? join(path, 'index.html') : path;
  if (!file.startsWith(site) || !existsSync(file) || !statSync(file).isFile()) { response.writeHead(404).end(); return; }
  const body = readFileSync(file);
  response.writeHead(200, { 'Content-Type': types[extname(file)] ?? 'application/octet-stream', 'Content-Length': body.length, 'Cache-Control': 'no-store' });
  response.end(body);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const port = server.address().port;

// ---- Browser (headless) --------------------------------------------------------------------
const [width, height] = size.split('x').map(Number);
const profile = mkdtempSync(join(tmpdir(), 'ge-webcheck-'));
const browser = spawn(args.browser, [
  '--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-extensions', '--mute-audio',
  '--enable-unsafe-webgpu', '--enable-gpu', '--ignore-gpu-blocklist',
  `--window-size=${width + 64},${height + 160}`, '--remote-debugging-port=0', `--user-data-dir=${profile}`, 'about:blank',
], { stdio: 'ignore', windowsHide: true });

let socket;
let result = { kind: 'web-check', status: 'error' };
try {
  // DevToolsActivePort (1 行目 = ポート) を待つ。
  const portFile = join(profile, 'DevToolsActivePort');
  for (let i = 0; i < 100 && !existsSync(portFile); ++i) await sleep(100);
  const devtoolsPort = readFileSync(portFile, 'utf8').split('\n')[0].trim();
  const targets = await (await fetch(`http://127.0.0.1:${devtoolsPort}/json/list`)).json();
  const page = targets.find((t) => t.type === 'page');
  socket = new WebSocket(page.webSocketDebuggerUrl);
  await new Promise((r, j) => { socket.onopen = r; socket.onerror = j; });
  let nextId = 0;
  const pending = new Map();
  socket.onmessage = (event) => {
    const message = JSON.parse(event.data);
    if (message.id !== undefined) {
      const entry = pending.get(message.id);
      pending.delete(message.id);
      message.error ? entry.reject(new Error(JSON.stringify(message.error))) : entry.resolve(message.result);
    } else if (message.method === 'Runtime.consoleAPICalled') {
      log(`[console.${message.params.type}] ` + message.params.args.map((a) => a.value ?? a.description ?? '').join(' '));
    } else if (message.method === 'Runtime.exceptionThrown') {
      const details = message.params.exceptionDetails;
      log('[exception] ' + (details.exception?.description ?? details.text));
    } else if (message.method === 'Log.entryAdded') {
      log(`[browser.${message.params.entry.level}] ${message.params.entry.text}`);
    }
  };
  const send = (method, params = {}) => new Promise((resolve, reject) => {
    const id = ++nextId;
    pending.set(id, { resolve, reject });
    socket.send(JSON.stringify({ id, method, params }));
  });
  const evaluate = async (expression) => (await send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true })).result.value;

  await send('Runtime.enable');
  await send('Log.enable');
  await send('Page.enable');
  const version = await send('Browser.getVersion');
  log(`[web-check] ${version.product} serving ${site} on http://127.0.0.1:${port}/`);
  const url = `http://127.0.0.1:${port}/index.html?capture=${captureFrame}&size=${size}`;
  const started = Date.now();
  await send('Page.navigate', { url });

  let state = { status: 'running' };
  while (Date.now() - started < timeoutSeconds * 1000) {
    await sleep(500);
    state = await evaluate('JSON.stringify(window.geResult || { status: "loading" })').then(JSON.parse).catch(() => ({ status: 'loading' }));
    if (state.status !== 'running' && state.status !== 'loading') break;
  }
  const seconds = (Date.now() - started) / 1000;
  const adapter = await evaluate(`(async () => { const a = navigator.gpu && await navigator.gpu.requestAdapter(); if (!a) return 'none'; const i = a.info || {}; return [i.vendor, i.architecture, i.device, i.description].filter(Boolean).join(' / '); })()`)
    .catch(() => 'unknown');
  result = { kind: 'web-check', status: state.status, seconds, url, adapter: typeof adapter === 'string' ? adapter : JSON.stringify(adapter), message: state.message };
  if (state.status === 'captured' && state.dataUrl) {
    writeFileSync(args.capture, Buffer.from(state.dataUrl.split(',')[1], 'base64'));
    result.capture = args.capture;
    if (args.canvas) {
      // Present された Canvas。Capture の数 Frame 後の絵 (Output を Swapchain へ線形補間で写したもの)。
      const rect = JSON.parse(await evaluate('JSON.stringify(document.getElementById("canvas").getBoundingClientRect())'));
      const shot = await send('Page.captureScreenshot', { format: 'png', clip: { x: rect.x, y: rect.y, width: rect.width, height: rect.height, scale: 1 } });
      writeFileSync(args.canvas, Buffer.from(shot.data, 'base64'));
      result.canvas = args.canvas;
    }
  } else if (state.status === 'running' || state.status === 'loading') {
    result.status = 'timeout';
  }
  const playerLogs = await evaluate('JSON.stringify(window.geLogs || [])').then(JSON.parse).catch(() => []);
  result.errors = playerLogs.filter((l) => / error /.test(l)).length;
} catch (error) {
  result.message = String(error && error.stack || error);
} finally {
  try { socket?.close(); } catch {}
  browser.kill();
  server.close();
  await sleep(500);
  try { rmSync(profile, { recursive: true, force: true }); } catch {}
}
finish(result, result.status === 'captured' ? 0 : 1);
