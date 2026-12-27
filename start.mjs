// node start.mjs <old|new> [case...]  Each case has its own server and a fresh browser profile.
import { chromium, webkit } from 'playwright'; import { spawn } from 'node:child_process'; import fs from 'node:fs';
const [which, ...only] = process.argv.slice(2), dir = 'site/' + which, base = (which === 'old' ? 8400 : 8420) + (process.env.WK ? 40 : 0);
const MAIN = 'index\\.[0-9a-f]+\\.wasm', SIDE = 'side\\.wasm';
const CASES = {
	normal: { want: 'menu', repeat: true },
	'side-cut-once': { drop: SIDE, n: 1, want: 'menu' },
	'side-cut-twice': { drop: SIDE, n: 2, want: 'error' },
	'side-cut-no-sw': { drop: SIDE, n: 9, want: 'error', noSW: true },
	'main-cut-once': { drop: MAIN, n: 1, want: 'menu' },
	'main-cut-8': { drop: MAIN, n: 8, want: 'error' },              // every retry of the loader
	'main-cut-no-sw': { drop: MAIN, n: 1, want: 'error', noSW: true }, // breaks while it compiles
	'throw-in-callback': { want: 'error', js: 'Response.prototype.clone = function () { throw new Error("test: clone failed"); }', noSW: true },
	'no-streaming': { want: 'menu', js: 'delete WebAssembly.instantiateStreaming', noSW: true },
	'no-streaming-main-cut': { drop: MAIN, n: 1, want: 'error', js: 'delete WebAssembly.instantiateStreaming', noSW: true },
	'initfs-rejects': { want: 'error', html: true, noSW: true },
};
let failed = 0;
async function run(name, c, port) {
	const srv = spawn('node', ['tools/server.mjs', dir, port], { stdio: ['ignore', 'pipe', 'inherit'] });
	await new Promise((r) => srv.stdout.on('data', (d) => /serving/.test(d) && r()));
	const U = 'http://localhost:' + port, ctl = (q) => fetch(U + '/__ctl?' + q);
	const b = process.env.WK ? await webkit.launch({ executablePath: process.env.WK }) : await chromium.launch({ channel: 'chrome', args: ['--enable-unsafe-swiftshader', '--use-angle=swiftshader'] });
	try {
		const x = await b.newContext({ viewport: { width: 900, height: 500 }, serviceWorkers: c.noSW ? 'block' : 'allow' }), p = await x.newPage();
		let uncaught = []; p.on('pageerror', (e) => uncaught.push(e.message));
		if (c.js) await p.addInitScript(c.js + ';window.__t=1');
		if (c.html) await p.route(U + '/?touch=0', async (r) => { const q = await r.fetch(); const t = await q.text(); const u = t.replace('const GODOT_CONFIG = {', 'const GODOT_CONFIG = {"persistentPaths":5,'); if (u === t) throw new Error('config not found'); await r.fulfill({ response: q, body: u }); });
		if (c.drop) await ctl('drop=' + encodeURIComponent(c.drop) + '&dropAt=0.5&dropN=' + c.n);
		const state = async (ms) => { const t = Date.now(); for (;;) { const s = await p.evaluate(() => window.phoneRacer?.gameReady ? 'menu' : !document.getElementById('failed').hidden ? 'error' : 'waiting').catch(() => 'waiting'); if (s !== 'waiting' || Date.now() - t > ms) return s; await p.waitForTimeout(200); } };
		await p.goto(U + '/?touch=0');
		const got = await state(c.want === 'menu' ? 150000 : 30000);
		if (c.want === 'error') await p.screenshot({ path: `shots/${process.env.WK ? 'webkit-' : ''}${which}-${name}.png` });
		const s = await p.evaluate(() => ({ notice: document.getElementById('notice').innerText.replace(/\s+/g, ' ').trim(), stage: document.getElementById('stage').textContent }));
		const log = await (await fetch(U + '/__log')).json(), cuts = log.filter((l) => l.dropped).map((l) => l.url.split('.').slice(-3).join('.'));
		const line = [got === c.want ? 'ok  ' : 'FAIL', which, name, '->', got === 'waiting' ? `still "${s.stage}" after 30 s` : got, got === 'error' ? JSON.stringify(s.notice) : '', cuts.length ? `cut ${cuts.length}x` : '', 'uncaught: ' + (uncaught.length ? JSON.stringify([...new Set(uncaught)]) : 'none')];
		if (c.drop && cuts.length !== c.n && c.n !== 9) line.push(`(expected ${c.n} cuts)`);
		if (got === 'error' && !c.js && !c.html) {
			await ctl(''); uncaught = []; await p.click('#reload'); const r = await state(150000); line.push('| Reload -> ' + r + ', uncaught: ' + (uncaught.length || 'none')); if (r !== 'menu') failed++;
		}
		if (c.repeat) { uncaught = []; await p.goto(U + '/?touch=0'); await p.waitForTimeout(300); const r = await state(150000); line.push('| repeat visit -> ' + r + ', uncaught: ' + (uncaught.length || 'none')); if (r !== 'menu') failed++; }
		if (got !== c.want) failed++;
		console.log(line.filter(Boolean).join(' '));
	} catch (e) { failed++; console.log('FAIL', which, name, e.message); } finally { await b.close(); srv.kill(); }
}
const todo = Object.entries(CASES).map(([n, c], i) => [n, c, base + i]).filter(([n]) => !only.length || only.includes(n));
await Promise.all([0, 1, 2].map(async () => { for (let t; (t = todo.shift());) await run(...t); }));
process.exit(failed ? 1 : 0);
