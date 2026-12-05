// End-to-end tests: serve build/wasm, open it in headless Chrome and drive the
// editor with real keyboard and mouse input over the DevTools Protocol.
//
// Needs Node 22+ (built-in WebSocket) and an installed Chrome; no npm packages.
// The app must be built with EDITOR_TEST_HOOKS=ON (the default), which exposes
// `editorTest.text()` and `editorTest.send()` to read the editor's state.
//
//   node tests/e2e/run.mjs [--build-dir build/wasm] [--chrome <path>] [--no-clipboard]
//
// Screenshots are written to tests/e2e/out/.

import { spawn } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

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
        const name = decodeURIComponent(new URL(request.url, 'http://localhost').pathname).replace(/^\/+/, '');
        const file = path.join(buildDir, name);
        if (!file.startsWith(buildDir) || !existsSync(file)) {
            response.writeHead(404).end();
            return;
        }
        response.writeHead(200, { 'Content-Type': MIME[path.extname(file)] ?? 'application/octet-stream' });
        response.end(await readFile(file));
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
    sessionId;
    consoleErrors = [];
    consoleWarnings = [];

    constructor(socket) {
        this.#socket = socket;
        socket.addEventListener('message', (event) => {
            const message = JSON.parse(event.data);
            if (message.id) {
                const call = this.#pending.get(message.id);
                this.#pending.delete(message.id);
                if (message.error) call.reject(new Error(`${call.method}: ${message.error.message}`));
                else call.resolve(message.result);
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

    async evaluate(expression) {
        const { result, exceptionDetails } = await this.send('Runtime.evaluate', {
            expression, returnByValue: true, awaitPromise: true,
        });
        if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
        return result.value;
    }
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

    async function wheel(x, y, deltaY) {
        await mouse('mouseWheel', x, y, { deltaX: 0, deltaY });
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

async function main() {
    if (!existsSync(path.join(buildDir, 'editor.wasm'))) throw new Error(`No build found in ${buildDir}`);
    const SCI = loadScintillaConstants();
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

        await setViewport(1000, 700);
        await session.send('Page.navigate', { url: `${origin}/editor.html` });
        let ready = false;
        for (let attempt = 0; attempt < 300 && !ready; attempt++) {
            await sleep(200);
            ready = await session.evaluate("typeof globalThis.editorTest === 'object'").catch(() => false);
        }
        check('app starts and exposes the test hooks', ready);
        if (!ready) throw new Error('app did not start');
        await sleep(500);

        const input = makeInput(session);
        const sci = (message, wParam = 0, lParam = 0) =>
            session.evaluate(`editorTest.send(${SCI[message]}, ${wParam}, ${lParam})`);
        const text = () => session.evaluate('editorTest.text()');
        const selection = async () => [await sci('SCI_GETSELECTIONSTART'), await sci('SCI_GETSELECTIONEND')];
        const caret = () => sci('SCI_GETCURRENTPOS');
        const reset = async () => {
            await sci('SCI_CLEARALL');
            await sci('SCI_EMPTYUNDOBUFFER');
        };
        // Page coordinates of the middle of the character cell that starts at `position`.
        const pointAt = async (position, offsetX = 1) => ({
            x: (await sci('SCI_POINTXFROMPOSITION', 0, position)) + offsetX,
            y: (await sci('SCI_POINTYFROMPOSITION', 0, position)) + (await sci('SCI_TEXTHEIGHT')) / 2,
        });
        const same = (actual, expected) => JSON.stringify(actual) === JSON.stringify(expected);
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

        await checkStatusBar('empty document', 'length: 0    lines: 1', 'Ln: 1    Col: 1    Pos: 1');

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
        await checkStatusBar('everything selected', `length: ${typedBytes}    lines: 2`, 'Ln: 1    Col: 1    Sel: 19 | 2');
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
        await input.press('ArrowRight', { ctrl: true });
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
        const browserDefaultCancelled = async (key, mods) => {
            await input.press(key, mods);
            await sleep(50);
            return session.evaluate('globalThis.lastKeyDefaultCancelled');
        };
        await reset();
        await input.type('abc');
        const duplicateCancelled = await browserDefaultCancelled('d', { ctrl: true });
        check('Ctrl+D duplicates the line without opening the browser bookmark dialog',
            (await text()) === `abc${eol}abc` && duplicateCancelled === true,
            `${JSON.stringify(await text())}, default cancelled: ${duplicateCancelled}`);
        check('Ctrl+L (cut line) does not jump to the browser address bar',
            (await browserDefaultCancelled('l', { ctrl: true })) === true);
        check('Ctrl+S, which the editor does not use yet, is left to the browser',
            (await browserDefaultCancelled('s', { ctrl: true })) === false);
        check('plain typing is left to the browser input handling',
            (await browserDefaultCancelled('x', {})) === false);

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
        const windowRight = await session.evaluate(`Math.max(...[...document.querySelector('#qt-shadow-container')
            .shadowRoot.querySelectorAll('canvas')].map((canvas) => canvas.getBoundingClientRect().right))`);
        check('the status bar does not force the window wider than a narrow browser window', windowRight <= 600, String(windowRight));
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
            await session.send('Page.navigate', { url: `${origin}/editor.html` });
            let reloaded = false;
            for (let attempt = 0; attempt < 300 && !reloaded; attempt++) {
                await sleep(200);
                reloaded = await session.evaluate("typeof globalThis.editorTest === 'object'").catch(() => false);
            }
            await sleep(500);
            await input.type('Hello world');
            await input.click(cssPoint.x, cssPoint.y, { count: 2 });
            check(`started at ${scale}x display scale: typing works and a double-click hits the right word`,
                (await text()) === 'Hello world' && same(await selection(), [6, 11]),
                `${JSON.stringify(await text())} ${await selection()}`);
            await screenshot(`07-display-scale-${scale}x-from-start`);
        }
        await setViewport(1000, 700);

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
