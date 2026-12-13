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
    try {
      await page.waitForFunction((values) => {
        const state = globalThis.__novelteaProfileWitness.snapshot().progression;
        if (state && Object.entries(values).some(([key, value]) => state.properties[key] > value))
          throw new Error('Unexpected Profile progression: ' + JSON.stringify(state.properties));
        return state && Object.entries(values).every(([key, value]) => state.properties[key] === value);
      }, expected, { timeout: Math.min(timeoutMs, 15000) });
    } catch (error) {
      const state = await snapshot();
      throw new Error('Expected Profile progression ' + JSON.stringify(expected) +
        ', observed ' + JSON.stringify(state.progression), { cause: error });
    }
  };
  const awaitOutbound = async (expected, needsSave) => {
    const result = await page.waitForFunction(({ expected, needsSave }) => {
      const witness = globalThis.__novelteaProfileWitness;
      const records = witness.acknowledgements;
      const failure = records.find(({ error }) => error);
      if (failure) throw new Error('Outbound IDBFS acknowledgement failed: ' + failure.error);
      const current = witness.snapshot();
      // An earlier outbound callback may complete after a later save has
      // replaced the slot. Wait for acknowledgement of the *current* bytes,
      // and return that snapshot in the same browser turn. The reload below
      // independently proves that these bytes were actually persisted.
      const acknowledged = records.some(({ submitted, error }) =>
        !error && submitted.progression?.unlocked.includes('ending') &&
        Object.entries(expected).every(([key, value]) => submitted.progression.properties[key] === value) &&
        (!needsSave || (current.quicksave?.length > 0 &&
          submitted.quicksave?.length === current.quicksave.length &&
          submitted.quicksave.every((byte, index) => byte === current.quicksave[index]))));
      if (!acknowledged) return false;
      return { records, current };
    },
    { expected, needsSave }, { timeout: timeoutMs });
    const { records, current } = await result.jsonValue();
    await result.dispose();
    assert(records.every((record) => !record.error), 'An outbound IDBFS sync failed');
    return { records, current };
  };
  const assertRegistry = (state) => {
    assert.equal(state.registry?.schemaVersion, 1);
    assert.equal(state.registry.activeProfileId, 'default');
    assert.equal(state.progression?.schemaVersion, 1);
    assert.equal(state.settings?.schemaVersion, 1);
  };
  const startViaTitle = async (expected) => {
    // Locate the first stock title action in the actual rendered frame.
    // Title height changes with the project name and UI scaling; a fixed
    // coordinate can silently hit Load or empty space instead of Start.
    await page.waitForTimeout(1500);
    const image = (await page.screenshot()).toString('base64');
    const button = await page.evaluate(async (encoded) => {
      const bitmap = await createImageBitmap(
        await (await fetch('data:image/png;base64,' + encoded)).blob());
      const canvas = document.createElement('canvas');
      canvas.width = bitmap.width;
      canvas.height = bitmap.height;
      const context = canvas.getContext('2d');
      context.drawImage(bitmap, 0, 0);
      const { data } = context.getImageData(0, 0, canvas.width, canvas.height);
      const { width, height } = canvas;
      const colors = [[36, 51, 60], [47, 70, 82], [27, 39, 46]];
      const runs = [];
      for (let y = 0; y < height; y++) {
        let matching = 0;
        for (let x = Math.floor(width * 0.35); x < width * 0.65; x++) {
          const offset = (y * width + x) * 4;
          if (colors.some((rgb) => rgb.every((value, i) => Math.abs(data[offset + i] - value) <= 6)))
            matching++;
        }
        if (matching < width * 0.055) continue;
        const last = runs.at(-1);
        if (last && last.end === y - 1) last.end = y;
        else runs.push({ start: y, end: y });
      }
      const first = runs.find((run) => run.end - run.start >= 6);
      bitmap.close();
      return first ? { x: width / 2, y: (first.start + first.end) / 2, runs }
        : { runs };
    }, image);
    assert(Number.isFinite(button.y), 'No stock title Start button found: ' + JSON.stringify(button));
    console.log('[web-player-profile-witness] title button: ' + JSON.stringify(button));
    await page.locator('#canvas').focus();
    await page.mouse.move(button.x, button.y);
    await page.waitForTimeout(150);
    await page.mouse.click(button.x, button.y, { delay: 150 });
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
  console.log('[web-player-profile-witness] fresh default Profile admitted');
  await startViaTitle({ starts: 1, visits: 0, resumes: 0 });
  await page.keyboard.press('Space');
  await awaitProgression({ starts: 1, visits: 1, resumes: 0 });
  assert((await snapshot()).progression.unlocked.includes('ending'));
  await page.waitForTimeout(1000);
  await page.keyboard.press('F5');
  const { records: firstAcks, current: saved } =
    await awaitOutbound({ starts: 1, visits: 1, resumes: 0 }, true);
  assert(saved.quicksave?.length > 0);
  assert(firstAcks.some(({ submitted, error }) =>
    !error && submitted.quicksave?.length === saved.quicksave.length &&
    submitted.quicksave.every((byte, index) => byte === saved.quicksave[index])),
  'No successful outbound acknowledgement covered the exact Quicksave bytes');
  console.log('[web-player-profile-witness] outbound unlock and Quicksave acknowledged');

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
  console.log('[web-player-profile-witness] normal reload restored Profile and Quicksave bytes');

  // Start a new session on the first line, then use the normal Quicksave
  // binding. Continuing from the restored second line increments resumes,
  // not visits. This distinguishes actual runtime load from mere file presence.
  await startViaTitle({ starts: 2, visits: 1, resumes: 0 });
  await page.keyboard.press('F9');
  await page.waitForTimeout(1500);
  await page.keyboard.press('Space');
  await awaitProgression({ starts: 2, visits: 1, resumes: 1 });
  const { records: secondAcks, current: final } =
    await awaitOutbound({ starts: 2, visits: 1, resumes: 1 }, true);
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
