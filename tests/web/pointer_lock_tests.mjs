import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';
import vm from 'node:vm';

// Emscripten expands this macro when it links the library.
const source = (await readFile(new URL('../../web/pointer_lock.js', import.meta.url), 'utf8'))
  .replace(/\{\{\{ makeDynCall\(.*?\) \}\}\}/u, 'notify');
const [RELEASED, PENDING, ACTIVE, REFUSED, LOST] = [0, 1, 2, 3, 4];

function harness({ promises = true, activation = true } = {}) {
  const listeners = new Map();
  const target = () => ({
    addEventListener(type, listener) { listeners.set(type, listener); },
    removeEventListener(type, listener) {
      if (listeners.get(type) === listener) listeners.delete(type);
    },
  });
  const requests = [];
  const notices = [];
  const canvas = {
    requestPointerLock() {
      const request = {};
      requests.push(request);
      if (!promises) return undefined;
      return new Promise((resolve, reject) => Object.assign(request, { resolve, reject }));
    },
  };
  const document = {
    ...target(),
    pointerLockElement: null,
    exits: 0,
    exitPointerLock() { document.exits++; },
    querySelector: () => canvas,
  };
  const navigator = activation ? { userActivation: { isActive: false } } : {};
  const library = {};
  const context = vm.createContext({
    addToLibrary: (entries) => Object.assign(library, entries),
    document, navigator, window: target(),
    UTF8ToString: (value) => value,
    notify: (locked) => notices.push(locked),
  });
  vm.runInContext(source, context);
  context.NTPointerLock = library.$NTPointerLock;
  const fire = (type, event = {}) => {
    const sent = { timeStamp: 0, repeat: false, stopped: false, preventDefault() {},
      stopImmediatePropagation() { sent.stopped = true; }, ...event };
    listeners.get(type)?.(sent);
    return sent.stopped;
  };
  return {
    canvas, document, listeners, requests, notices, fire,
    request: () => library.noveltea_web_pointer_lock_request('#canvas', 1, 0),
    release: library.noveltea_web_pointer_lock_release,
    detach: library.noveltea_web_pointer_lock_detach,
    status: library.noveltea_web_pointer_lock_status,
    gesture(type = 'pointerdown', event = { pointerType: 'mouse', target: canvas }) {
      if (activation) navigator.userActivation.isActive = true;
      fire(type, event);
      if (activation) navigator.userActivation.isActive = false;
    },
    activate(active) { navigator.userActivation.isActive = active; },
    browser(locked, timeStamp = 0) {
      document.pointerLockElement = locked ? canvas : null;
      fire('pointerlockchange', { timeStamp });
    },
    async refuse(index = requests.length - 1) {
      if (promises) requests[index].reject(new Error('refused'));
      fire('pointerlockerror');
      await new Promise(setImmediate);
    },
  };
}

test('a request uses the active gesture or arms only the next eligible one', () => {
  const now = harness();
  now.activate(true);
  now.request();
  assert.equal(now.requests.length, 1);

  const h = harness();
  h.request();
  assert.equal(h.requests.length, 0);
  h.gesture('pointerdown', { pointerType: 'mouse', target: {} });
  h.gesture('pointerdown', { pointerType: 'touch', target: h.canvas });
  h.gesture('keydown', { key: 'Escape' });
  h.gesture('keydown', { key: 'w', repeat: true });
  h.fire('keydown', { key: 'Shift' }); // No activation from this key.
  assert.equal(h.requests.length, 0);
  assert.equal(h.status(), PENDING);
  h.gesture('keydown', { key: 'w' });
  h.gesture();
  assert.equal(h.requests.length, 1);
  h.browser(true);
  assert.equal(h.status(), ACTIVE);
  assert.deepEqual(h.notices, [1]);

  const withdrawn = harness();
  withdrawn.request();
  withdrawn.release();
  withdrawn.gesture();
  assert.equal(withdrawn.requests.length, 0);
});

for (const promises of [true, false]) {
  test(`a refusal is final until a new request (promises: ${promises})`, async () => {
    const h = harness({ promises, activation: promises });
    h.request();
    h.gesture();
    await h.refuse();
    assert.equal(h.status(), REFUSED);
    h.gesture();
    assert.equal(h.requests.length, 1);
    h.request();
    h.gesture();
    h.browser(true);
    assert.equal(h.requests.length, 2);
    assert.equal(h.status(), ACTIVE);
  });
}

test('a stale answer never reaches the next owner', async () => {
  const h = harness();
  h.request();
  h.gesture();
  h.release();
  h.request();
  h.gesture(); // The first request is still unanswered.
  assert.equal(h.requests.length, 1);
  h.browser(true);
  assert.equal(h.status(), PENDING);
  assert.equal(h.document.exits, 1);
  h.browser(false);
  assert.equal(h.status(), PENDING);
  h.gesture();
  assert.equal(h.requests.length, 2);

  h.release();
  h.request();
  await h.refuse();
  assert.equal(h.status(), PENDING);
  h.activate(true);
  h.release();
  h.request();
  assert.equal(h.requests.length, 3);

  // Nobody wants this one any more.
  h.release();
  h.browser(true);
  assert.equal(h.document.exits, 2);
  h.browser(false);
  assert.equal(h.status(), RELEASED);
  assert.equal(h.requests.length, 3);
});

test('a release waits for the browser before another request starts', () => {
  const h = harness();
  h.request();
  h.gesture();
  h.browser(true);
  h.release();
  h.request();
  h.gesture();
  assert.equal(h.requests.length, 1);
  h.browser(false);
  assert.equal(h.status(), PENDING);
  h.gesture();
  assert.equal(h.requests.length, 2);
  assert.deepEqual(h.notices, [1, 0]);
});

test('a browser unlock is reported once and never reacquired', () => {
  const h = harness();
  h.request();
  h.gesture();
  h.browser(true);
  h.browser(false);
  assert.equal(h.status(), LOST);
  h.gesture();
  assert.equal(h.requests.length, 1);
  assert.equal(h.document.exits, 0);

  const brief = harness(); // Taken away before the first notice.
  brief.request();
  brief.gesture();
  brief.browser(false);
  assert.equal(brief.status(), REFUSED);
});

test('only the Escape press that unlocked is hidden from the game', () => {
  const lose = () => {
    const h = harness();
    h.request();
    h.gesture();
    h.browser(true);
    h.browser(false, 1000);
    return h;
  };
  const key = 'Escape';
  const late = lose(); // The browser delivers the press after the notice.
  assert.equal(late.fire('keydown', { key, timeStamp: 999 }), true);
  assert.equal(late.fire('keydown', { key, timeStamp: 1500, repeat: true }), true);
  assert.equal(late.fire('keyup', { key, timeStamp: 1600 }), true);
  assert.equal(late.fire('keydown', { key, timeStamp: 1650 }), false);

  const held = lose(); // The browser keeps the press but delivers its repeats.
  assert.equal(held.fire('keydown', { key, timeStamp: 1500, repeat: true }), true);
  assert.equal(held.fire('keyup', { key, timeStamp: 1600 }), true);

  const silent = lose(); // The browser keeps the whole press.
  assert.equal(silent.fire('keydown', { key, timeStamp: 1400 }), false);
  assert.equal(silent.fire('keydown', { key, timeStamp: 1900, repeat: true }), false);

  const blurred = lose();
  blurred.fire('blur');
  assert.equal(blurred.fire('keydown', { key, timeStamp: 1001 }), false);
});

test('detach leaves no lock or listener behind', () => {
  const h = harness();
  h.request();
  h.gesture();
  h.browser(true);
  h.detach();
  assert.equal(h.document.exits, 1);
  assert.equal(h.status(), RELEASED);
  assert.equal(h.listeners.size, 0);
});
