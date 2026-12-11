import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import test from 'node:test';
import vm from 'node:vm';

const source = await readFile(new URL('../../web/persistent_fs.js', import.meta.url), 'utf8');

function harness() {
  const pending = [];
  const timers = [];
  const diagnostics = [];
  const library = {};
  const context = vm.createContext({
    LibraryManager: { library },
    mergeInto: Object.assign,
    FS: {
      syncfs(populate, callback) {
        assert.equal(populate, false);
        pending.push(callback);
      },
    },
    setTimeout(callback) { timers.push(callback); },
    console: { error(...args) { diagnostics.push(args); } },
  });
  vm.runInContext(source, context);
  context.NovelTeaPersistentSync = library.$NovelTeaPersistentSync;
  return {
    mark: library.noveltea_web_mark_persistent_fs_dirty,
    flush: library.noveltea_web_sync_persistent_fs,
    status: library.noveltea_web_persistent_fs_status,
    pending, diagnostics, timers,
    runTimers() { while (timers.length) timers.shift()(); },
    complete(error = null) { pending.shift()(error); },
    context,
  };
}

test('persistent writes coalesce before outbound synchronization', () => {
  const h = harness();
  assert.equal(h.status(), 0);
  h.mark();
  h.mark();
  h.mark();
  assert.equal(h.status(), 1);
  assert.equal(h.pending.length, 0);
  assert.equal(h.timers.length, 1);
  h.runTimers();
  assert.equal(h.pending.length, 1);
  h.complete();
  assert.equal(h.status(), 0);
  assert.equal(h.diagnostics.length, 0);
});

test('writes during synchronization are retained until a second acknowledgement', () => {
  const h = harness();
  h.mark();
  h.runTimers();
  h.mark();
  h.mark();
  h.flush();
  assert.equal(h.pending.length, 1);
  h.complete();
  assert.equal(h.status(), 1);
  h.runTimers();
  assert.equal(h.pending.length, 1);
  h.complete();
  assert.equal(h.status(), 0);
});

test('failed outbound sync reports structured diagnostic and retries on next write', () => {
  const h = harness();
  h.mark();
  h.runTimers();
  h.complete(new Error('quota exceeded'));
  assert.equal(h.status(), -1);
  assert.equal(h.diagnostics[0][1].code, 'player.web_storage_sync_failed');
  assert.match(h.diagnostics[0][1].message, /quota exceeded/);
  assert.equal(h.diagnostics[0][1].durableGeneration, 0);
  assert.equal(h.timers.length, 0);
  h.mark();
  h.runTimers();
  assert.equal(h.pending.length, 1);
  assert.equal(h.status(), -1);
  h.complete();
  assert.equal(h.status(), 0);
});

test('a failed in-flight batch does not discard subsequent writes', () => {
  const h = harness();
  h.mark();
  h.runTimers();
  h.mark();
  h.complete(new Error('temporary failure'));
  h.runTimers();
  assert.equal(h.pending.length, 1);
  h.complete();
  assert.equal(h.status(), 0);
});

test('synchronous FS exceptions are acknowledged without escaping into WASM', () => {
  const h = harness();
  h.context.FS.syncfs = () => { throw new Error('storage unavailable'); };
  h.flush();
  assert.equal(h.status(), -1);
  h.runTimers();
  assert.equal(h.diagnostics.length, 1);
  assert.equal(h.timers.length, 0);
});

test('explicit flush retries dirty data even without additional mutations', () => {
  const h = harness();
  h.mark();
  h.runTimers();
  h.complete(new Error('temporary failure'));
  assert.equal(h.status(), -1);
  h.flush();
  assert.equal(h.pending.length, 1);
  h.complete();
  assert.equal(h.status(), 0);
});
