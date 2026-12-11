// W6 browser integration witness. Observe real IDBFS acknowledgements and
// drive only ordinary player inputs; never write to the player's storage.
import assert from 'node:assert/strict';

export async function certifyProfilePersistence(page, { waitForStartup, timeoutMs }) {
  const installObserver = async () => {
    await page.evaluate(() => {
      const { FS, novelteaPersistentStorageMount: mount } = globalThis.Module;
      if (!FS || !mount) throw new Error('Player persistent filesystem is not mounted');
      const profile = mount + '/profiles/default';
      const read = (path, json = false) => {
        if (!FS.analyzePath(path).exists) return null;
        return json ? JSON.parse(FS.readFile(path, { encoding: 'utf8' }))
          : Array.from(FS.readFile(path));
      };
      const snapshot = () => ({
        registry: read(mount + '/profiles.json', true),
        progression: read(profile + '/profile.json', true),
        settings: read(profile + '/settings.json', true),
        quicksave: read(profile + '/saves/quicksave.ntsav'),
      });
      const acknowledgements = [];
      const original = FS.syncfs;
      FS.syncfs = function(populate, callback) {
        if (populate !== false || typeof callback !== 'function')
          return original.apply(this, arguments);
        // Snapshot at submission, not completion: later writes must not be
        // mistaken for bytes covered by the earlier successful callback.
        const submitted = snapshot();
        return original.call(this, populate, (error) => {
          acknowledgements.push({ submitted, error: error ? String(error) : null });
          callback(error);
        });
      };
      globalThis.__novelteaProfileWitness = { snapshot, acknowledgements };
    });
  };
  const snapshot = () => page.evaluate(() => globalThis.__novelteaProfileWitness.snapshot());
  const awaitProgression = async (expected) => {
    await page.waitForFunction((values) => {
      const state = globalThis.__novelteaProfileWitness.snapshot().progression;
      if (state && Object.entries(values).some(([key, value]) => state.properties[key] > value))
        throw new Error('Unexpected Profile progression: ' + JSON.stringify(state.properties));
      return state && Object.entries(values).every(([key, value]) => state.properties[key] === value);
    }, expected, { timeout: timeoutMs });
  };
  const awaitOutbound = async (expected, needsSave) => {
    await page.waitForFunction(({ expected, needsSave }) => {
      const records = globalThis.__novelteaProfileWitness.acknowledgements;
      const failure = records.find(({ error }) => error);
      if (failure) throw new Error('Outbound IDBFS acknowledgement failed: ' + failure.error);
      return records.some(({ submitted, error }) =>
        !error && submitted.progression?.unlocked.includes('ending') &&
        Object.entries(expected).every(([key, value]) => submitted.progression.properties[key] === value) &&
        (!needsSave || submitted.quicksave?.length > 0));
    },
    { expected, needsSave }, { timeout: timeoutMs });
    const records = await page.evaluate(() => globalThis.__novelteaProfileWitness.acknowledgements);
    assert(records.every((record) => !record.error), 'An outbound IDBFS sync failed');
    return records;
  };
  const assertRegistry = (state) => {
    assert.equal(state.registry?.schemaVersion, 1);
    assert.equal(state.registry.activeProfileId, 'default');
    assert.equal(state.progression?.schemaVersion, 1);
    assert.equal(state.settings?.schemaVersion, 1);
  };
  const startViaTitle = async (expected) => {
    // Same stock title layout/viewport as web-player-package-smoke's video
    // path. The authored start counter is an admission oracle for the click.
    await page.waitForTimeout(1500);
    await page.mouse.click(480, 248);
    await awaitProgression(expected);
    await page.locator('#canvas').focus();
    // Short fixture lines fit one page and finish at the default reveal speed.
    await page.waitForTimeout(1000);
  };

  await installObserver();
  const initial = await snapshot();
  assertRegistry(initial);
  assert.deepEqual(initial.progression.unlocked, []);
  assert.equal(initial.quicksave, null, 'Fresh browser already has a Quicksave');
  await startViaTitle({ starts: 1, visits: 0, resumes: 0 });
  await page.keyboard.press('Space');
  await awaitProgression({ starts: 1, visits: 1, resumes: 0 });
  assert((await snapshot()).progression.unlocked.includes('ending'));
  await page.waitForTimeout(1000);
  await page.keyboard.press('F5');
  const firstAcks = await awaitOutbound({ starts: 1, visits: 1, resumes: 0 }, true);
  const saved = await snapshot();
  assert(saved.quicksave?.length > 0);
  assert(firstAcks.some(({ submitted, error }) =>
    !error && submitted.quicksave?.length === saved.quicksave.length &&
    submitted.quicksave.every((byte, index) => byte === saved.quicksave[index])),
  'No successful outbound acknowledgement covered the exact Quicksave bytes');

  // A normal same-origin page reload recreates the runtime and mounts IDBFS
  // afresh. No test-side flush, storage seeding, or direct runtime dispatch.
  await page.reload({ waitUntil: 'load' });
  await waitForStartup();
  await installObserver();
  const reloaded = await snapshot();
  assertRegistry(reloaded);
  assert.deepEqual(reloaded.progression, saved.progression);
  assert.deepEqual(reloaded.quicksave, saved.quicksave);
  assert(reloaded.progression.unlocked.includes('ending'));

  // Start a new session on the first line, then use the normal Quicksave
  // binding. Continuing from the restored second line increments resumes,
  // not visits. This distinguishes actual runtime load from mere file presence.
  await startViaTitle({ starts: 2, visits: 1, resumes: 0 });
  await page.keyboard.press('F9');
  await page.waitForTimeout(1500);
  await page.keyboard.press('Space');
  await awaitProgression({ starts: 2, visits: 1, resumes: 1 });
  const secondAcks = await awaitOutbound({ starts: 2, visits: 1, resumes: 1 }, true);
  const final = await snapshot();
  assertRegistry(final);
  assert(final.progression.unlocked.includes('ending'));
  assert.deepEqual(final.quicksave, saved.quicksave);
  return {
    profile: final.registry.activeProfileId,
    progression: final.progression.properties,
    unlocked: final.progression.unlocked,
    quicksaveBytes: saved.quicksave.length,
    outboundAcknowledgements: [firstAcks.length, secondAcks.length],
  };
}
