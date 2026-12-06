// End-to-end tests: serve build/wasm, open it in headless Chrome and drive the
// editor with real keyboard and mouse input over the DevTools Protocol.
//
// Needs Node 22+ (built-in WebSocket) and an installed Chrome; no npm packages.
// The app must be built with EDITOR_TEST_HOOKS=ON, which tools/build-wasm.ps1
// does unless told otherwise; that exposes `editorTest` (see src/TestHooks.h)
// for reading the app's state and finding where to click.
//
//   node tests/e2e/run.mjs [--build-dir build/wasm] [--chrome <path>] [--no-clipboard]
//
// Screenshots are written to tests/e2e/out/.

import { spawn } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { mkdir, mkdtemp, readFile, rm, stat, writeFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { inflateSync } from 'node:zlib';

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const args = process.argv.slice(2);
const option = (name, fallback) => {
    const index = args.indexOf(name);
    return index >= 0 ? args[index + 1] : fallback;
};
const buildDir = path.resolve(repoRoot, option('--build-dir', 'build/wasm'));
const outDir = path.join(repoRoot, 'tests', 'e2e', 'out');
const clipboardTests = !args.includes('--no-clipboard');

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// --- static file server -------------------------------------------------------

const MIME = {
    '.html': 'text/html',
    '.js': 'text/javascript',
    '.wasm': 'application/wasm',
    '.svg': 'image/svg+xml',
};

function startServer() {
    const server = createServer(async (request, response) => {
        // Only regular files inside the build folder are served.
        const name = decodeURIComponent(new URL(request.url, 'http://localhost').pathname).replace(/^\/+/, '');
        const file = path.resolve(buildDir, name);
        const insideBuildDir = file.startsWith(buildDir + path.sep);
        const stats = insideBuildDir ? await stat(file).catch(() => null) : null;
        const body = stats?.isFile() ? await readFile(file).catch(() => null) : null;
        if (!body) {
            response.writeHead(404).end();
            return;
        }
        response.writeHead(200, { 'Content-Type': MIME[path.extname(file)] ?? 'application/octet-stream' });
        response.end(body);
    });
    return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
}

// --- Chrome + DevTools Protocol -----------------------------------------------

function findChrome() {
    const candidates = [
        option('--chrome'),
        process.env.CHROME_PATH,
        `${process.env.ProgramFiles}\\Google\\Chrome\\Application\\chrome.exe`,
        `${process.env['ProgramFiles(x86)']}\\Google\\Chrome\\Application\\chrome.exe`,
        `${process.env.LOCALAPPDATA}\\Google\\Chrome\\Application\\chrome.exe`,
        '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
        '/usr/bin/google-chrome',
        '/usr/bin/chromium',
    ];
    const found = candidates.find((candidate) => candidate && existsSync(candidate));
    if (!found) throw new Error('Chrome not found; pass --chrome <path> or set CHROME_PATH');
    return found;
}

async function launchChrome() {
    const profileDir = await mkdtemp(path.join(tmpdir(), 'editor-e2e-'));
    const chrome = spawn(findChrome(), [
        '--headless=new',
        '--remote-debugging-port=0',
        `--user-data-dir=${profileDir}`,
        '--no-first-run',
        '--no-default-browser-check',
        '--window-size=1000,700',
        'about:blank',
    ], { stdio: 'ignore' });

    const portFile = path.join(profileDir, 'DevToolsActivePort');
    for (let attempt = 0; attempt < 100 && !existsSync(portFile); attempt++) await sleep(100);
    if (!existsSync(portFile)) throw new Error('Chrome did not open its debugging port');
    const [port, browserPath] = readFileSync(portFile, 'utf8').trim().split('\n');

    const socket = new WebSocket(`ws://127.0.0.1:${port}${browserPath}`);
    await new Promise((resolve, reject) => {
        socket.addEventListener('open', resolve, { once: true });
        socket.addEventListener('error', reject, { once: true });
    });

    const close = async () => {
        socket.close();
        chrome.kill();
        await sleep(300);
        await rm(profileDir, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 }).catch(() => {});
    };
    return { socket, close };
}

class Session {
    #socket;
    #nextId = 1;
    #pending = new Map();
    #eventWaiters = new Map();
    sessionId;
    consoleErrors = [];
    consoleWarnings = [];

    constructor(socket) {
        this.#socket = socket;
        // If Chrome goes away, fail the calls still waiting instead of hanging.
        const failPending = (reason) => {
            for (const call of this.#pending.values()) call.reject(new Error(`${call.method}: ${reason}`));
            this.#pending.clear();
        };
        socket.addEventListener('close', () => failPending('the connection to Chrome closed'));
        socket.addEventListener('error', () => failPending('the connection to Chrome failed'));
        socket.addEventListener('message', (event) => {
            const message = JSON.parse(event.data);
            if (message.id) {
                const call = this.#pending.get(message.id);
                this.#pending.delete(message.id);
                if (message.error) call.reject(new Error(`${call.method}: ${message.error.message}`));
                else call.resolve(message.result);
            } else if (this.#eventWaiters.get(message.method)?.length) {
                this.#eventWaiters.get(message.method).shift()(message.params);
            } else if (message.method === 'Page.javascriptDialogOpening') {
                // The app warns before the page is left with unsaved changes; the tests leave anyway.
                this.send('Page.handleJavaScriptDialog', { accept: true }).catch(() => {});
            } else if (message.method === 'Runtime.exceptionThrown') {
                this.consoleErrors.push(message.params.exceptionDetails.exception?.description ?? 'exception');
            } else if (message.method === 'Runtime.consoleAPICalled') {
                const line = message.params.args.map((arg) => arg.value ?? arg.description).join(' ');
                if (message.params.type === 'error') this.consoleErrors.push(line);
                else if (message.params.type === 'warning') this.consoleWarnings.push(line);
            }
        });
    }

    send(method, params = {}, useSession = true) {
        const id = this.#nextId++;
        const message = { id, method, params };
        if (useSession && this.sessionId) message.sessionId = this.sessionId;
        return new Promise((resolve, reject) => {
            this.#pending.set(id, { resolve, reject, method });
            this.#socket.send(JSON.stringify(message));
        });
    }

    // Resolves with the parameters of the next event of this kind.
    nextEvent(method) {
        return new Promise((resolve) => {
            if (!this.#eventWaiters.has(method)) this.#eventWaiters.set(method, []);
            this.#eventWaiters.get(method).push(resolve);
        });
    }

    async evaluate(expression) {
        const { result, exceptionDetails } = await this.send('Runtime.evaluate', {
            expression, returnByValue: true, awaitPromise: true,
        });
        if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
        return result.value;
    }
}

// --- screenshots as pixels --------------------------------------------------------

// Decodes a PNG as Chrome writes it (8 bits per channel, RGB or RGBA, not
// interlaced) into { width, height, channels, pixels }.
function decodePng(buffer) {
    let offset = 8;
    let header = null;
    const data = [];
    while (offset < buffer.length) {
        const length = buffer.readUInt32BE(offset);
        const type = buffer.toString('latin1', offset + 4, offset + 8);
        const chunk = buffer.subarray(offset + 8, offset + 8 + length);
        if (type === 'IHDR') header = { width: chunk.readUInt32BE(0), height: chunk.readUInt32BE(4), depth: chunk[8], colour: chunk[9], interlace: chunk[12] };
        if (type === 'IDAT') data.push(chunk);
        offset += 12 + length;
    }
    if (!header || header.depth !== 8 || ![2, 6].includes(header.colour) || header.interlace !== 0) throw new Error('unexpected PNG format');
    const channels = header.colour === 6 ? 4 : 3;
    const stride = header.width * channels;
    const raw = inflateSync(Buffer.concat(data));
    const pixels = Buffer.alloc(stride * header.height);
    for (let row = 0; row < header.height; row++) {
        const filter = raw[row * (stride + 1)];
        for (let column = 0; column < stride; column++) {
            const at = row * stride + column;
            const left = column >= channels ? pixels[at - channels] : 0;
            const up = row > 0 ? pixels[at - stride] : 0;
            const upLeft = row > 0 && column >= channels ? pixels[at - stride - channels] : 0;
            const estimate = left + up - upLeft;
            const paeth = Math.abs(estimate - left) <= Math.abs(estimate - up) && Math.abs(estimate - left) <= Math.abs(estimate - upLeft)
                ? left : (Math.abs(estimate - up) <= Math.abs(estimate - upLeft) ? up : upLeft);
            const predicted = [0, left, up, (left + up) >> 1, paeth][filter];
            pixels[at] = (raw[row * (stride + 1) + 1 + column] + predicted) & 0xFF;
        }
    }
    return { width: header.width, height: header.height, channels, pixels };
}

// --- input helpers ------------------------------------------------------------

const MODIFIER = { alt: 1, ctrl: 2, meta: 4, shift: 8 };
const SPECIAL_KEYS = {
    Enter: { code: 'Enter', keyCode: 13, text: '\r' },
    Tab: { code: 'Tab', keyCode: 9 },
    Backspace: { code: 'Backspace', keyCode: 8 },
    Delete: { code: 'Delete', keyCode: 46 },
    Escape: { code: 'Escape', keyCode: 27 },
    Insert: { code: 'Insert', keyCode: 45 },
    Home: { code: 'Home', keyCode: 36 },
    End: { code: 'End', keyCode: 35 },
    PageUp: { code: 'PageUp', keyCode: 33 },
    PageDown: { code: 'PageDown', keyCode: 34 },
    ArrowLeft: { code: 'ArrowLeft', keyCode: 37 },
    ArrowUp: { code: 'ArrowUp', keyCode: 38 },
    ArrowRight: { code: 'ArrowRight', keyCode: 39 },
    ArrowDown: { code: 'ArrowDown', keyCode: 40 },
};

function keyDescription(key) {
    if (SPECIAL_KEYS[key]) return { key, ...SPECIAL_KEYS[key] };
    if (/^[a-z]$/i.test(key)) return { key, code: `Key${key.toUpperCase()}`, keyCode: key.toUpperCase().charCodeAt(0) };
    if (/^[0-9]$/.test(key)) return { key, code: `Digit${key}`, keyCode: key.charCodeAt(0) };
    if (key === ' ') return { key, code: 'Space', keyCode: 32 };
    return { key, code: '', keyCode: 0 };
}

function makeInput(session) {
    const modifierBits = (mods) => Object.entries(MODIFIER).reduce((bits, [name, bit]) => bits | (mods[name] ? bit : 0), 0);

    // Presses one key. `commands` are the browser editing commands a real key
    // press would trigger (copy, cut, paste), which synthetic keys do not.
    async function press(key, mods = {}, commands = []) {
        const description = keyDescription(key);
        const modifiers = modifierBits(mods);
        const printable = !mods.ctrl && !mods.alt && !mods.meta;
        const text = printable ? (description.text ?? (key.length === 1 ? key : undefined)) : undefined;
        const base = {
            key: description.key, code: description.code, modifiers,
            windowsVirtualKeyCode: description.keyCode, nativeVirtualKeyCode: description.keyCode,
        };
        await session.send('Input.dispatchKeyEvent', {
            ...base, type: text ? 'keyDown' : 'rawKeyDown', text, unmodifiedText: text, commands,
        });
        await session.send('Input.dispatchKeyEvent', { ...base, type: 'keyUp' });
    }

    async function type(text) {
        for (const character of text) {
            if (character === '\n') await press('Enter');
            else await press(character);
        }
        await sleep(50);
    }

    async function mouse(type, x, y, extra = {}) {
        await session.send('Input.dispatchMouseEvent', { type, x, y, button: 'none', ...extra });
    }

    async function click(x, y, { count = 1, button = 'left' } = {}) {
        await mouse('mouseMoved', x, y);
        for (let clickCount = 1; clickCount <= count; clickCount++) {
            await mouse('mousePressed', x, y, { button, buttons: button === 'left' ? 1 : 2, clickCount });
            await mouse('mouseReleased', x, y, { button, clickCount });
        }
        await sleep(50);
    }

    async function drag(from, to) {
        await mouse('mouseMoved', from.x, from.y);
        await mouse('mousePressed', from.x, from.y, { button: 'left', buttons: 1, clickCount: 1 });
        const steps = 8;
        for (let step = 1; step <= steps; step++) {
            const x = from.x + ((to.x - from.x) * step) / steps;
            const y = from.y + ((to.y - from.y) * step) / steps;
            await mouse('mouseMoved', x, y, { button: 'left', buttons: 1 });
        }
        await mouse('mouseReleased', to.x, to.y, { button: 'left', clickCount: 1 });
        await sleep(50);
    }

    async function wheel(x, y, deltaY, deltaX = 0) {
        await mouse('mouseWheel', x, y, { deltaX, deltaY });
        await sleep(150);
    }

    return { press, type, click, drag, wheel };
}

// --- test run -----------------------------------------------------------------

function loadScintillaConstants() {
    const header = readFileSync(path.join(buildDir, '_deps', 'scintilla-src', 'include', 'Scintilla.h'), 'utf8');
    const constants = {};
    for (const [, name, value] of header.matchAll(/^#define (SCI?_\w+) (-?\d+)$/gm)) constants[name] = Number(value);
    return constants;
}

// The languages with syntax highlighting, as the Rust core has them:
// [{ command, name, lexer, description }].
function loadLanguages() {
    const data = readFileSync(path.join(repoRoot, 'rust', 'editor_core', 'src', 'language_data.rs'), 'utf8');
    const pattern = /command: (\d+),\s+name: "([^"]+)",\s+lexer: "([^"]+)",\s+description: "([^"]*)",/g;
    return [...data.matchAll(pattern)].map(([, command, name, lexer, description]) => ({ command: Number(command), name, lexer, description }));
}

// Command ids by name, e.g. CMD.IDM_FILE_NEW.
function loadCommandIds() {
    const header = readFileSync(path.join(repoRoot, 'src', 'generated', 'CommandIds.h'), 'utf8');
    const ids = {};
    for (const [, name, value] of header.matchAll(/^inline constexpr int (\w+) = (\d+);$/gm)) ids[name] = Number(value);
    return ids;
}

async function main() {
    if (!existsSync(path.join(buildDir, 'editor.wasm'))) throw new Error(`No build found in ${buildDir}`);
    const SCI = loadScintillaConstants();
    const CMD = loadCommandIds();
    await mkdir(outDir, { recursive: true });

    const server = await startServer();
    const origin = `http://127.0.0.1:${server.address().port}`;
    const browser = await launchChrome();
    const session = new Session(browser.socket);
    const results = [];
    const check = (name, passed, detail = '') => {
        results.push({ name, passed });
        console.log(`${passed ? 'PASS' : 'FAIL'}  ${name}${passed || !detail ? '' : `  -> ${detail}`}`);
    };
    const note = (text) => console.log(`NOTE  ${text}`);

    try {
        const { targetId } = await session.send('Target.createTarget', { url: 'about:blank' }, false);
        session.sessionId = (await session.send('Target.attachToTarget', { targetId, flatten: true }, false)).sessionId;
        await session.send('Runtime.enable');
        await session.send('Page.enable');
        await session.send('Emulation.setFocusEmulationEnabled', { enabled: true });
        await session.send('Browser.grantPermissions', {
            origin, permissions: ['clipboardReadWrite', 'clipboardSanitizedWrite'],
        }, false);

        const setViewport = async (width, height, deviceScaleFactor = 1) => {
            await session.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor, mobile: false });
            await sleep(400);
        };
        const screenshot = async (name) => {
            const { data } = await session.send('Page.captureScreenshot', { format: 'png' });
            await writeFile(path.join(outDir, `${name}.png`), Buffer.from(data, 'base64'));
        };
        // How much of an area of the page is covered by text: the share of its pixels that are dark.
        const inkIn = async (x, y, width, height) => {
            const { data } = await session.send('Page.captureScreenshot', { format: 'png', clip: { x, y, width, height, scale: 1 } });
            const image = decodePng(Buffer.from(data, 'base64'));
            let dark = 0;
            for (let at = 0; at < image.pixels.length; at += image.channels) {
                if (Math.min(image.pixels[at], image.pixels[at + 1]) < 128) dark++;
            }
            return dark / (image.width * image.height);
        };

        // Loads the app and waits for its test hooks. A page that is being
        // replaced loses its hooks first, so the wait cannot be met by it.
        // A visit normally starts with a text about the app; the checks want
        // an empty document, which "?welcome=0" in the address gives.
        const loadApp = async (query = '?welcome=0') => {
            await session.evaluate('delete globalThis.editorTest').catch(() => {});
            await session.send('Page.navigate', { url: `${origin}/editor.html${query}` });
            for (let attempt = 0; attempt < 300; attempt++) {
                await sleep(200);
                if (await session.evaluate("typeof globalThis.editorTest === 'object'").catch(() => false)) {
                    await sleep(500);
                    return true;
                }
            }
            return false;
        };

        await setViewport(1000, 700);
        const ready = await loadApp();
        check('app starts and exposes the test hooks', ready);
        if (!ready) throw new Error('the app did not start with test hooks; build it with tools/build-wasm.ps1 (without -NoTestHooks)');

        const input = makeInput(session);
        // Looks a constant up by name and fails loudly on a misspelt one.
        const constant = (table, name) => {
            if (!(name in table)) throw new Error(`unknown constant ${name}`);
            return table[name];
        };
        const sci = (message, wParam = 0, lParam = 0) =>
            session.evaluate(`editorTest.send(${constant(SCI, message)}, ${wParam}, ${lParam})`);
        const text = () => session.evaluate('editorTest.text()');
        const selection = async () => [await sci('SCI_GETSELECTIONSTART'), await sci('SCI_GETSELECTIONEND')];
        const caret = () => sci('SCI_GETCURRENTPOS');
        // Empties the document and makes it count as unchanged. The three steps go
        // in one call so the app never sees a half-reset document, and the save
        // point is set explicitly because SCI_EMPTYUNDOBUFFER moves it silently.
        const reset = () => session.evaluate(`editorTest.send(${constant(SCI, 'SCI_CLEARALL')});
            editorTest.send(${constant(SCI, 'SCI_SETSAVEPOINT')});
            editorTest.send(${constant(SCI, 'SCI_EMPTYUNDOBUFFER')});`);
        // [x, y, width, height] of a part of the window in page coordinates (see TestHooks.h), or null.
        const rect = (what) => session.evaluate(`editorTest.rect(${JSON.stringify(what)})`);
        const clickOn = async (what, options) => {
            const area = await rect(what);
            if (!area) throw new Error(`nothing on screen to click for "${what}"`);
            await input.click(area[0] + area[2] / 2, area[1] + area[3] / 2, options);
            await sleep(150);
        };
        // Page coordinates of the middle of the character cell that starts at `position`.
        const pointAt = async (position, offsetX = 1) => {
            const [editorX, editorY] = await rect('editor');
            return {
                x: editorX + (await sci('SCI_POINTXFROMPOSITION', 0, position)) + offsetX,
                y: editorY + (await sci('SCI_POINTYFROMPOSITION', 0, position)) + (await sci('SCI_TEXTHEIGHT')) / 2,
            };
        };
        const same = (actual, expected) => JSON.stringify(actual) === JSON.stringify(expected);
        // Waits until `probe` returns something truthy (the app updates some state asynchronously).
        const until = async (probe) => {
            for (let attempt = 0; attempt < 30; attempt++) {
                const value = await probe();
                if (value) return value;
                await sleep(50);
            }
            return probe();
        };
        const tabs = () => session.evaluate('editorTest.tabs()');
        const titles = async () => (await tabs()).tabs.map((tab) => tab.title);
        const command = (name) => session.evaluate(`editorTest.command(${constant(CMD, name)})`);
        const trigger = async (name) => {
            const ran = await session.evaluate(`editorTest.trigger(${constant(CMD, name)})`);
            await sleep(150);
            return ran;
        };
        const popupItems = () => session.evaluate('editorTest.popupItems()');
        const dialogText = () => session.evaluate('editorTest.dialogText()');
        const eol = ['\r\n', '\r', '\n'][await sci('SCI_GETEOLMODE')];
        const eolName = ['Windows (CR LF)', 'Macintosh (CR)', 'Unix (LF)'][await sci('SCI_GETEOLMODE')];
        const statusBar = () => session.evaluate('editorTest.statusBar()');
        // Checks the six status bar panels: document type, size, position, line endings, encoding, typing mode.
        // The bar refreshes when the editor next repaints, so allow it a moment.
        const checkStatusBar = async (name, size, position, typingMode = 'INS') => {
            const expected = ['Normal text file', size, position, eolName, 'UTF-8', typingMode];
            let actual = await statusBar();
            for (let attempt = 0; attempt < 20 && !same(actual, expected); attempt++) {
                await sleep(50);
                actual = await statusBar();
            }
            check(`status bar: ${name}`, same(actual, expected), JSON.stringify(actual));
        };

        // Headless Chrome runs on the same system as this script.
        const systemEolName = process.platform === 'win32' ? 'Windows (CR LF)' : 'Unix (LF)';
        check(`a new document gets the line endings of this system, ${systemEolName}`, eolName === systemEolName, eolName);
        await checkStatusBar('empty document', 'length: 0    lines: 1', 'Ln: 1    Col: 1    Pos: 1');
        const initialTabs = await tabs();
        check('starts with one unchanged document called "new 1"',
            initialTabs.current === 0 && same(initialTabs.tabs, [{ file: false, modified: false, title: 'new 1' }]), JSON.stringify(initialTabs));

        // Typing -----------------------------------------------------------------
        await input.type('abc');
        check('typing works right after load, without clicking first', (await text()) === 'abc', await text());
        await input.click(400, 300);
        await reset();

        await input.type('Hello world\næøå ÆØÅ');
        const typed = `Hello world${eol}æøå ÆØÅ`;
        check('typed text, Enter and æøå arrive in the document', (await text()) === typed, JSON.stringify(await text()));
        await screenshot('01-typed');

        // Status bar: length and Pos count bytes (æøå ÆØÅ is 13), Col and Sel count characters.
        const typedBytes = 11 + eol.length + 13;
        await checkStatusBar('after typing two lines', `length: ${typedBytes}    lines: 2`, `Ln: 2    Col: 8    Pos: ${typedBytes + 1}`);
        await input.press('a', { ctrl: true });
        // Select All leaves the caret at the start of the document, as in Notepad++.
        // A line ending counts as one selected character per byte, so CR LF is two.
        await checkStatusBar('everything selected', `length: ${typedBytes}    lines: 2`, `Ln: 1    Col: 1    Sel: ${18 + eol.length} | 2`);
        await input.press('Home', { ctrl: true });
        for (let step = 0; step < 5; step++) await input.press('ArrowRight', { shift: true });
        await checkStatusBar('five characters selected', `length: ${typedBytes}    lines: 2`, 'Ln: 1    Col: 6    Sel: 5 | 1');
        await input.press('Insert');
        await checkStatusBar('Insert switches to overtype', `length: ${typedBytes}    lines: 2`, 'Ln: 1    Col: 6    Sel: 5 | 1', 'OVR');
        await input.press('Insert');
        await checkStatusBar('Insert switches back', `length: ${typedBytes}    lines: 2`, 'Ln: 1    Col: 6    Sel: 5 | 1');
        await input.press('End', { ctrl: true });

        // Simulated dead key: Chrome reports the accent as key "Dead", then the composed letter.
        await session.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'Dead', code: 'Equal', windowsVirtualKeyCode: 221 });
        await session.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Dead', code: 'Equal', windowsVirtualKeyCode: 221 });
        await input.press('é');
        check('dead-key sequence (simulated) inserts the composed letter', (await text()) === `${typed}é`, JSON.stringify(await text()));
        await input.press('Backspace');
        check('Backspace deletes the previous character', (await text()) === typed);

        // Keyboard navigation and selection -----------------------------------------
        const lineTwo = 'Hello world'.length + eol.length;
        const length = await sci('SCI_GETLENGTH');
        await input.press('Home', { ctrl: true });
        check('Ctrl+Home moves to the start of the document', (await caret()) === 0);
        await input.press('End');
        check('End moves to the end of the line', (await caret()) === 11, String(await caret()));
        await input.press('ArrowLeft');
        check('ArrowLeft moves one character', (await caret()) === 10);
        await input.press('ArrowDown');
        check('ArrowDown moves to the next line', (await caret()) > lineTwo, String(await caret()));
        await input.press('Home');
        check('Home moves to the start of the line', (await caret()) === lineTwo, String(await caret()));
        await input.press('End', { ctrl: true });
        check('Ctrl+End moves to the end of the document', (await caret()) === length);
        await input.press('Home', { ctrl: true });
        for (let step = 0; step < 5; step++) await input.press('ArrowRight', { shift: true });
        check('Shift+ArrowRight extends the selection', same(await selection(), [0, 5]), String(await selection()));
        await input.press('End', { shift: true });
        check('Shift+End selects to the end of the line', same(await selection(), [0, 11]), String(await selection()));
        await input.press('Home', { ctrl: true });
        await input.press('ArrowRight', { ctrl: true });
        check('Ctrl+ArrowRight moves by word', (await caret()) === 6, String(await caret()));
        await input.press('a', { ctrl: true });
        check('Ctrl+A selects everything', same(await selection(), [0, length]), String(await selection()));
        await input.press('Delete');
        check('Delete removes the selection', (await text()) === '');

        // Mouse ------------------------------------------------------------------
        await reset();
        await input.type('Hello world');
        await input.click(...Object.values(await pointAt(6)));
        check('a click places the caret', (await caret()) === 6, String(await caret()));
        await input.drag(await pointAt(6), await pointAt(11));
        check('dragging selects text', same(await selection(), [6, 11]), String(await selection()));
        await screenshot('02-mouse-selection');
        const wordPoint = await pointAt(2);
        await input.click(wordPoint.x, wordPoint.y, { count: 2 });
        check('double-click selects a word', same(await selection(), [0, 5]), String(await selection()));

        // Things Scintilla would do in a blocking nested event loop ------------------
        await input.click(wordPoint.x, wordPoint.y, { button: 'right' });
        await sleep(300);
        await input.press('End');
        await input.type('!');
        check('right-click leaves the editor responsive', (await text()) === 'Hello world!', JSON.stringify(await text()));
        await input.click(wordPoint.x, wordPoint.y, { count: 2 });
        await input.drag(wordPoint, await pointAt(9));
        await input.press('End');
        await input.type('?');
        check('dragging from inside a selection leaves the editor responsive and the text in place',
            (await text()) === 'Hello world!?', JSON.stringify(await text()));

        // Undo, redo, Tab ------------------------------------------------------------
        await reset();
        await input.type('one');
        await input.press('Enter');
        await input.type('two');
        const beforeUndo = await text();
        for (let step = 0; step < 20 && (await sci('SCI_CANUNDO')); step++) await input.press('z', { ctrl: true });
        check('Ctrl+Z undoes back to an empty document', (await text()) === '', JSON.stringify(await text()));
        for (let step = 0; step < 20 && (await sci('SCI_CANREDO')); step++) await input.press('y', { ctrl: true });
        check('Ctrl+Y redoes everything', (await text()) === beforeUndo, JSON.stringify(await text()));
        // Tab must not hand keyboard focus to the browser: keys have to keep working after it.
        await reset();
        await input.type('a');
        await input.press('Tab');
        await input.type('b');
        check('Tab inserts a tab', (await text()) === 'a\tb', JSON.stringify(await text()));
        await input.press('a', { ctrl: true });
        const selectedAfterTab = await selection();
        await input.type('still typing');
        check('the keyboard keeps working after Tab',
            same(selectedAfterTab, [0, 3]) && (await text()) === 'still typing',
            `${selectedAfterTab} / ${JSON.stringify(await text())}`);

        // Editor shortcuts must not also run the browser's shortcut of the same
        // name, while keys the editor does not use stay with the browser.
        await session.evaluate(`window.addEventListener('keydown', (event) =>
            setTimeout(() => { globalThis.lastKeyDefaultCancelled = event.defaultPrevented; }, 0), true)`);
        // Cleared first and then awaited, so a key press that never arrives is
        // reported as undefined instead of repeating the previous answer.
        const browserDefaultCancelled = async (key, mods, commands) => {
            await session.evaluate('globalThis.lastKeyDefaultCancelled = undefined');
            await input.press(key, mods, commands);
            for (let attempt = 0; attempt < 30; attempt++) {
                const cancelled = await session.evaluate('globalThis.lastKeyDefaultCancelled');
                if (cancelled !== undefined) return cancelled;
                await sleep(50);
            }
            return undefined;
        };
        await reset();
        await input.type('abc');
        const duplicateCancelled = await browserDefaultCancelled('d', { ctrl: true });
        check('Ctrl+D duplicates the line without opening the browser bookmark dialog',
            (await text()) === `abc${eol}abc` && duplicateCancelled === true,
            `${JSON.stringify(await text())}, default cancelled: ${duplicateCancelled}`);
        check('Ctrl+L (cut line) does not jump to the browser address bar',
            (await browserDefaultCancelled('l', { ctrl: true })) === true);
        check('Ctrl+P, which the editor does not use yet, is left to the browser',
            (await browserDefaultCancelled('p', { ctrl: true })) === false);
        await reset();
        const saveGreyedOut = await until(async () => !(await command('IDM_FILE_SAVE')).enabled);
        const greyedSaveKeyCancelled = await browserDefaultCancelled('s', { ctrl: true });
        check('Ctrl+S stays with the app even while there is nothing to save',
            saveGreyedOut === true && greyedSaveKeyCancelled === true,
            `Save greyed out: ${saveGreyedOut}, default cancelled: ${greyedSaveKeyCancelled}`);
        check('plain typing is left to the browser input handling',
            (await browserDefaultCancelled('x', {})) === false);
        check('Alt+Home (start of display line) does not send the browser to its home page',
            (await browserDefaultCancelled('Home', { alt: true })) === true);
        check('Shift+Arrow selection is left to the browser input handling',
            (await browserDefaultCancelled('ArrowLeft', { shift: true })) === false);

        // Tabs --------------------------------------------------------------------
        const pageTitle = () => session.evaluate('document.title');
        const undoAll = async () => {
            for (let step = 0; step < 20 && (await sci('SCI_CANUNDO')); step++) await input.press('z', { ctrl: true });
        };
        await reset();
        await input.type('first');
        check('typing marks the tab as changed', (await until(async () => (await tabs()).tabs[0].modified)) === true);
        check('the browser tab title names the document, with a star while it has changes',
            (await until(async () => (await pageTitle()) === '*new 1 - RustPad++')) === true, await pageTitle());

        await clickOn(`tool:${CMD.IDM_FILE_NEW}`);
        check('the New toolbar button opens "new 2" and shows it',
            same(await titles(), ['new 1', 'new 2']) && (await tabs()).current === 1 && (await text()) === '',
            JSON.stringify(await tabs()));
        await input.type('second');
        check('typing goes into the new document straight away', (await text()) === 'second', JSON.stringify(await text()));
        await checkStatusBar('follows the document that is shown', 'length: 6    lines: 1', 'Ln: 1    Col: 7    Pos: 7');

        await clickOn('tab:0');
        check('clicking a tab shows that document with its text and caret',
            (await tabs()).current === 0 && (await text()) === 'first' && (await caret()) === 5,
            `${JSON.stringify(await text())} caret ${await caret()}`);
        await input.type('!');
        check('typing works right after clicking a tab', (await text()) === 'first!', JSON.stringify(await text()));
        await clickOn('tab:1');
        await undoAll();
        const secondAfterUndo = await text();
        await clickOn('tab:0');
        check('each document has its own undo history', secondAfterUndo === '' && (await text()) === 'first!',
            `${JSON.stringify(secondAfterUndo)} / ${JSON.stringify(await text())}`);
        check('undoing every change marks the tab as unchanged again',
            same((await tabs()).tabs.map((tab) => tab.modified), [true, false]), JSON.stringify(await tabs()));

        // Menu bar ----------------------------------------------------------------
        await clickOn('menu:File');
        const fileItems = await popupItems();
        check('the File menu opens with Notepad++\'s entries',
            fileItems[0] === '&New\tCtrl+Alt+N' && fileItems.includes('&Save\tCtrl+S') && fileItems.includes('Clos&e All\tCtrl+Alt+Shift+W'),
            JSON.stringify(fileItems.slice(0, 6)));
        await screenshot('08-file-menu');
        await clickOn(`item:${CMD.IDM_FILE_NEW}`);
        check('File > New opens "new 3"', same(await titles(), ['new 1', 'new 2', 'new 3']) && (await tabs()).current === 2,
            JSON.stringify(await tabs()));
        await input.type('third');
        check('typing works right after using the menu', (await text()) === 'third', JSON.stringify(await text()));
        check('commands that are not built yet are greyed out',
            (await command('IDM_FILE_PRINT')).enabled === false && (await command('IDM_SEARCH_FIND')).enabled === false
            && (await trigger('IDM_FILE_PRINT')) === false);

        const newKeyCancelled = await browserDefaultCancelled('n', { ctrl: true, alt: true });
        check('Ctrl+Alt+N opens a new document and is kept from the browser',
            same(await titles(), ['new 1', 'new 2', 'new 3', 'new 4']) && newKeyCancelled === true,
            `${await titles()} cancelled ${newKeyCancelled}`);
        await input.press('PageUp', { ctrl: true, alt: true });
        const afterPrevious = (await tabs()).current;
        await input.press('PageDown', { ctrl: true, alt: true });
        check('Ctrl+Alt+Page up and Page down switch tabs', afterPrevious === 2 && (await tabs()).current === 3,
            `${afterPrevious} then ${(await tabs()).current}`);

        await clickOn('menu:Window');
        const windowItems = await popupItems();
        check('the Window menu lists the open documents',
            same(windowItems.slice(-4), ['&1: new 1', '&2: new 2', '&3: new 3', '&4: new 4']), JSON.stringify(windowItems));
        await input.press('Escape');
        check('Escape closes the menu', (await until(async () => (await rect('popup')) === null)) === true);

        // Buttons at the right end of the menu bar ----------------------------------
        await clickOn('button:new');
        check('the + button opens a new document', (await titles()).length === 5 && (await tabs()).current === 4);
        await clickOn('button:list');
        const listed = await popupItems();
        const listArea = await rect('popup');
        check('the list button shows the open documents', same(listed, ['new 1', 'new 2', 'new 3', 'new 4', 'new 5']), JSON.stringify(listed));
        // Entries have equal height, so the second one is a quarter-plus down a five-entry list.
        await input.click(listArea[0] + listArea[2] / 2, listArea[1] + listArea[3] * 0.3);
        await sleep(200);
        check('choosing a document from the list shows it', (await tabs()).current === 1, String((await tabs()).current));
        await clickOn('button:close');
        check('the close button at the end of the menu bar closes the current document',
            same(await titles(), ['new 1', 'new 3', 'new 4', 'new 5']), String(await titles()));

        // Closing --------------------------------------------------------------------
        await clickOn('tab:1'); // "new 3", which has text
        await clickOn('tabclose:1');
        check('closing a changed document asks whether to save it',
            (await until(async () => (await rect('dialogbutton:No')) !== null)) === true && (await titles()).length === 4);
        await screenshot('09-close-question');
        await clickOn('dialogbutton:Cancel');
        check('Cancel keeps the document', (await titles()).length === 4 && (await text()) === 'third', String(await titles()));
        await clickOn('tabclose:1');
        await until(async () => (await rect('dialogbutton:No')) !== null);
        await clickOn('dialogbutton:No');
        check('No closes it without saving', (await until(async () => (await titles()).length === 3)) === true
            && same(await titles(), ['new 1', 'new 4', 'new 5']), String(await titles()));
        await input.type('after dialog');
        check('typing works right after the question', (await text()) === 'after dialog', JSON.stringify(await text()));
        await undoAll();
        await clickOn(`tabclose:${(await tabs()).current}`);
        check('an unchanged document closes without a question',
            same(await titles(), ['new 1', 'new 5']) && (await rect('dialogbutton:No')) === null, String(await titles()));
        await trigger('IDM_FILE_NEW');
        check('a new document takes the lowest free number', same(await titles(), ['new 1', 'new 5', 'new 2']), String(await titles()));

        await trigger('IDM_FILE_NEW');
        await clickOn('tab:1');
        check('Close All to the Right closes the tabs after the current one',
            (await trigger('IDM_FILE_CLOSEALL_TORIGHT')) === true && same(await titles(), ['new 1', 'new 5']), String(await titles()));
        await trigger('IDM_FILE_CLOSEALL_TOLEFT');
        await until(async () => (await rect('dialogbutton:No')) !== null);
        await clickOn('dialogbutton:No');
        check('Close All to the Left closes the tabs before it, asking about the changed one',
            (await until(async () => (await titles()).length === 1)) === true && same(await titles(), ['new 5']), String(await titles()));
        await trigger('IDM_FILE_CLOSE');
        const afterLastClose = await tabs();
        check('closing the last document leaves a fresh "new 1"',
            same(afterLastClose.tabs, [{ file: false, modified: false, title: 'new 1' }]) && (await text()) === '', JSON.stringify(afterLastClose));

        // Edit and View commands through the toolbar and menus -------------------------
        const enabled = async (...names) => Promise.all(names.map(async (name) => (await command(name)).enabled));
        check('Undo, Redo, Cut and Copy are greyed out in a fresh document',
            same(await enabled('IDM_EDIT_UNDO', 'IDM_EDIT_REDO', 'IDM_EDIT_CUT', 'IDM_EDIT_COPY'), [false, false, false, false]));
        await input.type('alpha beta');
        await input.press('Home', { ctrl: true });
        for (let step = 0; step < 5; step++) await input.press('ArrowRight', { shift: true });
        check('Undo, Cut and Copy become available with text and a selection',
            (await until(async () => same(await enabled('IDM_EDIT_UNDO', 'IDM_EDIT_CUT', 'IDM_EDIT_COPY'), [true, true, true]))) === true);
        if (clipboardTests) {
            const clipboardText = () => session.evaluate('navigator.clipboard.readText()');
            await clickOn(`tool:${CMD.IDM_EDIT_COPY}`);
            check('the Copy toolbar button copies the selection',
                (await until(async () => (await clipboardText()) === 'alpha')) === true, JSON.stringify(await clipboardText()));
            await input.press('End', { ctrl: true });
            await session.evaluate("navigator.clipboard.writeText(' gamma')");
            await clickOn(`tool:${CMD.IDM_EDIT_PASTE}`);
            check('the Paste toolbar button pastes text copied outside the app',
                (await until(async () => (await text()) === 'alpha beta gamma')) === true, JSON.stringify(await text()));
            await input.type('!');
            check('typing works right after pasting from the toolbar', (await text()) === 'alpha beta gamma!', JSON.stringify(await text()));
        }
        await trigger('IDM_EDIT_SELECTALL');
        await trigger('IDM_EDIT_DELETE');
        check('Edit > Select All and Delete empty the document', (await text()) === '');
        await clickOn(`tool:${CMD.IDM_EDIT_UNDO}`);
        check('the Undo toolbar button brings the text back', (await text()).startsWith('alpha beta'), JSON.stringify(await text()));
        await clickOn(`tool:${CMD.IDM_EDIT_REDO}`);
        check('the Redo toolbar button removes it again', (await text()) === '', JSON.stringify(await text()));

        await clickOn(`tool:${CMD.IDM_VIEW_WRAP}`);
        const wrapOn = (await sci('SCI_GETWRAPMODE')) !== 0 && (await command('IDM_VIEW_WRAP')).checked;
        await clickOn(`tool:${CMD.IDM_VIEW_WRAP}`);
        check('the Word wrap toolbar button switches wrapping on and off',
            wrapOn && (await sci('SCI_GETWRAPMODE')) === 0 && !(await command('IDM_VIEW_WRAP')).checked);
        await trigger('IDM_VIEW_ALL_CHARACTERS');
        const allCharsOn = (await sci('SCI_GETVIEWWS')) !== 0 && (await sci('SCI_GETVIEWEOL')) !== 0;
        await trigger('IDM_VIEW_ALL_CHARACTERS');
        check('Show All Characters switches on and off', allCharsOn && (await sci('SCI_GETVIEWWS')) === 0 && (await sci('SCI_GETVIEWEOL')) === 0);
        await trigger('IDM_VIEW_INDENT_GUIDE');
        const guidesOn = (await sci('SCI_GETINDENTATIONGUIDES')) !== 0;
        await trigger('IDM_VIEW_INDENT_GUIDE');
        check('Show Indent Guide switches on and off', guidesOn && (await sci('SCI_GETINDENTATIONGUIDES')) === 0);
        await clickOn(`tool:${CMD.IDM_VIEW_ZOOMIN}`);
        const zoomedIn = await sci('SCI_GETZOOM');
        await trigger('IDM_VIEW_ZOOMRESTORE');
        check('Zoom In and Restore Default Zoom change the text size', zoomedIn === 1 && (await sci('SCI_GETZOOM')) === 0, String(zoomedIn));

        await clickOn('menu:?');
        // Where Notepad++ has "Debug Info...", the menu shows the version of the build.
        const helpItems = await popupItems();
        const versionLine = await command('IDM_DEBUGINFO');
        check('the ? menu shows the version, as a line that cannot be chosen',
            /^Version \d+\.\d+\.\d+$/.test(versionLine.text) && helpItems.includes(versionLine.text) && versionLine.enabled === false,
            `${JSON.stringify(helpItems)} ${JSON.stringify(versionLine)}`);
        await screenshot('10-help-menu');
        await clickOn(`item:${CMD.IDM_ABOUT}`);
        check('? > About opens a dialog', (await until(async () => (await rect('dialogbutton:OK')) !== null)) === true);
        const aboutText = await dialogText();
        check('which names the app and gives the same version as the menu',
            typeof aboutText === 'string' && aboutText.startsWith(`RustPad++\n${versionLine.text}\n`), JSON.stringify(aboutText));
        await screenshot('10-about');
        await clickOn('dialogbutton:OK');
        await until(async () => (await rect('dialogbutton:OK')) === null);
        await undoAll();
        await reset();
        await input.type('ok');
        check('typing works right after closing the About dialog', (await text()) === 'ok', JSON.stringify(await text()));

        // Edit > Convert Case to, Line Operations, Indent, Insert, Copy to Clipboard ------------
        // Text in these checks is written with "\n" and compared with the document's line ending.
        const withEol = (content) => content.split('\n').join(eol);
        const setText = async (content) => {
            await undoAll();
            await reset();
            await input.type(content);
        };
        const becomes = async (expected) => {
            const matched = await until(async () => (await text()) === withEol(expected));
            return [matched === true, JSON.stringify(await text())];
        };

        await setText('hello WORLD');
        check('the case commands are greyed out without a selection', (await enabled('IDM_EDIT_UPPERCASE', 'IDM_EDIT_RANDOMCASE')).every((on) => !on));
        await input.press('a', { ctrl: true });
        check('and offered with one', (await until(async () => (await command('IDM_EDIT_UPPERCASE')).enabled)) === true);
        const upperKeyCancelled = await browserDefaultCancelled('u', { ctrl: true, shift: true });
        check('Ctrl+Shift+U makes the selection upper case and keeps it selected',
            (await text()) === 'HELLO WORLD' && same(await selection(), [0, 11]) && upperKeyCancelled === true,
            `${JSON.stringify(await text())} ${await selection()} cancelled ${upperKeyCancelled}`);
        const lowerKeyCancelled = await browserDefaultCancelled('u', { ctrl: true });
        check('Ctrl+U makes it lower case, and does not open the browser\'s page source',
            (await text()) === 'hello world' && lowerKeyCancelled === true, `${JSON.stringify(await text())} cancelled ${lowerKeyCancelled}`);
        await trigger('IDM_EDIT_PROPERCASE_FORCE');
        const properCase = await text();
        await trigger('IDM_EDIT_INVERTCASE');
        const invertedCase = await text();
        await trigger('IDM_EDIT_SENTENCECASE_FORCE');
        const sentenceCase = await text();
        await trigger('IDM_EDIT_RANDOMCASE');
        check('Proper Case, iNVERT cASE, Sentence case and ranDOm CasE',
            same([properCase, invertedCase, sentenceCase], ['Hello World', 'hELLO wORLD', 'Hello world']) && (await text()).toLowerCase() === 'hello world',
            JSON.stringify([properCase, invertedCase, sentenceCase, await text()]));
        await setText('blåbær og rømme');
        await input.press('a', { ctrl: true });
        await trigger('IDM_EDIT_UPPERCASE');
        const upperNorwegian = await text();
        await input.press('z', { ctrl: true });
        check('letters outside ASCII are converted too, and one Undo takes a conversion back',
            upperNorwegian === 'BLÅBÆR OG RØMME' && (await text()) === 'blåbær og rømme', `${upperNorwegian} / ${await text()}`);

        // Line operations work on the whole document when nothing is selected.
        await setText('pear\napple\nBanana\napple');
        await trigger('IDM_EDIT_SORTLINES_LEXICOGRAPHIC_ASCENDING');
        check('Sort Lines Lexicographically Ascending', ...await becomes('Banana\napple\napple\npear'));
        await trigger('IDM_EDIT_REMOVE_ANY_DUP_LINES');
        check('Remove Duplicate Lines', ...await becomes('Banana\napple\npear'));
        await trigger('IDM_EDIT_SORTLINES_LEXICO_CASE_INSENS_ASCENDING');
        check('Sort Lines Lex. Ascending Ignoring Case', ...await becomes('apple\nBanana\npear'));
        await trigger('IDM_EDIT_SORTLINES_LEXICOGRAPHIC_DESCENDING');
        check('Sort Lines Lexicographically Descending', ...await becomes('pear\napple\nBanana'));
        await trigger('IDM_EDIT_SORTLINES_REVERSE_ORDER');
        check('Reverse Line Order', ...await becomes('Banana\napple\npear'));
        await trigger('IDM_EDIT_SORTLINES_LENGTH_DESCENDING');
        check('Sort Lines By Length Descending', ...await becomes('Banana\napple\npear'));
        // That sort changed nothing, so the step before it is the one Undo takes back.
        await input.press('z', { ctrl: true });
        check('a line operation is one step for Undo, and one that changes nothing is none', ...await becomes('pear\napple\nBanana'));

        await setText('10\n9\n-3\n100');
        await trigger('IDM_EDIT_SORTLINES_INTEGER_ASCENDING');
        check('Sort Lines As Integers Ascending', ...await becomes('-3\n9\n10\n100'));
        await setText('1,5\n0,25\n-2');
        await trigger('IDM_EDIT_SORTLINES_DECIMALCOMMA_DESCENDING');
        check('Sort Lines As Decimals (Comma) Descending', ...await becomes('1,5\n0,25\n-2'));
        await trigger('IDM_EDIT_SORTLINES_DECIMALCOMMA_ASCENDING');
        check('Sort Lines As Decimals (Comma) Ascending', ...await becomes('-2\n0,25\n1,5'));
        await setText('2\n-x\n1');
        await trigger('IDM_EDIT_SORTLINES_DECIMALDOT_ASCENDING');
        const sortingError = await until(async () => (await rect('dialogbutton:OK')) !== null);
        await screenshot('18-sorting-error');
        await clickOn('dialogbutton:OK');
        await until(async () => (await rect('dialogbutton:OK')) === null);
        check('a line that is no number stops a numeric sort with a message, and nothing is changed',
            Boolean(sortingError) && (await text()) === withEol('2\n-x\n1'), JSON.stringify(await text()));
        const shuffleMe = Array.from({ length: 12 }, (unused, index) => String(index + 1)).join('\n');
        await setText(shuffleMe);
        await trigger('IDM_EDIT_SORTLINES_RANDOMLY');
        const shuffled = await text();
        await trigger('IDM_EDIT_SORTLINES_INTEGER_ASCENDING');
        check('Randomize Line Order shuffles the lines and loses none', shuffled !== withEol(shuffleMe) && (await text()) === withEol(shuffleMe), JSON.stringify(shuffled));

        // The order of the user's language, as the browser knows it.
        const localeLines = ['b', 'Å', 'a', 'item 10', 'item 9', 'B'];
        const localeSorted = await session.evaluate(`${JSON.stringify(localeLines)}.sort(new Intl.Collator(undefined, { numeric: true, sensitivity: 'accent' }).compare)`);
        await setText(localeLines.join('\n'));
        await trigger('IDM_EDIT_SORTLINES_LOCALE_ASCENDING');
        check('Sort Lines In Locale Order Ascending', ...await becomes(localeSorted.join('\n')));
        await trigger('IDM_EDIT_SORTLINES_LOCALE_DESCENDING');
        const localeDescending = (await text()).split(eol);
        check('Sort Lines In Locale Order Descending',
            same(localeDescending.filter((line) => line.toLowerCase() !== 'b'), localeSorted.filter((line) => line.toLowerCase() !== 'b').reverse())
            && localeDescending.length === localeLines.length, JSON.stringify(localeDescending));

        // With lines selected, only those are sorted, and they stay selected.
        await setText('c\nb\na\nz\ny');
        await input.press('Home', { ctrl: true });
        for (let step = 0; step < 3; step++) await input.press('ArrowDown', { shift: true });
        await trigger('IDM_EDIT_SORTLINES_LEXICOGRAPHIC_ASCENDING');
        check('with lines selected only those are sorted, and they stay selected',
            (await text()) === withEol('a\nb\nc\nz\ny') && same(await selection(), [0, withEol('a\nb\nc').length]),
            `${JSON.stringify(await text())} ${await selection()}`);

        await setText('a\na\nb\na\na');
        await trigger('IDM_EDIT_REMOVE_CONSECUTIVE_DUP_LINES');
        check('Remove Consecutive Duplicate Lines', ...await becomes('a\nb\na'));
        await setText('a\n\nb\n  \nc\n');
        await trigger('IDM_EDIT_REMOVEEMPTYLINES');
        check('Remove Empty Lines', ...await becomes('a\nb\n  \nc'));
        await trigger('IDM_EDIT_REMOVEEMPTYLINESWITHBLANK');
        check('Remove Empty Lines (Containing Blank characters)', ...await becomes('a\nb\nc'));

        await setText('one\ntwo');
        await input.press('Home', { ctrl: true });
        await trigger('IDM_EDIT_DUP_LINE');
        check('Duplicate Current Line', ...await becomes('one\none\ntwo'));
        await input.press('Home', { ctrl: true });
        const moveDownCancelled = await browserDefaultCancelled('ArrowDown', { ctrl: true, shift: true });
        await input.press('ArrowDown', { ctrl: true, shift: true });
        check('Ctrl+Shift+Down moves the current line down', (await text()) === withEol('one\ntwo\none') && moveDownCancelled === true, JSON.stringify(await text()));
        await trigger('IDM_EDIT_LINE_UP');
        check('Move Up Current Line', ...await becomes('one\none\ntwo'));

        await setText('one\ntwo');
        await input.press('Enter', { ctrl: true, alt: true });
        await input.type('above');
        check('Ctrl+Alt+Enter opens an empty line above the caret\'s line, with the caret on it', ...await becomes('one\nabove\ntwo'));
        await input.press('Home', { ctrl: true });
        await trigger('IDM_EDIT_BLANKLINEBELOWCURRENT');
        await input.type('below');
        check('Insert Blank Line Below Current', ...await becomes('one\nbelow\nabove\ntwo'));

        await input.press('a', { ctrl: true });
        const joinKeyCancelled = await browserDefaultCancelled('j', { ctrl: true });
        check('Ctrl+J joins the selected lines, and does not open the browser\'s downloads',
            (await text()) === 'one below above two' && joinKeyCancelled === true, `${JSON.stringify(await text())} cancelled ${joinKeyCancelled}`);
        const longLine = 'word '.repeat(70).trim();
        await setText(longLine);
        await input.press('a', { ctrl: true });
        await input.press('i', { ctrl: true });
        const splitText = await text();
        check('Ctrl+I splits a line that is wider than the window at word boundaries',
            (await sci('SCI_GETLINECOUNT')) > 1 && splitText.split(eol).join('') === longLine, `${await sci('SCI_GETLINECOUNT')} lines`);

        await setText('abc');
        await trigger('IDM_EDIT_INS_TAB');
        const indented = [await text(), await caret()];
        await trigger('IDM_EDIT_RMV_TAB');
        check('Increase and Decrease Line Indent change the line\'s indent and take the caret along',
            same(indented, ['\tabc', 4]) && (await text()) === 'abc' && (await caret()) === 3, `${JSON.stringify(indented)} then ${JSON.stringify(await text())} ${await caret()}`);
        await setText('a\nb');
        await input.press('a', { ctrl: true });
        await trigger('IDM_EDIT_INS_TAB');
        check('with several lines selected each of them is indented', ...await becomes('\ta\n\tb'));

        // The date and time come from the browser, in the user's own format.
        const localDateTimes = (longDate) => session.evaluate(`(() => {
            const text = (at) => (at.toLocaleTimeString(undefined, { hour: 'numeric', minute: '2-digit' }) + ' '
                + (${longDate} ? at.toLocaleDateString(undefined, { dateStyle: 'full' }) : at.toLocaleDateString())).replace(/[\\u00A0\\u202F]/g, ' ');
            return [text(new Date(Date.now() - 60000)), text(new Date()), text(new Date(Date.now() + 60000))];
        })()`);
        await setText('');
        await trigger('IDM_EDIT_INSERT_DATETIME_SHORT');
        const shortDateTime = await text();
        check('Insert > Date Time (short) types the time and the date as this system writes them',
            (await localDateTimes(false)).includes(shortDateTime) && /\d/.test(shortDateTime), JSON.stringify(shortDateTime));
        await setText('');
        await trigger('IDM_EDIT_INSERT_DATETIME_LONG');
        const longDateTime = await text();
        check('Insert > Date Time (long) writes the date in words',
            (await localDateTimes(true)).includes(longDateTime) && longDateTime.length > shortDateTime.length, JSON.stringify(longDateTime));
        await setText('at ');
        await trigger('IDM_EDIT_INSERT_DATETIME_CUSTOMIZED');
        const customDateTime = (await text()).slice(3);
        const customMoment = new Date(customDateTime.replace(' ', 'T'));
        check('Insert > Date Time (customized) types the date and time as yyyy-MM-dd HH:mm:ss at the caret',
            /^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}$/.test(customDateTime) && Math.abs(Date.now() - customMoment.getTime()) < 120000,
            JSON.stringify(await text()));

        if (clipboardTests) {
            const clipboardText = () => session.evaluate('navigator.clipboard.readText()');
            const copyThroughMenu = async (name) => {
                await session.evaluate("navigator.clipboard.writeText('')");
                await clickOn('menu:Edit');
                await clickOn('submenu:Copy to Clipboard');
                await clickOn(`item:${CMD[name]}`);
                return until(async () => (await clipboardText()) || null);
            };
            await trigger('IDM_FILE_NEW');
            const copiedName = await copyThroughMenu('IDM_EDIT_FILENAMETOCLIP');
            const copiedNames = await copyThroughMenu('IDM_EDIT_COPY_ALL_NAMES');
            check('Copy to Clipboard copies the current tab\'s name, and the names of all tabs one to a line',
                copiedName === 'new 2' && copiedNames === 'new 1\r\nnew 2\r\n', JSON.stringify([copiedName, copiedNames]));
            check('Copy Current Dir. Path stays greyed out: a browser does not tell where a file is',
                (await command('IDM_EDIT_CURRENTDIRTOCLIP')).enabled === false);
            await trigger('IDM_FILE_CLOSE');
            await until(async () => (await titles()).length === 1);
        }
        await setText('ok');

        // Edit > Comment/Uncomment, EOL Conversion, Blank Operations -----------------------------
        // Like setText, with the Tab key for tabs.
        const setTextWithTabs = async (content) => {
            await undoAll();
            await reset();
            for (const [index, part] of content.split('\t').entries()) {
                if (index > 0) await input.press('Tab');
                await input.type(part);
            }
        };
        const selectFromStart = async (from, to) => {
            await input.press('Home', { ctrl: true });
            for (let step = 0; step < from; step++) await input.press('ArrowRight');
            for (let step = from; step < to; step++) await input.press('ArrowRight', { shift: true });
        };

        await setText('abc');
        await trigger('IDM_EDIT_BLOCK_COMMENT');
        check('in normal text, which has no comments, the comment commands do nothing', (await text()) === 'abc', JSON.stringify(await text()));

        await trigger('IDM_LANG_SQL');
        const sqlLines = 'select 1\n  from t\n\nwhere x';
        await setText(sqlLines);
        await input.press('a', { ctrl: true });
        const toggleKeyCancelled = await browserDefaultCancelled('q', { ctrl: true });
        const commentedSql = '-- select 1\n  -- from t\n\n-- where x';
        check('Ctrl+Q comments the selected lines after their indent, leaves empty lines alone and keeps the text selected',
            (await text()) === withEol(commentedSql) && same(await selection(), [3, withEol(commentedSql).length]) && toggleKeyCancelled === true,
            `${JSON.stringify(await text())} ${await selection()} cancelled ${toggleKeyCancelled}`);
        await input.press('q', { ctrl: true });
        check('Ctrl+Q again takes the comments away', (await text()) === withEol(sqlLines) && same(await selection(), [0, withEol(sqlLines).length]),
            `${JSON.stringify(await text())} ${await selection()}`);
        await input.press('Home', { ctrl: true });
        await input.press('ArrowDown');
        const commentKeyCancelled = await browserDefaultCancelled('k', { ctrl: true });
        check('Ctrl+K comments the caret\'s line', (await text()) === withEol('select 1\n  -- from t\n\nwhere x') && commentKeyCancelled === true,
            `${JSON.stringify(await text())} cancelled ${commentKeyCancelled}`);
        await input.press('k', { ctrl: true, shift: true });
        check('Ctrl+Shift+K uncomments it', ...await becomes(sqlLines));

        await setText('select a from t');
        await selectFromStart(7, 8);
        await input.press('q', { ctrl: true, shift: true });
        check('Ctrl+Shift+Q puts a block comment around the selection',
            (await text()) === 'select /* a */ from t' && same(await selection(), [10, 11]), `${JSON.stringify(await text())} ${await selection()}`);
        await trigger('IDM_EDIT_STREAM_UNCOMMENT');
        check('Block Uncomment removes the comment the selection lies in',
            (await text()) === 'select a from t' && same(await selection(), [7, 8]), `${JSON.stringify(await text())} ${await selection()}`);
        await setText('a /* b */ c /* d */ e');
        await input.press('a', { ctrl: true });
        await trigger('IDM_EDIT_STREAM_UNCOMMENT');
        check('and every block comment inside a selection', ...await becomes('a b c d e'));

        await trigger('IDM_LANG_HTML');
        await setText('<p>x</p>');
        await trigger('IDM_EDIT_BLOCK_COMMENT');
        const commentedHtml = await text();
        await trigger('IDM_EDIT_BLOCK_COMMENT');
        check('a language without line comments (HTML) gets its start and end symbols around each line',
            commentedHtml === '<!-- <p>x</p> -->' && (await text()) === '<p>x</p>', `${JSON.stringify(commentedHtml)} then ${JSON.stringify(await text())}`);
        await trigger('IDM_LANG_PYTHON');
        await setText('x = 1');
        await trigger('IDM_EDIT_STREAM_COMMENT');
        check('a language without block comments (Python) gets a line comment from Block Comment', ...await becomes('# x = 1'));
        await trigger('IDM_LANG_TEXT');

        // EOL Conversion changes every line ending, and what Enter types from then on.
        const ownEolCommand = { '\r\n': 'IDM_FORMAT_TODOS', '\n': 'IDM_FORMAT_TOUNIX', '\r': 'IDM_FORMAT_TOMAC' }[eol];
        await setText('a\nb\nc');
        check('EOL Conversion offers the line endings the document does not have',
            same(await enabled('IDM_FORMAT_TODOS', 'IDM_FORMAT_TOUNIX', 'IDM_FORMAT_TOMAC'), [eol !== '\r\n', eol !== '\n', eol !== '\r']));
        await trigger(eol === '\n' ? 'IDM_FORMAT_TODOS' : 'IDM_FORMAT_TOUNIX');
        const otherEol = eol === '\n' ? '\r\n' : '\n';
        const otherEolName = eol === '\n' ? 'Windows (CR LF)' : 'Unix (LF)';
        await input.press('Enter');
        check('converting changes every line ending, the status bar, and what Enter types',
            (await text()) === `a${otherEol}b${otherEol}c${otherEol}` && (await until(async () => (await statusBar())[3] === otherEolName)) === true,
            `${JSON.stringify(await text())} ${JSON.stringify(await statusBar())}`);
        await trigger('IDM_FORMAT_TOMAC');
        check('Macintosh (CR)', (await text()) === 'a\rb\rc\r' && (await until(async () => (await statusBar())[3] === 'Macintosh (CR)')) === true
            && !(await command('IDM_FORMAT_TOMAC')).enabled, JSON.stringify(await text()));
        await setText('one line');
        await trigger(eol === '\n' ? 'IDM_FORMAT_TODOS' : 'IDM_FORMAT_TOUNIX');
        check('a document of one line has nothing to convert, and still takes the new line ending',
            (await text()) === 'one line' && (await until(async () => (await statusBar())[3] === otherEolName)) === true, JSON.stringify(await statusBar()));
        await trigger(ownEolCommand);
        check('and converting back restores the line ending it had', (await until(async () => (await statusBar())[3] === eolName)) === true, JSON.stringify(await statusBar()));

        // Blank Operations
        await setTextWithTabs('  a b  \n\tc\t\n d');
        await trigger('IDM_EDIT_TRIMTRAILING');
        check('Trim Trailing Space, with the caret staying where it was',
            (await text()) === withEol('  a b\n\tc\n d') && (await caret()) === withEol('  a b\n\tc\n d').length, `${JSON.stringify(await text())} caret ${await caret()}`);
        await trigger('IDM_EDIT_TRIMLINEHEAD');
        check('Trim Leading Space', ...await becomes('a b\nc\nd'));
        await setText(' a \n b \n c ');
        await input.press('Home', { ctrl: true });
        await input.press('ArrowDown', { shift: true });
        await input.press('ArrowDown', { shift: true });
        await trigger('IDM_EDIT_TRIM_BOTH');
        check('Trim Leading and Trailing Space works on the selected lines only, and they stay selected',
            (await text()) === withEol('a\nb\n c ') && same(await selection(), [0, withEol('a\nb\n').length]), `${JSON.stringify(await text())} ${await selection()}`);
        await setText('a\nb\nc');
        await trigger('IDM_EDIT_EOL2WS');
        check('EOL to Space', ...await becomes('a b c'));
        await setText('  a  \n  b  ');
        await trigger('IDM_EDIT_TRIMALL');
        check('Trim both and EOL to Space', ...await becomes('a b'));
        await input.press('z', { ctrl: true });
        check('which is one step for Undo', ...await becomes('  a  \n  b  '));

        await setTextWithTabs('\tx\n\t\ty');
        await trigger('IDM_EDIT_TAB2SW');
        check('TAB to Space', ...await becomes('    x\n        y'));
        await trigger('IDM_EDIT_SW2TAB_ALL');
        check('Space to TAB (All) turns them back', ...await becomes('\tx\n\t\ty'));
        await setText('    a    b');
        await trigger('IDM_EDIT_SW2TAB_LEADING');
        const leadingTabs = await text();
        await trigger('IDM_EDIT_SW2TAB_ALL');
        check('Space to TAB (Leading) converts the indent only, (All) every run that reaches a tab stop',
            leadingTabs === '\ta    b' && (await text()) === '\ta\t b', `${JSON.stringify(leadingTabs)} then ${JSON.stringify(await text())}`);
        await setText('ok');

        // Many tabs ------------------------------------------------------------------
        for (let extra = 0; extra < 30; extra++) await session.evaluate(`editorTest.trigger(${CMD.IDM_FILE_NEW})`);
        await sleep(400);
        const manyTabs = await tabs();
        const currentTabArea = await rect(`tab:${manyTabs.current}`);
        check('31 documents can be open, and the current tab is scrolled into view',
            manyTabs.tabs.length === 31 && manyTabs.current === 30 && currentTabArea[0] >= 0 && currentTabArea[0] + currentTabArea[2] <= 1000,
            `${manyTabs.tabs.length} tabs, current ${manyTabs.current}, at ${currentTabArea}`);
        await screenshot('11-many-tabs');
        await trigger('IDM_FILE_CLOSEALL');
        if (await until(async () => (await rect('dialogbutton:No')) !== null)) await clickOn('dialogbutton:No');
        check('Close All leaves one fresh document',
            (await until(async () => (await titles()).length === 1)) === true && same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]),
            JSON.stringify(await tabs()));

        // Per-document view, AltGr, Escape, Paste from the toolbar ------------------------
        // A line wider than the window scrolls the view sideways; each document
        // keeps its own horizontal position.
        await input.type('wide '.repeat(70));
        const scrolledRight = await until(() => sci('SCI_GETXOFFSET'));
        await trigger('IDM_FILE_NEW');
        const offsetInNewDocument = await sci('SCI_GETXOFFSET');
        await clickOn('tab:0');
        await sleep(300);
        check('switching tabs keeps each document\'s horizontal scroll position',
            scrolledRight > 0 && offsetInNewDocument === 0 && (await sci('SCI_GETXOFFSET')) === scrolledRight,
            `${scrolledRight} -> ${offsetInNewDocument} -> ${await sci('SCI_GETXOFFSET')}`);
        // The scroll bar has to be at that position too: scrolling a little to the
        // left moves a little, where a scroll bar left behind at zero would not move.
        await input.wheel(400, 300, 0, -120);
        const afterWheelLeft = await sci('SCI_GETXOFFSET');
        check('and the horizontal scroll bar carries on from that position',
            afterWheelLeft > 0 && afterWheelLeft < scrolledRight, `${scrolledRight} -> ${afterWheelLeft}`);
        await clickOn('tab:1');
        check('and the other document is back at its left edge', (await sci('SCI_GETXOFFSET')) === 0, String(await sci('SCI_GETXOFFSET')));

        // The close button lines up with the title: centred in the part of the tab
        // below its top edge and orange bar (6 pixels), on whichever tab is current.
        const closeButtonCentred = async () => {
            const current = (await tabs()).current;
            const [, tabTop, , tabHeight] = await rect(`tab:${current}`);
            const [, buttonTop, , buttonHeight] = await rect(`tabclose:${current}`);
            const above = buttonTop - (tabTop + 6);
            const below = tabTop + tabHeight - (buttonTop + buttonHeight);
            return above >= 0 && Math.abs(above - below) <= 1 ? true : `${above} above, ${below} below`;
        };
        const centredOnSecond = await closeButtonCentred();
        await clickOn('tab:0');
        const centredOnFirst = await closeButtonCentred();
        await clickOn('tab:1');
        check('the tab close button is level with the tab title, also after switching tabs',
            centredOnSecond === true && centredOnFirst === true, `${centredOnSecond} / ${centredOnFirst}`);

        // The list of open documents hangs under its button without leaving the window.
        await clickOn('button:list');
        const listPopup = await rect('popup');
        const listButton = await rect('button:list');
        check('the document list opens inside the window, its right edge under the button',
            Boolean(listPopup) && listPopup[0] >= 0 && listPopup[0] + listPopup[2] === listButton[0] + listButton[2],
            `${listPopup} / ${listButton}`);
        await input.press('Escape');
        await until(async () => (await rect('popup')) === null);

        // On Windows AltGr arrives as Ctrl+Alt. Characters typed with it have to be
        // typed, and must not run the Ctrl+Alt shortcuts (New, Close).
        const altGr = async (key, code, keyCode) => {
            const base = {
                key, code, modifiers: MODIFIER.ctrl | MODIFIER.alt, windowsVirtualKeyCode: keyCode, nativeVirtualKeyCode: keyCode,
            };
            await session.send('Input.dispatchKeyEvent', { ...base, type: 'keyDown', text: key, unmodifiedText: key });
            await session.send('Input.dispatchKeyEvent', { ...base, type: 'keyUp' });
            await sleep(100);
        };
        await altGr('|', 'KeyW', 87);   // Czech and Hungarian layouts
        await altGr('}', 'KeyN', 78);   // Czech
        await altGr('ń', 'KeyN', 78);   // Polish
        check('characters typed with AltGr are typed and run no Ctrl+Alt shortcut',
            (await text()) === '|}ń' && same(await titles(), ['new 1', 'new 2']), `${JSON.stringify(await text())} ${await titles()}`);

        // Escape answers the save question with Cancel.
        await trigger('IDM_FILE_CLOSE');
        await until(async () => (await rect('dialogbutton:Cancel')) !== null);
        await sleep(200);
        await input.press('Escape');
        check('Escape in the save question keeps the document open and unsaved',
            (await until(async () => (await rect('dialogbutton:Cancel')) === null)) === true
            && same(await titles(), ['new 1', 'new 2']) && (await text()) === '|}ń' && (await tabs()).tabs[1].modified,
            `${JSON.stringify(await tabs())} ${JSON.stringify(await text())}`);

        if (clipboardTests) {
            // Paste from the toolbar asks the browser for the clipboard text, and the
            // answer can be a refusal, come late, or be asked for twice. The browser's
            // answer is held back here so each case can be played through.
            await session.evaluate(`globalThis.clipboardRequests = [];
                navigator.clipboard.readText = () => new Promise((resolve, reject) => clipboardRequests.push({ resolve, reject }));`);
            const pendingRequests = () => session.evaluate('clipboardRequests.length');
            const answerClipboard = (how) => session.evaluate(`clipboardRequests.shift().${how}`);

            await clickOn(`tool:${CMD.IDM_EDIT_PASTE}`);
            await until(pendingRequests);
            await answerClipboard("reject(new DOMException('not allowed', 'NotAllowedError'))");
            check('when the browser refuses the clipboard, Paste says so and pastes nothing',
                (await until(async () => (await rect('dialogbutton:OK')) !== null)) === true && (await text()) === '|}ń',
                JSON.stringify(await text()));
            await screenshot('14-paste-refused');
            await input.press('Enter');
            await until(async () => (await rect('dialogbutton:OK')) === null);
            await input.type('!');
            check('typing works right after that message', (await text()) === '|}ń!', JSON.stringify(await text()));

            await clickOn(`tool:${CMD.IDM_EDIT_PASTE}`);
            await clickOn(`tool:${CMD.IDM_EDIT_PASTE}`);
            const requestsForTwoClicks = await pendingRequests();
            await answerClipboard("resolve(' once')");
            await until(async () => (await text()) === '|}ń! once');
            await sleep(300);
            check('clicking Paste twice while the browser is still answering pastes once',
                requestsForTwoClicks === 1 && (await text()) === '|}ń! once', `${requestsForTwoClicks} requests, ${JSON.stringify(await text())}`);

            await clickOn(`tool:${CMD.IDM_EDIT_PASTE}`);
            await until(pendingRequests);
            await clickOn('tab:0');
            const wideText = await text();
            await answerClipboard("resolve('stray')");
            await sleep(300);
            const firstAfterLateAnswer = await text();
            await clickOn('tab:1');
            check('a clipboard answer that arrives after switching tabs is pasted nowhere',
                firstAfterLateAnswer === wideText && (await text()) === '|}ń! once',
                `${firstAfterLateAnswer.length} characters / ${JSON.stringify(await text())}`);
            await clickOn(`tool:${CMD.IDM_EDIT_PASTE}`);
            await until(pendingRequests);
            await answerClipboard("resolve(' more')");
            check('and the next Paste works as usual',
                (await until(async () => (await text()) === '|}ń! once more')) === true, JSON.stringify(await text()));
            await session.evaluate('delete navigator.clipboard.readText; delete globalThis.clipboardRequests;');
        }

        await trigger('IDM_FILE_CLOSEALL');
        for (let question = 0; question < 2; question++) {
            if (await until(async () => (await rect('dialogbutton:No')) !== null)) await clickOn('dialogbutton:No');
        }
        check('closing both leaves one fresh document again',
            (await until(async () => same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]))) === true,
            JSON.stringify(await tabs()));

        // Macros -----------------------------------------------------------------------
        // Start Recording, Stop Recording, Playback, Run a Macro Multiple Times, Save Current Recorded Macro.
        // Run a Macro Multiple Times is offered from the start: there is a saved macro to run.
        const macroStates = () => enabled('IDM_MACRO_STARTRECORDINGMACRO', 'IDM_MACRO_STOPRECORDINGMACRO',
            'IDM_MACRO_PLAYBACKRECORDEDMACRO', 'IDM_MACRO_RUNMULTIMACRODLG', 'IDM_MACRO_SAVECURRENTMACRO');
        const macroStatesAre = async (...expected) => {
            const matched = await until(async () => same(await macroStates(), expected));
            return [matched === true, String(await macroStates())];
        };
        check('before anything is recorded, there is nothing to play back or to save', ...await macroStatesAre(true, false, false, true, false));

        // A macro that puts "- " in front of a line and goes to the start of the next one.
        await setText('one\ntwo\nthree\nfour\nfive');
        await input.press('Home', { ctrl: true });
        await clickOn(`tool:${CMD.IDM_MACRO_STARTRECORDINGMACRO}`);
        check('while recording, Stop Recording is offered and nothing else', ...await macroStatesAre(false, true, false, false, false));
        await input.type('- ');
        await input.press('ArrowDown');
        await input.press('Home');
        await clickOn(`tool:${CMD.IDM_MACRO_STOPRECORDINGMACRO}`);
        check('after recording, Playback, Run a Macro Multiple Times and Save are offered', ...await macroStatesAre(true, false, true, true, true));
        check('recording leaves what was typed as it is', ...await becomes('- one\ntwo\nthree\nfour\nfive'));

        const playbackKeyCancelled = await browserDefaultCancelled('p', { ctrl: true, shift: true });
        check('Ctrl+Shift+P plays the macro back, and is kept from the browser\'s print dialog',
            (await text()) === withEol('- one\n- two\nthree\nfour\nfive') && playbackKeyCancelled === true,
            `${JSON.stringify(await text())} cancelled ${playbackKeyCancelled}`);
        await input.press('z', { ctrl: true });
        check('one Undo takes a whole playback back', ...await becomes('- one\ntwo\nthree\nfour\nfive'));

        await input.press('Home', { ctrl: true });
        await input.press('ArrowDown');
        await clickOn(`tool:${CMD.IDM_MACRO_RUNMULTIMACRODLG}`);
        const runDialog = await until(async () => (await rect('dialogbutton:Cancel')) !== null);
        await sleep(300);
        await screenshot('19-run-a-macro-multiple-times');
        // No click into the number field: it has the keyboard, and Enter is Run.
        await input.type('2');
        await input.press('Enter');
        check('Run a Macro Multiple Times: typing 2 and pressing Enter runs it twice',
            Boolean(runDialog) && (await until(async () => (await text()) === withEol('- one\n- two\n- three\nfour\nfive'))) === true
            && (await rect('dialogbutton:Cancel')) === null, JSON.stringify(await text()));
        await input.type('!');
        check('typing works right after running it', ...await becomes('- one\n- two\n- three\n!four\nfive'));
        await input.press('Backspace');

        await trigger('IDM_MACRO_RUNMULTIMACRODLG');
        await until(async () => (await rect('dialogbutton:Cancel')) !== null);
        await sleep(300);
        await clickOn('dialogbutton:Run until the end of file');
        await input.press('Enter');
        check('Run until the end of file goes through the remaining lines, each once, and stops',
            ...await becomes('- one\n- two\n- three\n- four\n- five'));
        await input.press('z', { ctrl: true });
        check('and all those runs are one step for Undo', ...await becomes('- one\n- two\n- three\nfour\nfive'));
        await trigger('IDM_MACRO_RUNMULTIMACRODLG');
        await until(async () => (await rect('dialogbutton:Cancel')) !== null);
        await sleep(200);
        await input.press('Escape');
        check('Escape closes the dialog without running anything',
            (await until(async () => (await rect('dialogbutton:Cancel')) === null)) === true
            && (await text()) === withEol('- one\n- two\n- three\nfour\nfive'), JSON.stringify(await text()));

        // Notepad++'s key for starting and stopping, and a menu command inside a macro.
        await setText('abcdef');
        await input.press('Home', { ctrl: true });
        const recordKeyCancelled = await browserDefaultCancelled('r', { ctrl: true, shift: true });
        const recordingByKey = await macroStatesAre(false, true, false, false, false);
        await input.press('ArrowRight', { shift: true });
        await until(async () => (await command('IDM_EDIT_DELETE')).enabled);
        await trigger('IDM_EDIT_DELETE');
        await input.press('r', { ctrl: true, shift: true });
        check('Ctrl+Shift+R starts and stops a recording, and does not reload the page',
            recordKeyCancelled === true && recordingByKey[0] && (await macroStatesAre(true, false, true, true, true))[0] && (await text()) === 'bcdef',
            `cancelled ${recordKeyCancelled}, ${recordingByKey[1]}, ${await macroStates()}, ${JSON.stringify(await text())}`);
        // Delete is greyed out until the macro's first step has selected something; it runs all the same.
        await trigger('IDM_MACRO_PLAYBACKRECORDEDMACRO');
        check('a menu command run while recording is replayed once, and not also as what it did in the editor',
            ...await becomes('cdef'));

        // Undo while recording takes back what was typed in the playback too.
        await setText('');
        await trigger('IDM_MACRO_STARTRECORDINGMACRO');
        await input.type('q');
        await input.press('z', { ctrl: true });
        await input.type('w');
        await trigger('IDM_MACRO_STOPRECORDINGMACRO');
        await trigger('IDM_MACRO_PLAYBACKRECORDEDMACRO');
        check('Undo by key while recording is part of the macro', ...await becomes('ww'));

        // Only what the user does is recorded: here the test changes the text behind the editor's back.
        await trigger('IDM_MACRO_STARTRECORDINGMACRO');
        await reset();
        await trigger('IDM_MACRO_STOPRECORDINGMACRO');
        check('a recording in which the user did nothing leaves no macro to play', ...await macroStatesAre(true, false, false, true, false));

        // A macro can open a document and carry on in it.
        await trigger('IDM_MACRO_STARTRECORDINGMACRO');
        await trigger('IDM_FILE_NEW');
        await input.type('n');
        await trigger('IDM_MACRO_STOPRECORDINGMACRO');
        await trigger('IDM_MACRO_PLAYBACKRECORDEDMACRO');
        check('File > New inside a macro opens a document on playback, and the typing goes into it',
            (await until(async () => (await titles()).length === 3)) === true && (await text()) === 'n' && (await tabs()).current === 2,
            `${await titles()} ${JSON.stringify(await text())}`);

        if (clipboardTests) {
            const clipboard = () => session.evaluate('navigator.clipboard.readText()');
            // Text pasted from outside the macro is kept in it...
            await setText('');
            await session.evaluate("navigator.clipboard.writeText('X')");
            await trigger('IDM_MACRO_STARTRECORDINGMACRO');
            await input.press('v', { ctrl: true }, ['paste']);
            await sleep(300);
            await trigger('IDM_MACRO_STOPRECORDINGMACRO');
            await session.evaluate("navigator.clipboard.writeText('Y')");
            await trigger('IDM_MACRO_PLAYBACKRECORDEDMACRO');
            await sleep(300);
            check('text pasted while recording is replayed as that text, without the page reading the clipboard again',
                (await text()) === 'XX' && (await clipboard()) === 'Y' && (await rect('dialogbutton:OK')) === null,
                `${JSON.stringify(await text())}, clipboard ${JSON.stringify(await clipboard())}`);

            // ...while a paste of what the macro itself copied pastes what that run copies.
            await setText('ab\ncd');
            await input.press('Home', { ctrl: true });
            await trigger('IDM_MACRO_STARTRECORDINGMACRO');
            await input.press('ArrowRight', { shift: true });
            await input.press('c', { ctrl: true }, ['copy']);
            await sleep(200);
            await input.press('End');
            await input.press('v', { ctrl: true }, ['paste']);
            await sleep(300);
            await trigger('IDM_MACRO_STOPRECORDINGMACRO');
            await input.press('ArrowDown');
            await input.press('Home');
            await trigger('IDM_MACRO_PLAYBACKRECORDEDMACRO');
            check('a macro that copies and pastes pastes what it copied in that run', ...await becomes('aba\ncdc'));
        }

        // Saved macros: a name, a shortcut, a place in the Macro menu.
        // The first Escape closes the menu and leaves the keyboard on the menu bar, as in
        // Windows; the second one gives it back to the document.
        const macroMenu = async () => {
            await clickOn('menu:Macro');
            const items = (await popupItems()).filter(Boolean);
            await input.press('Escape');
            await until(async () => (await rect('popup')) === null);
            await input.press('Escape');
            await sleep(100);
            return items;
        };
        const dialogOpen = () => until(async () => (await rect('dialogbutton:Cancel')) !== null);
        const dialogClosed = () => until(async () => (await rect('dialogbutton:Cancel')) === null);
        check('the Macro menu ends with the macro Notepad++ comes with and the entry for changing saved macros',
            same((await macroMenu()).slice(-2), ['Trim Trailing Space and Save\tAlt+Shift+S', 'Modify Shortcut/Delete Macro...']),
            JSON.stringify(await macroMenu()));

        await setText('');
        await trigger('IDM_MACRO_STARTRECORDINGMACRO');
        await input.type('x');
        await trigger('IDM_MACRO_STOPRECORDINGMACRO');
        await clickOn(`tool:${CMD.IDM_MACRO_SAVECURRENTMACRO}`);
        const saveDialog = await dialogOpen();
        await sleep(300);
        // All by keyboard: the name, Tab to the tick boxes and the list of keys, Enter for OK.
        await input.type('Add x');
        await input.press('Tab');
        await input.press(' ');     // CTRL
        await input.press('Tab');
        await input.press(' ');     // ALT
        await input.press('Tab');   // SHIFT stays off
        await input.press('Tab');
        await input.type('M');
        await sleep(200);
        await screenshot('20-save-macro');
        await input.press('Enter');
        const saveDialogClosed = await dialogClosed();
        await input.type('.');
        check('typing goes to the document again as soon as the macro is saved', ...await becomes('x.'));
        check('Save Current Recorded Macro asks for a name and a shortcut and lists the macro in the Macro menu',
            Boolean(saveDialog) && saveDialogClosed === true
            && same((await macroMenu()).slice(-3), ['Trim Trailing Space and Save\tAlt+Shift+S', 'Add x\tCtrl+Alt+M', 'Modify Shortcut/Delete Macro...']),
            JSON.stringify(await macroMenu()));
        check('the recorded macro can be saved once', ...await macroStatesAre(true, false, true, true, false));

        const savedKeyCancelled = await browserDefaultCancelled('m', { ctrl: true, alt: true });
        check('the macro\'s shortcut runs it and is kept from the browser',
            (await text()) === 'x.x' && savedKeyCancelled === true, `${JSON.stringify(await text())} cancelled ${savedKeyCancelled}`);
        await clickOn('menu:Macro');
        await clickOn('itemtext:Add x');
        check('choosing it in the Macro menu runs it too', ...await becomes('x.xx'));

        // A recording made later is another macro; the saved one stays as it was.
        await trigger('IDM_MACRO_STARTRECORDINGMACRO');
        await input.type('y');
        await trigger('IDM_MACRO_STOPRECORDINGMACRO');
        await input.press('m', { ctrl: true, alt: true });
        await trigger('IDM_MACRO_PLAYBACKRECORDEDMACRO');
        check('the saved macro and the newly recorded one are two macros', ...await becomes('x.xxyxy'));

        // A shortcut that is taken cannot be given to a macro.
        await trigger('IDM_MACRO_SAVECURRENTMACRO');
        await dialogOpen();
        await sleep(300);
        await input.type('Clash');
        await input.press('Tab');
        await input.press(' ');     // CTRL
        await input.press('Tab');
        await input.press('Tab');
        await input.press('Tab');
        await input.type('Z');      // Ctrl+Z is Undo
        await sleep(200);
        await screenshot('21-save-macro-shortcut-taken');
        const refusal = await dialogText();
        await input.press('Enter');
        await sleep(300);
        const stillAsking = (await rect('dialogbutton:Cancel')) !== null;
        await input.press('Escape');
        check('a shortcut a menu command has already is refused with the reason, and OK is not available',
            String(refusal).includes('Ctrl+Z is the shortcut of "Undo" already.') && stillAsking && (await dialogClosed()) === true
            && !(await macroMenu()).some((item) => item.startsWith('Clash')),
            `${JSON.stringify(refusal)}, dialog still open: ${stillAsking}, ${JSON.stringify(await macroMenu())}`);

        // Modify Shortcut/Delete Macro...
        await clickOn('menu:Macro');
        await clickOn('itemtext:Modify Shortcut/Delete Macro...');
        const manageDialog = await until(async () => (await rect('dialogbutton:Close')) !== null);
        await screenshot('22-modify-delete-macro');
        await clickOn('dialogbutton:Delete');   // the first one in the list, Notepad++'s own
        await until(async () => (await rect('dialogbutton:Yes')) !== null);
        await clickOn('dialogbutton:Yes');
        await until(async () => (await rect('dialogbutton:Yes')) === null);
        await clickOn('dialogbutton:Modify');   // now "Add x"
        await dialogOpen();
        await sleep(300);
        await input.type('Add an x');           // the name is selected, so this replaces it
        await input.press('Enter');
        await dialogClosed();
        await clickOn('dialogbutton:Close');
        const manageDialogClosed = await until(async () => (await rect('dialogbutton:Close')) === null);
        await input.type('!');
        check('typing goes to the document again as soon as that dialog is closed', ...await becomes('x.xxyxy!'));
        check('saved macros can be deleted and renamed',
            Boolean(manageDialog) && manageDialogClosed === true
            && same((await macroMenu()).slice(-2), ['Add an x\tCtrl+Alt+M', 'Modify Shortcut/Delete Macro...'])
            && !(await macroMenu()).some((item) => item.startsWith('Trim Trailing')), JSON.stringify(await macroMenu()));

        await trigger('IDM_FILE_CLOSEALL');
        for (let question = 0; question < 4; question++) {
            if (await until(async () => (await rect('dialogbutton:No')) !== null)) await clickOn('dialogbutton:No');
            else break;
        }
        check('closing these leaves one fresh document as well',
            (await until(async () => same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]))) === true,
            JSON.stringify(await tabs()));

        // Files ----------------------------------------------------------------------
        // The browser's own file pickers cannot be operated from a test, so they are
        // replaced by stand-ins that hand out real file handles from the page's
        // private file system. Reading, writing and "is this the same file" then work
        // exactly as they do with files on disk. They belong to the page, so a
        // page that was loaded again needs them installed again.
        const installFilePickers = () => session.evaluate(`(async () => {
            const root = await navigator.storage.getDirectory();
            for await (const name of root.keys()) await root.removeEntry(name);
            globalThis.testFiles = {
                picked: [],        // file names the next open picker returns
                saveName: null,    // file name the next save picker returns; default: the suggested name
                suggested: null,   // name the last save picker was asked to suggest
                cancelSave: false, // the next save picker is closed without a choice
                async write(name, bytes) {
                    const writable = await (await root.getFileHandle(name, { create: true })).createWritable();
                    await writable.write(new Uint8Array(bytes));
                    await writable.close();
                },
                async read(name) {
                    const file = await (await root.getFileHandle(name)).getFile();
                    return Array.from(new Uint8Array(await file.arrayBuffer()));
                },
            };
            window.showOpenFilePicker = async () => Promise.all(testFiles.picked.map((name) => root.getFileHandle(name)));
            window.showSaveFilePicker = async (options) => {
                testFiles.suggested = options.suggestedName;
                if (testFiles.cancelSave) {
                    testFiles.cancelSave = false;
                    throw new DOMException('closed without a choice', 'AbortError');
                }
                const name = testFiles.saveName ?? options.suggestedName;
                testFiles.saveName = null;
                return root.getFileHandle(name, { create: true });
            };
        })()`);
        await installFilePickers();
        const utf8 = (content) => Array.from(Buffer.from(content, 'utf8'));
        const putFile = (name, bytes) => session.evaluate(`testFiles.write(${JSON.stringify(name)}, ${JSON.stringify(bytes)})`);
        const fileBytes = (name) => session.evaluate(`testFiles.read(${JSON.stringify(name)})`).catch(() => null);
        const fileHolds = (name, bytes) => until(async () => same(await fileBytes(name), bytes));
        const openFiles = async (...names) => {
            await session.evaluate(`testFiles.picked = ${JSON.stringify(names)}`);
            await trigger('IDM_FILE_OPEN');
        };
        const tabNamed = async (title) => (await tabs()).tabs.find((tab) => tab.title === title);
        const showTab = async (title) => clickOn(`tab:${(await titles()).indexOf(title)}`);
        const answer = async (button) => {
            await until(async () => (await rect(`dialogbutton:${button}`)) !== null);
            await clickOn(`dialogbutton:${button}`);
        };
        const unsavedWarning = () => session.evaluate('window.onbeforeunload !== null');

        await putFile('notes.txt', utf8('første linje\r\nandre linje\r\n'));
        await openFiles('notes.txt');
        await until(async () => (await titles())[0] === 'notes.txt');
        check('File > Open shows the file in place of the untouched "new 1"',
            same((await tabs()).tabs, [{ file: true, modified: false, title: 'notes.txt' }])
            && (await text()) === 'første linje\r\nandre linje\r\n', `${JSON.stringify(await tabs())} ${JSON.stringify(await text())}`);
        const openedStatus = await until(async () => {
            const panels = await statusBar();
            return panels[3] === 'Windows (CR LF)' ? panels : null;
        });
        check('the status bar shows the file\'s line endings and encoding',
            Boolean(openedStatus) && openedStatus[4] === 'UTF-8', JSON.stringify(await statusBar()));
        check('the browser tab title shows the file name',
            (await until(async () => (await pageTitle()) === 'notes.txt - RustPad++')) === true, await pageTitle());
        check('with an unchanged file, Save and Rename are greyed out and Reload is available',
            same(await enabled('IDM_FILE_SAVE', 'IDM_FILE_RENAME', 'IDM_FILE_RELOAD'), [false, false, true]));

        await input.press('End', { ctrl: true });
        await input.type('tredje');
        await input.press('Enter');
        check('a change marks the file as changed, enables Save and makes the page warn before it is left',
            (await until(async () => (await tabNamed('notes.txt')).modified)) === true
            && (await until(async () => (await command('IDM_FILE_SAVE')).enabled)) === true
            && (await until(unsavedWarning)) === true);
        await clickOn(`tool:${CMD.IDM_FILE_SAVE}`);
        check('the Save toolbar button writes the text back to the file, keeping its line endings',
            (await fileHolds('notes.txt', utf8('første linje\r\nandre linje\r\ntredje\r\n'))) === true, JSON.stringify(await fileBytes('notes.txt')));
        check('after saving, the tab is unchanged again and the page no longer warns',
            (await until(async () => !(await tabNamed('notes.txt')).modified)) === true
            && (await until(async () => !(await unsavedWarning()))) === true);
        await input.type('fjerde');
        const saveKeyCancelled = await browserDefaultCancelled('s', { ctrl: true });
        check('Ctrl+S saves',
            (await fileHolds('notes.txt', utf8('første linje\r\nandre linje\r\ntredje\r\nfjerde'))) === true && saveKeyCancelled === true,
            `${JSON.stringify(await fileBytes('notes.txt'))} cancelled ${saveKeyCancelled}`);

        // A save that fails: the message has the keyboard, and nothing is lost.
        await input.type('x');
        await session.evaluate(`globalThis.realCreateWritable = FileSystemFileHandle.prototype.createWritable;
            FileSystemFileHandle.prototype.createWritable = async () => { throw new DOMException('The disk is full.', 'QuotaExceededError'); };`);
        await trigger('IDM_FILE_SAVE');
        const failureShown = await until(async () => (await rect('dialogbutton:OK')) !== null);
        await sleep(200);
        await input.press('Enter');
        check('a save that fails says so, Enter closes the message, and the document keeps its changes',
            Boolean(failureShown) && (await until(async () => (await rect('dialogbutton:OK')) === null)) === true
            && (await tabNamed('notes.txt')).modified && (await text()).endsWith('fjerdex')
            && same(await fileBytes('notes.txt'), utf8('første linje\r\nandre linje\r\ntredje\r\nfjerde')),
            `${JSON.stringify(await tabs())} ${JSON.stringify(await text())}`);
        await session.evaluate('FileSystemFileHandle.prototype.createWritable = realCreateWritable');
        await input.press('z', { ctrl: true });
        check('undoing the change makes the file count as saved again',
            (await until(async () => !(await tabNamed('notes.txt')).modified)) === true, JSON.stringify(await tabs()));

        // Other encodings are converted when opened and written back as they were.
        await putFile('ansi.txt', [0x62, 0x6C, 0xE5, 0x0A]); // "blå" and a line feed in Windows-1252
        await openFiles('ansi.txt');
        await until(async () => (await titles()).length === 2);
        check('a file that is not UTF-8 opens as ANSI with its characters intact',
            (await text()) === 'blå\n' && (await until(async () => same((await statusBar()).slice(3, 5), ['Unix (LF)', 'ANSI']))) === true,
            `${JSON.stringify(await text())} ${JSON.stringify(await statusBar())}`);
        await input.press('End', { ctrl: true });
        await input.type('ø');
        await trigger('IDM_FILE_SAVE');
        check('an ANSI file is saved as ANSI', (await fileHolds('ansi.txt', [0x62, 0x6C, 0xE5, 0x0A, 0xF8])) === true, JSON.stringify(await fileBytes('ansi.txt')));

        await putFile('utf16.txt', [0xFF, 0xFE, 0x68, 0x00, 0xE5, 0x00, 0x0D, 0x00, 0x0A, 0x00]); // "hå" and CR LF
        await putFile('bom.txt', [0xEF, 0xBB, 0xBF, 0x68, 0x69]); // "hi" after a UTF-8 byte order mark
        await openFiles('utf16.txt', 'bom.txt');
        await until(async () => (await titles()).length === 4);
        check('several files chosen at once open in one go', same(await titles(), ['notes.txt', 'ansi.txt', 'utf16.txt', 'bom.txt']), String(await titles()));
        check('a UTF-8 file with a byte order mark is recognised, and the Encoding menu marks it',
            (await text()) === 'hi' && (await until(async () => (await statusBar())[4] === 'UTF-8-BOM')) === true
            && (await command('IDM_FORMAT_UTF_8')).checked && !(await command('IDM_FORMAT_AS_UTF_8')).checked,
            `${JSON.stringify(await text())} ${JSON.stringify(await statusBar())}`);
        await showTab('utf16.txt');
        check('a UTF-16 file opens as text',
            (await text()) === 'hå\r\n' && (await until(async () => same((await statusBar()).slice(3, 5), ['Windows (CR LF)', 'UTF-16 LE BOM']))) === true,
            `${JSON.stringify(await text())} ${JSON.stringify(await statusBar())}`);
        await input.press('End', { ctrl: true });
        await input.type('!');
        await trigger('IDM_FILE_SAVE');
        check('a UTF-16 file is saved as UTF-16',
            (await fileHolds('utf16.txt', [0xFF, 0xFE, 0x68, 0x00, 0xE5, 0x00, 0x0D, 0x00, 0x0A, 0x00, 0x21, 0x00])) === true,
            JSON.stringify(await fileBytes('utf16.txt')));

        await openFiles('notes.txt');
        await sleep(400);
        check('opening a file that is already open shows its tab instead of a second copy',
            (await titles()).length === 4 && (await tabs()).current === 0, JSON.stringify(await tabs()));

        // Save As, Save a Copy As, Save All
        await trigger('IDM_FILE_NEW');
        await input.type('draft');
        await trigger('IDM_FILE_SAVEAS');
        check('Save As suggests a .txt name for a new document and writes the file',
            (await fileHolds('new 1.txt', utf8('draft'))) === true && (await session.evaluate('testFiles.suggested')) === 'new 1.txt',
            `${JSON.stringify(await fileBytes('new 1.txt'))} suggested ${await session.evaluate('testFiles.suggested')}`);
        check('after Save As the tab carries the file name and is unchanged',
            (await until(async () => same(await tabNamed('new 1.txt'), { file: true, modified: false, title: 'new 1.txt' }))) === true,
            JSON.stringify(await tabs()));
        await input.type(' v2');
        await trigger('IDM_FILE_SAVE');
        check('Save then goes to the file chosen in Save As', (await fileHolds('new 1.txt', utf8('draft v2'))) === true);
        await input.type(' v3');
        await session.evaluate("testFiles.saveName = 'copy.txt'");
        await trigger('IDM_FILE_SAVECOPYAS');
        check('Save a Copy As writes another file and leaves the document as it was',
            (await fileHolds('copy.txt', utf8('draft v2 v3'))) === true
            && same(await tabNamed('new 1.txt'), { file: true, modified: true, title: 'new 1.txt' })
            && same(await fileBytes('new 1.txt'), utf8('draft v2')), JSON.stringify(await tabs()));

        // A file that is open in one tab is not written to from another.
        await session.evaluate("testFiles.saveName = 'notes.txt'");
        await trigger('IDM_FILE_SAVEAS');
        const refused = await until(async () => (await rect('dialogbutton:OK')) !== null);
        await screenshot('17-save-as-open-file');
        await sleep(200);
        await input.press('Enter');
        await until(async () => (await rect('dialogbutton:OK')) === null);
        check('Save As onto a file that is open in another tab is refused, and that file is left alone',
            Boolean(refused) && same(await fileBytes('notes.txt'), utf8('første linje\r\nandre linje\r\ntredje\r\nfjerde'))
            && same(await titles(), ['notes.txt', 'ansi.txt', 'utf16.txt', 'bom.txt', 'new 1.txt'])
            && same(await tabNamed('new 1.txt'), { file: true, modified: true, title: 'new 1.txt' }),
            `${await titles()} ${JSON.stringify(await fileBytes('notes.txt'))}`);

        await showTab('bom.txt');
        await input.type('>');
        await trigger('IDM_FILE_NEW');
        await input.type('never saved');
        check('Save All is available while any document has changes', (await until(async () => (await command('IDM_FILE_SAVEALL')).enabled)) === true);
        await trigger('IDM_FILE_SAVEALL');
        check('Save All saves every changed document that has a file',
            (await fileHolds('new 1.txt', utf8('draft v2 v3'))) === true && (await fileHolds('bom.txt', [0xEF, 0xBB, 0xBF, 0x3E, 0x68, 0x69])) === true,
            `${JSON.stringify(await fileBytes('new 1.txt'))} ${JSON.stringify(await fileBytes('bom.txt'))}`);
        check('Save All leaves a document without a file marked as changed',
            (await until(async () => same((await tabs()).tabs.filter((tab) => tab.modified).map((tab) => tab.title), ['new 1']))) === true,
            JSON.stringify(await tabs()));
        check('and is greyed out while only documents without a file have changes, since it could save nothing',
            (await until(async () => !(await command('IDM_FILE_SAVEALL')).enabled)) === true);

        // Reload and Rename
        // A reloaded file starts afresh: the horizontal scroll range of a long
        // line it no longer has does not stay behind.
        await showTab('ansi.txt');
        await putFile('ansi.txt', [0x62, 0x6C, 0xE5, ...utf8('w'.repeat(400))]);
        await trigger('IDM_FILE_RELOAD');
        const wideScrollRange = await until(async () => {
            const width = await sci('SCI_GETSCROLLWIDTH');
            return width > 2000 ? width : 0;
        });
        await putFile('ansi.txt', utf8('now utf-8: æ'));
        await showTab('ansi.txt');
        await trigger('IDM_FILE_RELOAD');
        check('Reload from Disk reads the file again, encoding included',
            (await until(async () => (await text()) === 'now utf-8: æ')) === true && (await until(async () => (await statusBar())[4] === 'UTF-8')) === true,
            `${JSON.stringify(await text())} ${JSON.stringify(await statusBar())}`);
        await sleep(300);
        check('and the scroll range of the longer line it had before is gone',
            wideScrollRange > 2000 && (await sci('SCI_GETSCROLLWIDTH')) < 1000 && (await sci('SCI_GETXOFFSET')) === 0,
            `${wideScrollRange} -> ${await sci('SCI_GETSCROLLWIDTH')}`);
        await input.type('unsaved ');
        await trigger('IDM_FILE_RELOAD');
        await until(async () => (await rect('dialogbutton:No')) !== null);
        await sleep(200);
        await input.press('Escape');
        check('Escape in the reload question, which has no Cancel, answers No',
            (await until(async () => (await rect('dialogbutton:No')) === null)) === true && (await text()) === 'unsaved now utf-8: æ',
            JSON.stringify(await text()));
        await trigger('IDM_FILE_RELOAD');
        await answer('No');
        const keptAfterNo = await text();
        await trigger('IDM_FILE_RELOAD');
        await answer('Yes');
        check('Reload asks before dropping unsaved changes',
            keptAfterNo === 'unsaved now utf-8: æ' && (await until(async () => (await text()) === 'now utf-8: æ')) === true
            && !(await tabNamed('ansi.txt')).modified, `${JSON.stringify(keptAfterNo)} then ${JSON.stringify(await text())}`);

        await showTab('new 1');
        check('Rename is offered for a document without a file', (await until(async () => (await command('IDM_FILE_RENAME')).enabled)) === true);
        await trigger('IDM_FILE_RENAME');
        await until(async () => (await rect('dialogbutton:OK')) !== null);
        await screenshot('12-rename');
        await sleep(300);
        // No click into the field: typing has to land there by itself.
        await input.type('todo');
        await input.press('Enter');
        check('Rename gives the tab another name',
            (await until(async () => (await titles()).includes('todo'))) === true && !(await titles()).includes('new 1'), String(await titles()));
        await input.type('!');
        check('typing works right after renaming', (await text()) === 'never saved!', JSON.stringify(await text()));

        // Closing documents with changes
        await showTab('notes.txt');
        await input.press('End', { ctrl: true });
        await input.type(' femte');
        await clickOn(`tabclose:${(await tabs()).current}`);
        await until(async () => (await rect('dialogbutton:Yes')) !== null);
        await screenshot('13-save-question');
        await answer('Yes');
        check('closing a changed file and answering Yes saves it first',
            (await fileHolds('notes.txt', utf8('første linje\r\nandre linje\r\ntredje\r\nfjerde femte'))) === true
            && (await until(async () => !(await titles()).includes('notes.txt'))) === true, String(await titles()));

        await showTab('todo');
        await session.evaluate('testFiles.cancelSave = true');
        await trigger('IDM_FILE_CLOSE');
        await answer('Yes');
        await sleep(400);
        check('closing the save picker without choosing a file keeps the document open',
            (await titles()).includes('todo') && (await tabNamed('todo')).modified, JSON.stringify(await tabs()));
        await trigger('IDM_FILE_CLOSE');
        await answer('Yes');
        check('answering Yes for a document without a file asks where to save, then closes it',
            (await fileHolds('todo.txt', utf8('never saved!'))) === true && (await until(async () => !(await titles()).includes('todo'))) === true,
            `${JSON.stringify(await fileBytes('todo.txt'))} ${await titles()}`);

        // Enter answers the question with its default, which is Yes as in Notepad++.
        await putFile('enter.txt', utf8('body'));
        await openFiles('enter.txt');
        await until(async () => (await titles()).includes('enter.txt'));
        await input.type('new ');
        await trigger('IDM_FILE_CLOSE');
        await until(async () => (await rect('dialogbutton:Yes')) !== null);
        await sleep(200);
        await input.press('Enter');
        check('pressing Enter in the save question saves and closes',
            (await fileHolds('enter.txt', utf8('new body'))) === true && (await until(async () => !(await titles()).includes('enter.txt'))) === true,
            `${JSON.stringify(await fileBytes('enter.txt'))} ${await titles()}`);

        // Two changed documents among the open ones: each is asked about in turn.
        await showTab('ansi.txt');
        await input.type('a');
        await showTab('bom.txt');
        await input.type('b');
        await trigger('IDM_FILE_CLOSEALL');
        await answer('No');
        await until(async () => (await tabs()).tabs.filter((tab) => tab.modified).length === 1);
        const shownForSecondQuestion = (await tabs()).tabs[(await tabs()).current].title;
        await answer('Cancel');
        await sleep(300);
        check('Close All asks about each changed document in turn, showing it, and Cancel stops there',
            shownForSecondQuestion === 'bom.txt' && same(await titles(), ['bom.txt', 'new 1.txt'])
            && same(await fileBytes('ansi.txt'), utf8('now utf-8: æ')), `${shownForSecondQuestion}: ${await titles()}`);
        await trigger('IDM_FILE_CLOSEALL');
        await answer('No');
        check('after closing everything a fresh "new 1" remains and the page no longer warns',
            (await until(async () => same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]))) === true
            && (await until(async () => !(await unsavedWarning()))) === true, JSON.stringify(await tabs()));

        // Syntax highlighting -----------------------------------------------------------
        // Style numbers of the SQL lexer, and colours as Scintilla counts them (0xBBGGRR).
        const SQL = { plain: 0, lineComment: 2, number: 4, keyword: 5, identifier: 11, dataType: 19 };
        const BLUE = 0xFF0000;
        const GREEN = 0x008000;
        const styleAt = (position) => sci('SCI_GETSTYLEAT', position);
        const stylesAt = (...positions) => Promise.all(positions.map(styleAt));
        const documentType = async () => (await statusBar())[0];
        const checked = async (name) => (await command(name)).checked;
        // Positions in the text below: select at 0, name at 7, int at 23, 42 at 46, the comment at 49.
        const query = 'select name, cast(x as int) from t where id = 42 -- note';
        const queryPositions = [0, 7, 23, 46, 49];
        const queryStyles = [SQL.keyword, SQL.identifier, SQL.dataType, SQL.number, SQL.lineComment];
        await input.type(query);
        await sleep(300);
        // The word "select" as plain text, to compare with the highlighted one further down.
        const wordArea = async () => {
            const from = await pointAt(0, 0);
            const to = await pointAt(6, 0);
            const lineHeight = await sci('SCI_TEXTHEIGHT');
            return [from.x, from.y - lineHeight / 2, to.x - from.x, lineHeight];
        };
        const plainWordArea = await wordArea();
        const plainInk = await inkIn(...plainWordArea);
        check('a new document is normal text: nothing is highlighted and None is ticked in the Language menu',
            same(await stylesAt(...queryPositions), [0, 0, 0, 0, 0]) && (await documentType()) === 'Normal text file'
            && (await checked('IDM_LANG_TEXT')) && !(await checked('IDM_LANG_SQL')),
            `${await stylesAt(...queryPositions)} ${await documentType()}`);

        await clickOn('menu:Language');
        await clickOn('submenu:S');
        await clickOn(`item:${CMD.IDM_LANG_SQL}`);
        check('Language > S > SQL highlights keywords, data types, numbers and comments',
            (await until(async () => same(await stylesAt(...queryPositions), queryStyles))) === true,
            String(await stylesAt(...queryPositions)));
        check('with Notepad++\'s colours: keywords bold blue, comments green',
            (await sci('SCI_STYLEGETFORE', SQL.keyword)) === BLUE && (await sci('SCI_STYLEGETBOLD', SQL.keyword)) === 1
            && (await sci('SCI_STYLEGETFORE', SQL.lineComment)) === GREEN && (await sci('SCI_STYLEGETBOLD', SQL.lineComment)) === 0,
            `${await sci('SCI_STYLEGETFORE', SQL.keyword)} ${await sci('SCI_STYLEGETFORE', SQL.lineComment)}`);
        const boldWordArea = await wordArea();
        const boldInk = await inkIn(...boldWordArea);
        check('keywords are drawn bold: clearly more ink than the same word in plain text',
            plainInk > 0.05 && boldInk > plainInk * 1.15, `plain ${plainInk.toFixed(3)}, highlighted ${boldInk.toFixed(3)}`);
        check('and bold text is as wide as plain text, so the columns stay aligned',
            same(boldWordArea, plainWordArea), `${plainWordArea} / ${boldWordArea}`);
        check('the status bar names the language and the Language menu ticks it',
            (await until(async () => (await documentType()) === 'Structured Query Language file')) === true
            && (await checked('IDM_LANG_SQL')) && !(await checked('IDM_LANG_TEXT')), await documentType());
        await input.type(' select');
        check('typing works right after choosing a language, and new text is highlighted too',
            (await text()) === `${query} select` && (await until(async () => (await styleAt(query.length + 1)) === SQL.lineComment)) === true,
            JSON.stringify(await text()));
        await input.press('Enter');
        await input.type('SELECT 1');
        check('keywords are recognised in upper case as well',
            (await until(async () => (await styleAt((await sci('SCI_GETLENGTH')) - 8)) === SQL.keyword)) === true);
        await screenshot('15-sql-highlighting');

        // Each document has its own language; the colours follow the one that is shown.
        await trigger('IDM_FILE_NEW');
        await input.type('select 1');
        await sleep(300);
        check('another document stays normal text',
            same(await stylesAt(0, 7), [0, 0]) && (await documentType()) === 'Normal text file' && (await checked('IDM_LANG_TEXT'))
            && (await sci('SCI_STYLEGETFORE', SQL.keyword)) === 0, `${await stylesAt(0, 7)} ${await documentType()}`);
        await clickOn('tab:0');
        check('switching back shows the SQL document highlighted again',
            (await until(async () => same(await stylesAt(...queryPositions), queryStyles))) === true
            && (await sci('SCI_STYLEGETFORE', SQL.keyword)) === BLUE && (await documentType()) === 'Structured Query Language file',
            `${await stylesAt(...queryPositions)} ${await documentType()}`);
        await trigger('IDM_LANG_TEXT');
        check('Language > None (Normal Text) takes the highlighting away',
            (await until(async () => same(await stylesAt(...queryPositions), [0, 0, 0, 0, 0]))) === true
            && (await documentType()) === 'Normal text file', `${await stylesAt(...queryPositions)} ${await documentType()}`);
        check('a language that is not offered (Objective-C) stays greyed out',
            (await command('IDM_LANG_OBJC')).enabled === false && (await trigger('IDM_LANG_OBJC')) === false);

        // Every language of the Language menu: choosing it attaches a lexer, which
        // then works through text that is not of its kind without tripping up.
        const languages = loadLanguages();
        await trigger('IDM_FILE_NEW');
        await input.type('int main() { return 0; } // "x" \'y\' <a b="c">1.5</a> # $v = @(1) -- ;');
        const languageFailures = [];
        for (const language of languages) {
            const ran = await session.evaluate(`editorTest.trigger(${language.command})`);
            await sci('SCI_COLOURISE', 0, -1);
            const lexer = await sci('SCI_GETLEXER');
            const shown = await documentType();
            if (!ran || lexer <= 1 || shown !== language.description) languageFailures.push(`${language.name}: ran ${ran}, lexer ${lexer}, "${shown}"`);
        }
        check(`all ${languages.length} languages of the Language menu can be chosen, each with its lexer and its name in the status bar`,
            languages.length >= 90 && languageFailures.length === 0, languageFailures.slice(0, 5).join(' | '));
        await undoAll();
        await trigger('IDM_FILE_CLOSE');
        await until(async () => (await titles()).length === 1);

        // A closer look at some of them, by the style numbers their lexers give.
        const highlighted = async (languageCommand, source, expected) => {
            await trigger('IDM_FILE_NEW');
            await input.type(source);
            await trigger(languageCommand);
            const positions = Object.keys(expected).map(Number);
            const wanted = Object.values(expected);
            const matches = await until(async () => same(await stylesAt(...positions), wanted));
            const detail = `${positions} -> ${await stylesAt(...positions)}, expected ${wanted}`;
            await undoAll();
            await trigger('IDM_FILE_CLOSE');
            await until(async () => (await titles()).length === 1);
            return [matches === true, detail];
        };
        check('C++: types, keywords, numbers and comments',
            ...await highlighted('IDM_LANG_CPP', 'int main() { return 0; } // done', { 0: 16, 13: 5, 20: 4, 25: 2 }));
        check('Python: keywords, function names and comments',
            ...await highlighted('IDM_LANG_PYTHON', 'def f(x):  # note', { 0: 5, 4: 9, 11: 1 }));
        check('JSON: property names, strings, numbers and keywords',
            ...await highlighted('IDM_LANG_JSON', '{"name": "x", "n": 42, "ok": true}', { 2: 4, 10: 2, 19: 1, 29: 11 }));
        check('HTML: tags and attributes, and JavaScript inside a script element',
            ...await highlighted('IDM_LANG_HTML', '<p class="a">x</p><script>var a = 1;</script>', { 1: 1, 3: 3, 26: 47, 34: 45 }));
        check('XML: tags and attributes',
            ...await highlighted('IDM_LANG_XML', '<?xml version="1.0"?><a b="c">t</a>', { 22: 1, 24: 3 }));

        // A file's extension chooses the language, when opening and in Save As.
        await putFile('report.sql', utf8('SELECT id FROM orders;\n'));
        await openFiles('report.sql');
        await until(async () => (await titles()).includes('report.sql'));
        check('opening a .sql file highlights it',
            (await until(async () => same(await stylesAt(0, 7), [SQL.keyword, SQL.identifier]))) === true
            && (await documentType()) === 'Structured Query Language file', `${await stylesAt(0, 7)} ${await documentType()}`);
        await showTab('new 2');
        await session.evaluate("testFiles.saveName = 'script.sql'");
        await trigger('IDM_FILE_SAVEAS');
        check('Save As with a .sql name makes the document SQL',
            (await until(async () => (await titles()).includes('script.sql'))) === true
            && (await until(async () => same(await stylesAt(0, 7), [SQL.keyword, SQL.number]))) === true
            && (await documentType()) === 'Structured Query Language file', `${await titles()} ${await stylesAt(0, 7)}`);
        await session.evaluate("testFiles.saveName = 'script.sql'");
        await trigger('IDM_FILE_SAVEAS');
        await sleep(500);
        check('Save As onto the document\'s own file just saves it',
            (await rect('dialogbutton:OK')) === null && (await titles()).filter((title) => title === 'script.sql').length === 1
            && same(await tabNamed('script.sql'), { file: true, modified: false, title: 'script.sql' }), JSON.stringify(await tabs()));
        await session.evaluate("testFiles.saveName = 'script.txt'");
        await trigger('IDM_FILE_SAVEAS');
        check('and saving it under a .txt name makes it normal text again, as the name now says',
            (await until(async () => (await titles()).includes('script.txt'))) === true
            && (await until(async () => (await documentType()) === 'Normal text file')) === true && same(await stylesAt(0, 7), [0, 0]),
            `${await titles()} ${await documentType()}`);

        // Other languages by file name, and by the first line where the name does not tell.
        const opensAs = async (name, content) => {
            await putFile(name, utf8(content));
            await openFiles(name);
            await until(async () => (await titles()).includes(name));
            await sleep(100);
            const type = await documentType();
            // Closed again, so the tab strip does not fill up and scroll.
            await trigger('IDM_FILE_CLOSE');
            await until(async () => !(await titles()).includes(name));
            return type;
        };
        const openedAs = [
            await opensAs('main.cpp', 'int main() {}\n'),
            await opensAs('tool.py', 'print(1)\n'),
            await opensAs('data.json', '{}\n'),
            await opensAs('page.html', '<p>x</p>\n'),
            await opensAs('Makefile', 'all:\n\techo hi\n'),
            await opensAs('CMakeLists.txt', 'project(x)\n'),
        ];
        check('files open in the language their name stands for',
            same(openedAs, ['C++ source file', 'Python file', 'JSON file', 'Hyper Text Markup Language file', 'Makefile', 'CMake file']),
            JSON.stringify(openedAs));
        const byFirstLine = [
            await opensAs('backup', '#!/bin/bash\necho hi\n'),
            await opensAs('feed.txt', '<?xml version="1.0"?>\n<feed/>\n'),
            await opensAs('plain', 'just some notes\n'),
        ];
        check('where the name does not tell, the first line can: a #! line, an XML declaration',
            same(byFirstLine, ['Unix script file', 'eXtensible Markup Language file', 'Normal text file']), JSON.stringify(byFirstLine));

        await showTab('new 1');
        await trigger('IDM_LANG_SQL');
        await session.evaluate("testFiles.saveName = 'plain.txt'");
        await trigger('IDM_FILE_SAVEAS');
        await until(async () => (await titles()).includes('plain.txt'));
        check('a file name that says nothing about the language leaves a chosen language as it is',
            (await documentType()) === 'Structured Query Language file', await documentType());
        await trigger('IDM_FILE_CLOSEALL');
        check('closing these leaves one fresh, plain document',
            (await until(async () => same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]))) === true
            && (await documentType()) === 'Normal text file' && (await checked('IDM_LANG_TEXT')), JSON.stringify(await tabs()));

        // Typing, or another file command, while a file is being read or written -------------
        // Reads and writes are held back here until the test lets them go.
        await putFile('race.txt', utf8('first'));
        await putFile('good.txt', utf8('good'));
        await putFile('broken.txt', utf8('broken'));
        await putFile('tool', utf8('#!/usr/bin/env python3\nprint(1)\n'));
        await session.evaluate(`globalThis.held = { writes: [], reads: [], holdWrites: false, holdReads: false, unreadable: null };
            globalThis.realCreateWritable = FileSystemFileHandle.prototype.createWritable;
            globalThis.realGetFile = FileSystemFileHandle.prototype.getFile;
            FileSystemFileHandle.prototype.createWritable = async function (...options) {
                const writable = await realCreateWritable.apply(this, options);
                if (!held.holdWrites) return writable;
                const close = writable.close.bind(writable);
                writable.close = () => new Promise((resolve, reject) => held.writes.push(() => close().then(resolve, reject)));
                return writable;
            };
            FileSystemFileHandle.prototype.getFile = function () {
                if (this.name === held.unreadable) return Promise.reject(new DOMException('The file is gone.', 'NotFoundError'));
                if (!held.holdReads) return realGetFile.call(this);
                return new Promise((resolve, reject) => held.reads.push(() => realGetFile.call(this).then(resolve, reject)));
            };`);
        const holding = (what) => until(() => session.evaluate(`held.${what}.length === 1`));
        const letGo = (what) => session.evaluate(`held.hold${what[0].toUpperCase()}${what.slice(1)} = false; held.${what}.shift()()`);

        await openFiles('race.txt');
        await until(async () => (await titles()).includes('race.txt'));
        await input.press('End', { ctrl: true });
        await input.type(' saved');
        await session.evaluate('held.holdWrites = true');
        await trigger('IDM_FILE_SAVE');
        await holding('writes');
        await input.type(' later');
        await letGo('writes');
        check('text typed while the file is being written is not counted as saved',
            (await fileHolds('race.txt', utf8('first saved'))) === true && (await text()) === 'first saved later'
            && (await until(async () => (await tabNamed('race.txt')).modified)) === true
            && (await until(async () => (await command('IDM_FILE_SAVE')).enabled)) === true,
            `${JSON.stringify(await fileBytes('race.txt'))} ${JSON.stringify(await tabs())}`);
        await trigger('IDM_FILE_CLOSE');
        const askedBeforeClosing = await until(async () => (await rect('dialogbutton:Cancel')) !== null);
        await answer('Cancel');
        check('so closing the tab asks about it instead of dropping it', Boolean(askedBeforeClosing) && (await titles()).includes('race.txt'));
        await trigger('IDM_FILE_SAVE');
        check('and saving again writes it',
            (await fileHolds('race.txt', utf8('first saved later'))) === true && (await until(async () => !(await tabNamed('race.txt')).modified)) === true,
            JSON.stringify(await fileBytes('race.txt')));

        await putFile('race.txt', utf8('from disk'));
        await session.evaluate('held.holdReads = true');
        await trigger('IDM_FILE_RELOAD');
        await holding('reads');
        await input.type(' typed');
        await letGo('reads');
        const askedBeforeReloading = await until(async () => (await rect('dialogbutton:No')) !== null);
        await answer('No');
        check('text typed while the file is being read for Reload is asked about, not thrown away',
            Boolean(askedBeforeReloading) && (await text()) === 'first saved later typed' && (await tabNamed('race.txt')).modified,
            JSON.stringify(await text()));
        await trigger('IDM_FILE_RELOAD');
        await answer('Yes');
        check('and answering Yes reloads', (await until(async () => (await text()) === 'from disk')) === true, JSON.stringify(await text()));

        await trigger('IDM_FILE_NEW');
        await input.type('draft');
        await session.evaluate("testFiles.saveName = 'target.txt'; held.holdWrites = true");
        await trigger('IDM_FILE_SAVEAS');
        await holding('writes');
        await openFiles('target.txt');
        await sleep(300);
        const tabsWhileWriting = await titles();
        await letGo('writes');
        check('opening a file while it is being saved under that name does not give it a second tab',
            !tabsWhileWriting.includes('target.txt')
            && (await until(async () => same(await tabNamed('target.txt'), { file: true, modified: false, title: 'target.txt' }))) === true
            && (await sleep(400), (await titles()).filter((title) => title === 'target.txt').length === 1)
            && (await text()) === 'draft' && (await fileHolds('target.txt', utf8('draft'))) === true,
            `${tabsWhileWriting} -> ${await titles()} ${JSON.stringify(await text())}`);

        await session.evaluate("held.unreadable = 'broken.txt'");
        await openFiles('good.txt', 'broken.txt');
        const openFailure = await until(async () => (await rect('dialogbutton:OK')) !== null);
        await sleep(200);
        await input.press('Enter');
        await until(async () => (await rect('dialogbutton:OK')) === null);
        check('when one of several files cannot be read, a message says so and the others still open',
            Boolean(openFailure) && (await titles()).includes('good.txt') && !(await titles()).includes('broken.txt') && (await text()) === 'good',
            `${await titles()} ${JSON.stringify(await text())}`);
        await session.evaluate('held.unreadable = null');
        await showTab('race.txt');
        await openFiles('good.txt');
        await sleep(400);
        check('and opening the readable one again shows its tab, with its text',
            (await titles()).filter((title) => title === 'good.txt').length === 1 && (await text()) === 'good',
            `${await titles()} ${JSON.stringify(await text())}`);

        await openFiles('tool');
        await until(async () => (await titles()).includes('tool'));
        const scriptTypes = [await documentType()];
        await session.evaluate("testFiles.saveName = 'tool'");
        await trigger('IDM_FILE_SAVEAS');
        await sleep(500);
        scriptTypes.push(await documentType());
        await session.evaluate("testFiles.saveName = 'tool-copy'");
        await trigger('IDM_FILE_SAVEAS');
        await until(async () => (await titles()).includes('tool-copy'));
        scriptTypes.push(await documentType());
        check('a script recognised by its first line keeps its language when saved to its own file or under another name that does not tell',
            same(scriptTypes, ['Python file', 'Python file', 'Python file']), JSON.stringify(scriptTypes));

        await trigger('IDM_LANG_SQL');
        await trigger('IDM_LANG_SQL');
        check('choosing the language that is already chosen leaves it ticked',
            (await checked('IDM_LANG_SQL')) && !(await checked('IDM_LANG_PYTHON')) && (await documentType()) === 'Structured Query Language file');

        await session.evaluate(`FileSystemFileHandle.prototype.createWritable = realCreateWritable;
            FileSystemFileHandle.prototype.getFile = realGetFile;`);
        await trigger('IDM_FILE_CLOSEALL');
        for (let question = 0; question < 4; question++) {
            if (await until(async () => (await rect('dialogbutton:No')) !== null)) await clickOn('dialogbutton:No');
            else break;
        }
        check('closing these leaves one fresh document, too',
            (await until(async () => same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]))) === true, JSON.stringify(await tabs()));

        // Browsers without file handles: files come in through an upload field and go out as downloads.
        await session.evaluate(`window.showOpenFilePicker = undefined; window.showSaveFilePicker = undefined;
            globalThis.downloads = [];
            HTMLAnchorElement.prototype.click = function () { downloads.push({ name: this.download, url: this.href }); };`);
        const uploadPath = path.join(outDir, 'upload.txt');
        await writeFile(uploadPath, 'from an upload\n');
        await session.send('Page.setInterceptFileChooserDialog', { enabled: true });
        const chooserOpened = session.nextEvent('Page.fileChooserOpened');
        await trigger('IDM_FILE_OPEN');
        await session.send('DOM.setFileInputFiles', { files: [uploadPath], backendNodeId: (await chooserOpened).backendNodeId });
        check('without file handles, Open reads a file through an upload field',
            (await until(async () => same((await tabs()).tabs, [{ file: false, modified: false, title: 'upload.txt' }]))) === true
            && (await text()) === 'from an upload\n', `${JSON.stringify(await tabs())} ${JSON.stringify(await text())}`);
        await input.type('edited ');
        await trigger('IDM_FILE_SAVE');
        const download = await until(() => session.evaluate('downloads[0]'));
        const downloaded = download ? await session.evaluate(`fetch(${JSON.stringify(download.url)}).then((response) => response.text())`) : null;
        check('without file handles, Save hands the file over as a download',
            Boolean(download) && download.name === 'upload.txt' && downloaded === 'edited from an upload\n', `${JSON.stringify(download)} ${JSON.stringify(downloaded)}`);
        await session.send('Page.setInterceptFileChooserDialog', { enabled: false });
        await trigger('IDM_FILE_CLOSE');
        check('the test leaves one fresh document behind',
            (await until(async () => same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]))) === true, JSON.stringify(await tabs()));

        // Clipboard (headless Chrome has its own clipboard, separate from the system's)
        if (clipboardTests) {
            const clipboardText = () => session.evaluate('navigator.clipboard.readText()');
            await reset();
            await input.type('copy me');
            await input.press('a', { ctrl: true });
            await input.press('c', { ctrl: true }, ['copy']);
            await sleep(300);
            check('Ctrl+C puts the selection on the clipboard', (await clipboardText()) === 'copy me', JSON.stringify(await clipboardText()));
            await session.evaluate("navigator.clipboard.writeText('')");
            await input.press('x', { ctrl: true }, ['cut']);
            await sleep(300);
            check('Ctrl+X removes the selection and puts it on the clipboard',
                (await text()) === '' && (await clipboardText()) === 'copy me',
                `${JSON.stringify(await text())} / ${JSON.stringify(await clipboardText())}`);
            await input.press('v', { ctrl: true }, ['paste']);
            await sleep(300);
            check('Ctrl+V pastes it back', (await text()) === 'copy me', JSON.stringify(await text()));
            await session.evaluate("navigator.clipboard.writeText(' from outside')");
            await input.press('End', { ctrl: true });
            await input.press('v', { ctrl: true }, ['paste']);
            await sleep(300);
            check('Ctrl+V pastes text copied outside the app', (await text()) === 'copy me from outside', JSON.stringify(await text()));

            // The older clipboard keys. The browser acts on them too, so they must not act twice.
            await reset();
            await input.type('old keys');
            await input.press('a', { ctrl: true });
            await session.evaluate("navigator.clipboard.writeText('')");
            const ctrlInsertCancelled = await browserDefaultCancelled('Insert', { ctrl: true }, ['copy']);
            check('Ctrl+Insert copies', (await until(async () => (await clipboardText()) === 'old keys')) === true && ctrlInsertCancelled === false,
                `${JSON.stringify(await clipboardText())}, default cancelled: ${ctrlInsertCancelled}`);
            await session.evaluate("navigator.clipboard.writeText('')");
            await input.press('Delete', { shift: true }, ['cut']);
            check('Shift+Delete cuts', (await until(async () => (await clipboardText()) === 'old keys')) === true && (await text()) === '',
                `${JSON.stringify(await text())} / ${JSON.stringify(await clipboardText())}`);
            await session.evaluate("navigator.clipboard.writeText('fresh')");
            await input.press('Insert', { shift: true }, ['paste']);
            await sleep(400);
            check('Shift+Insert pastes the current clipboard text once', (await text()) === 'fresh', JSON.stringify(await text()));

            // Scrolling needs a long document; pasting is the quick way to get one.
            const manyLines = Array.from({ length: 300 }, (_, index) => `line ${index + 1}`).join('\n');
            await reset();
            await session.evaluate(`navigator.clipboard.writeText(${JSON.stringify(manyLines)})`);
            await input.press('v', { ctrl: true }, ['paste']);
            await sleep(500);
            check('pasting 300 lines gives 300 lines', (await sci('SCI_GETLINECOUNT')) === 300, String(await sci('SCI_GETLINECOUNT')));
            const pastedLength = await sci('SCI_GETLENGTH');
            const grouped = (value) => value.toLocaleString('en-US');
            await checkStatusBar('large numbers get thousands separators',
                `length: ${grouped(pastedLength)}    lines: 300`, `Ln: 300    Col: 9    Pos: ${grouped(pastedLength + 1)}`);
            await input.press('Home', { ctrl: true });
            check('keys still work after pasting (Ctrl+Home)',
                (await caret()) === 0 && (await sci('SCI_GETFIRSTVISIBLELINE')) === 0,
                `caret ${await caret()}, first line ${await sci('SCI_GETFIRSTVISIBLELINE')}`);
            await input.wheel(400, 300, 480);
            const afterWheel = await sci('SCI_GETFIRSTVISIBLELINE');
            check('the mouse wheel scrolls the text without moving the caret',
                afterWheel > 0 && (await caret()) === 0, `first line ${afterWheel}, caret ${await caret()}`);
            await input.press('PageDown');
            const lineAfterPageDown = await sci('SCI_LINEFROMPOSITION', await caret());
            check('PageDown moves the caret a page down', lineAfterPageDown > 5 && lineAfterPageDown < 100, String(lineAfterPageDown));
            await screenshot('03-scrolled');

            // The line-number margin has to widen for five-digit line numbers.
            const marginBefore = await sci('SCI_GETMARGINWIDTHN', 0);
            await reset();
            await session.evaluate(`navigator.clipboard.writeText(${JSON.stringify('x\n'.repeat(12000))})`);
            await input.press('v', { ctrl: true }, ['paste']);
            const marginWide = await until(async () => {
                const width = await sci('SCI_GETMARGINWIDTHN', 0);
                return width > marginBefore ? width : 0;
            });
            await screenshot('04-twelve-thousand-lines');
            await reset();
            await input.type('x');
            check('the line-number margin widens past 9,999 lines and narrows again',
                marginWide > marginBefore && (await until(async () => (await sci('SCI_GETMARGINWIDTHN', 0)) === marginBefore)) === true,
                `${marginBefore} -> ${marginWide} -> ${await sci('SCI_GETMARGINWIDTHN', 0)}`);

            // Text pasted into a new, empty document can show what language it is.
            const pasteText = async (content) => {
                await session.evaluate(`navigator.clipboard.writeText(${JSON.stringify(content)})`);
                await input.press('v', { ctrl: true }, ['paste']);
                await sleep(400);
            };
            const sqlScript = "-- The rows to move\nSELECT s.Id, s.Dato\nFROM avdekl.Statuser s\nWHERE s.IsDeleted = 0;\n";
            const keywordStyled = async () => (await styleAt((await text()).indexOf('SELECT'))) === SQL.keyword;
            await undoAll();
            await reset();
            await trigger('IDM_FILE_NEW');
            await pasteText(sqlScript);
            check('SQL pasted into a new document is recognised: highlighted, named in the status bar, ticked in the menu',
                (await until(async () => (await documentType()) === 'Structured Query Language file')) === true
                && (await until(keywordStyled)) === true && (await checked('IDM_LANG_SQL')),
                `${await documentType()} ${JSON.stringify((await text()).slice(0, 40))}`);
            await screenshot('16-pasted-sql');

            // The user's own choice of language is not second-guessed.
            await trigger('IDM_LANG_TEXT');
            await input.press('a', { ctrl: true });
            await pasteText(sqlScript);
            check('after choosing None (Normal Text), pasting SQL again leaves the document plain',
                (await documentType()) === 'Normal text file' && !(await keywordStyled()), await documentType());

            await trigger('IDM_FILE_NEW');
            await pasteText('Select a file from the list.\nThen press OK; that is all.\n');
            check('ordinary text pasted into a new document stays normal text',
                (await documentType()) === 'Normal text file' && (await text()).startsWith('Select a file'), await documentType());

            await trigger('IDM_FILE_NEW');
            await input.type('notes: ');
            await pasteText(sqlScript);
            check('SQL pasted into a document that already has text does not change its language',
                (await documentType()) === 'Normal text file' && (await text()).startsWith('notes: -- The rows'),
                `${await documentType()} ${JSON.stringify((await text()).slice(0, 30))}`);

            await trigger('IDM_FILE_NEW');
            await input.type('select * from t where id = 1;');
            await sleep(300);
            check('typing SQL, as opposed to pasting it, does not change the language either',
                (await documentType()) === 'Normal text file', await documentType());

            await trigger('IDM_FILE_NEW');
            await session.evaluate(`navigator.clipboard.writeText(${JSON.stringify(sqlScript)})`);
            await clickOn(`tool:${CMD.IDM_EDIT_PASTE}`);
            check('Paste from the toolbar recognises SQL as well',
                (await until(async () => (await documentType()) === 'Structured Query Language file')) === true
                && (await until(keywordStyled)) === true, await documentType());

            await trigger('IDM_FILE_CLOSEALL');
            for (let question = 0; question < 6; question++) {
                if (await until(async () => (await rect('dialogbutton:No')) !== null)) await clickOn('dialogbutton:No');
                else break;
            }
            check('closing those leaves one fresh document',
                (await until(async () => same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]))) === true,
                JSON.stringify(await tabs()));
        } else {
            note('clipboard and scrolling tests skipped (--no-clipboard)');
        }

        // Layout -----------------------------------------------------------------
        await reset();
        await input.type('short line');
        await screenshot('04-short-line-no-horizontal-scrollbar');
        const linesBefore = await sci('SCI_LINESONSCREEN');
        await setViewport(600, 400);
        const linesAfter = await sci('SCI_LINESONSCREEN');
        check('the editor follows the window size', linesAfter < linesBefore, `${linesBefore} -> ${linesAfter}`);
        const canvasRights = await session.evaluate(`[...document.querySelector('#qt-shadow-container')
            .shadowRoot.querySelectorAll('canvas')].map((canvas) => canvas.getBoundingClientRect().right)`);
        check('the status bar does not force the window wider than a narrow browser window',
            canvasRights.length > 0 && Math.max(...canvasRights) <= 600, JSON.stringify(canvasRights));
        const narrowPanels = (await session.evaluate('editorTest.statusBarPanels()')).slice(1);
        check('in a 600 pixel wide window every status bar text still shows in full',
            narrowPanels.length === 5 && narrowPanels.every((panel) => panel.width >= panel.neededWidth && panel.width > 0),
            JSON.stringify(narrowPanels));
        await screenshot('05-resized-600x400');

        // High-DPI: the same CSS position must hit the same text at any display scale.
        await setViewport(1000, 700);
        await reset();
        await input.type('Hello world');
        check('typing still works after resizing', (await text()) === 'Hello world', JSON.stringify(await text()));
        const cssPoint = await pointAt(8);

        // Browser zoom to 200% while the app is running: half the CSS size at twice the scale.
        await setViewport(500, 350, 2);
        await input.click(cssPoint.x, cssPoint.y, { count: 2 });
        check('after zooming the browser to 200% a double-click hits the right word',
            same(await selection(), [6, 11]), String(await selection()));
        await screenshot('06-browser-zoom-200');

        // Scale set before the app starts, as on a high-DPI screen.
        for (const scale of [2, 1.5, 1.25]) {
            await setViewport(1000, 700, scale);
            await loadApp();
            await input.type('Hello world');
            await input.click(cssPoint.x, cssPoint.y, { count: 2 });
            check(`started at ${scale}x display scale: typing works and a double-click hits the right word`,
                (await text()) === 'Hello world' && same(await selection(), [6, 11]),
                `${JSON.stringify(await text())} ${await selection()}`);
            await screenshot(`07-display-scale-${scale}x-from-start`);
        }
        await setViewport(1000, 700);

        // The page has been reloaded several times by now: saved macros are kept by the browser.
        check('saved macros are still there after the page was reloaded, and the deleted one stays deleted',
            same((await macroMenu()).slice(-2), ['Add an x\tCtrl+Alt+M', 'Modify Shortcut/Delete Macro...'])
            && !(await macroMenu()).some((item) => item.startsWith('Trim Trailing')), JSON.stringify(await macroMenu()));
        await reset();
        await input.press('m', { ctrl: true, alt: true });
        check('and still run by their shortcut', (await until(async () => (await text()) === 'x')) === true, JSON.stringify(await text()));
        check('with no macro recorded, a saved one can still be run many times', ...await macroStatesAre(true, false, false, true, false));
        await trigger('IDM_MACRO_RUNMULTIMACRODLG');
        await dialogOpen();
        await sleep(300);
        await input.type('3');
        await input.press('Enter');
        check('Run a Macro Multiple Times runs the saved macro', (await until(async () => (await text()) === 'xxxx')) === true, JSON.stringify(await text()));

        // New documents get the line endings of the system the browser runs on.
        // Chromium names the system in navigator.userAgentData; other browsers
        // only have navigator.platform, so that case hides the newer name.
        const userAgent = await session.evaluate('navigator.userAgent');
        const lineEndingsIn = async (legacyPlatform, platform) => {
            const hidden = platform ? null : await session.send('Page.addScriptToEvaluateOnNewDocument', {
                source: "Object.defineProperty(Navigator.prototype, 'userAgentData', { get: () => undefined });",
            });
            await session.send('Emulation.setUserAgentOverride', {
                userAgent, platform: legacyPlatform,
                ...(platform ? { userAgentMetadata: { platform, platformVersion: '', architecture: '', model: '', mobile: false } } : {}),
            });
            await loadApp();
            if (hidden) await session.send('Page.removeScriptToEvaluateOnNewDocument', { identifier: hidden.identifier });
            await input.type('a\nb');
            return text();
        };
        for (const [browserName, legacyPlatform, platform, expectedText, expectedName] of [
            ['Chrome on Windows', 'Win32', 'Windows', 'a\r\nb', 'Windows (CR LF)'],
            ['Chrome on Linux', 'Linux x86_64', 'Linux', 'a\nb', 'Unix (LF)'],
            ['Firefox on Windows', 'Win32', null, 'a\r\nb', 'Windows (CR LF)'],
            ['Safari on a Mac', 'MacIntel', null, 'a\nb', 'Unix (LF)'],
        ]) {
            const typedText = await lineEndingsIn(legacyPlatform, platform);
            check(`a new document in ${browserName} gets ${expectedName} line endings`,
                typedText === expectedText && (await until(async () => (await statusBar())[3] === expectedName)) === true,
                `${JSON.stringify(typedText)} ${JSON.stringify(await statusBar())}`);
        }
        await session.send('Emulation.setUserAgentOverride', { userAgent: '' });

        // A visit starts with a text about the app --------------------------------------------
        // Every load so far asked for an empty document; a plain visit gets the greeting.
        await loadApp('');
        const greeting = await text();
        const greetingLines = greeting.split(eol);
        check('a visit starts with forty lines about the app, in an unmodified "new 1"',
            greetingLines.length === 40 && greetingLines[0] === 'Welcome to RustPad++' && greeting.includes('inspired by Notepad++')
            && greeting.includes('Thank you') && same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }])
            && (await caret()) === 0,
            `${greetingLines.length} lines ${JSON.stringify(greeting.slice(0, 60))} ${JSON.stringify(await tabs())}`);
        check('it is normal text with the system\'s line endings, and the status bar counts its lines',
            (await statusBar())[0] === 'Normal text file' && (await statusBar())[1].includes('lines: 40') && (await statusBar())[3] === eolName
            && (await unsavedWarning()) === false, JSON.stringify(await statusBar()));
        await screenshot('18-welcome');

        await input.press('z', { ctrl: true });
        await input.type('x');
        const typedInto = (await text()) === `x${greeting}` && (await until(async () => (await tabs()).tabs[0].modified)) === true;
        await input.press('z', { ctrl: true });
        await input.press('z', { ctrl: true });
        check('the greeting is not an edit: Undo leaves it, and undoing what was typed into it leaves the document unmodified',
            typedInto && (await text()) === greeting && (await until(async () => (await tabs()).tabs[0].modified === false)) === true,
            `${typedInto} ${JSON.stringify((await text()).slice(0, 30))} ${JSON.stringify(await tabs())}`);

        await installFilePickers();
        await putFile('first.txt', utf8('from a file\n'));
        await openFiles('first.txt');
        check('the first file that is opened takes the place of the greeting',
            (await until(async () => same((await tabs()).tabs, [{ file: true, modified: false, title: 'first.txt' }]))) === true
            && (await text()) === 'from a file\n', `${JSON.stringify(await tabs())} ${JSON.stringify((await text()).slice(0, 30))}`);

        await loadApp('');
        await input.press('a', { ctrl: true });
        await session.evaluate(`navigator.clipboard.writeText(${JSON.stringify('-- The rows to move\nSELECT s.Id, s.Dato\nFROM avdekl.Statuser s\nWHERE s.IsDeleted = 0;\n')})`);
        await input.press('v', { ctrl: true }, ['paste']);
        check('SQL pasted over the whole greeting is recognised, as it is in an empty document',
            (await until(async () => (await documentType()) === 'Structured Query Language file')) === true
            && (await text()).startsWith('-- The rows to move'), `${await documentType()} ${JSON.stringify((await text()).slice(0, 30))}`);

        await loadApp();
        check('with "?welcome=0" in the address a visit starts with an empty document',
            (await text()) === '' && same((await tabs()).tabs, [{ file: false, modified: false, title: 'new 1' }]), JSON.stringify(await text()));

        check('no errors in the browser console', session.consoleErrors.length === 0, session.consoleErrors.slice(0, 3).join(' | '));
        for (const warning of [...new Set(session.consoleWarnings)].slice(0, 10)) note(`console warning: ${warning}`);
    } finally {
        await browser.close();
        server.close();
    }

    const failed = results.filter((result) => !result.passed).length;
    console.log(`\n${results.length - failed} passed, ${failed} failed. Screenshots: ${outDir}`);
    process.exitCode = failed ? 1 : 0;
}

export { Session, launchChrome, makeInput, startServer, loadScintillaConstants, sleep };

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    main().catch((error) => {
        console.error(`ERROR ${error.message}`);
        process.exitCode = 2;
    });
}
