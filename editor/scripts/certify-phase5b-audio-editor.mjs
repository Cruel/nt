/** V1 real Electron interaction and native Save/reopen smoke for #775.
 * Run with xvfb-run -a node editor/scripts/certify-phase5b-audio-editor.mjs
 * after building the editor and native authoring addon. */
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { spawnSync } from 'node:child_process';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { _electron as electron } from 'playwright';

await import('./native-schema/register-typescript.mjs');
const editor = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repository = path.dirname(editor);
const appRoot = process.env.NOVELTEA_EDITOR_SMOKE_ROOT ?? editor;
const addon =
  process.env.NOVELTEA_AUTHORING_NODE_ADDON ??
  path.join(repository, 'build/native-authoring-host/noveltea-authoring-node.node');
const cli = process.env.NOVELTEA_CLI ?? path.join(repository, 'build/cli/linux/noveltea');
const { encodeSparseRecordYaml, decodeSparseRecordYaml } =
  await import('../src/shared/project-workspace/sparse-record-yaml-source.ts');
const { authoringRecordSchemas } =
  await import('../src/shared/project-schema/authoring-records.ts');
const { defaultSceneData, defaultSceneStep, sceneAssetRef } =
  await import('../src/shared/project-schema/authoring-scenes.ts');
const { defaultDialogueData } = await import('../src/shared/project-schema/authoring-dialogues.ts');
const { defaultStageData } = await import('../src/shared/project-schema/authoring-spatial.ts');
const { defaultTestData, defaultTestExpectation } =
  await import('../src/shared/project-schema/authoring-tests.ts');
const temp = await mkdtemp(path.join(os.tmpdir(), 'noveltea-phase5b-editor-'));
let app;
let page;
const id = 'phase5b-smoke';
const ref = sceneAssetRef('radio');
const target = { kind: 'instance', instanceId: 'radio', instanceOwner: 'session' };
const filter = {
  action: 'upsert',
  target,
  filterKind: 'low-pass',
  params: { cutoffHz: 400, order: 4, wet: 1 },
  fadeMs: 250,
};
const scene = defaultSceneData('Smoke Scene');
scene.events = [
  { ...defaultSceneStep('audio-filter', 'Radio Filter'), ...filter, id: 'filter' },
  {
    ...defaultSceneStep('audio-cue', 'Radio Loop'),
    id: 'loop',
    asset: ref,
    purpose: 'ambience',
    owner: 'runtime-session',
    lifetime: 'desired-loop',
    instanceId: 'radio',
    causality: 'causal',
    skipBehavior: 'stop',
    loopRange: { startMs: 0, endMs: 1000 },
  },
];
const dialogue = defaultDialogueData('Smoke Dialogue');
dialogue.blocks[0].segments[0].cues = [
  { id: 'filter', kind: 'audio-filter', position: { offset: 0, order: 0 }, ...filter },
  {
    id: 'voice',
    kind: 'voice',
    position: { offset: 0, order: 1 },
    asset: ref,
    pausePolicy: 'gameplay',
    gain: 1,
    pan: 0,
    waitForCompletion: false,
    skipBehavior: 'stop',
  },
];
const stage = defaultStageData();
stage.nodes.push({
  id: 'speaker-node',
  transform: { position: [1, 2, 0] },
  reactiveDrivers: [{ type: 'speech-reactive', property: 'position', amplitude: [0, 0, 0] }],
});
const test = defaultTestData('Smoke Test');
test.finalExpectations = [
  {
    ...defaultTestExpectation('expect-audio-filter'),
    id: 'filter',
    audioFilter: {
      target: { kind: 'instance', instanceOwner: { kind: 'session' }, instanceId: 'radio' },
      filterKind: 'low-pass',
      absent: false,
      cutoffHz: 400,
      order: 4,
      wet: 1,
      declaringOwner: { kind: 'session' },
    },
  },
  {
    ...defaultTestExpectation('expect-desired-audio'),
    id: 'loop',
    desiredAudio: {
      instanceOwner: { kind: 'session' },
      instanceId: 'radio',
      absent: false,
      asset: 'radio',
      purpose: 'ambience',
      loopRange: { startMs: 0, endMs: 1000 },
    },
  },
];

const toolbar = (detail) =>
  page.evaluate(
    (value) =>
      window.dispatchEvent(
        new CustomEvent('noveltea-workspace-toolbar-command', { detail: value }),
      ),
    detail,
  );
const wait = async (predicate, description) => {
  for (let i = 0; i < 150; i++) {
    if (await predicate()) return;
    await new Promise((resolve) => setTimeout(resolve, 100));
  }
  throw new Error('Timed out: ' + description);
};
const edit = async (input, value) => {
  await input.fill(String(value));
  await input.press('Tab');
  // Durable Stage inputs display their raw draft before the native command
  // acknowledges it, and stay disabled while that acknowledgement is pending.
  await wait(
    async () => (await input.isEnabled()) && (await input.inputValue()) === String(value),
    'edit ' + value,
  );
};
const undoRedo = async (input, before, after) => {
  await toolbar('undo');
  await wait(() => input.inputValue().then((raw) => raw === String(before)), 'Undo ' + before);
  await toolbar('redo');
  await wait(() => input.inputValue().then((raw) => raw === String(after)), 'Redo ' + after);
};
const openRecord = async (category, label) => {
  const explorer = page.locator('[data-explorer-node-id]');
  const collection = explorer
    .filter({ hasText: new RegExp('^' + category + '(?:\\s*\\d+)?$') })
    .first();
  await collection.waitFor();
  if (category === 'Tests') {
    await collection.click();
    await page.getByRole('button', { name: 'Open', exact: true }).click();
    return;
  }
  const item = explorer.filter({ hasText: new RegExp('^' + label + '$') }).first();
  if (!(await item.isVisible())) await collection.click();
  await item.click();
};

try {
  app = await electron.launch({
    executablePath: path.join(appRoot, 'node_modules/electron/dist/electron'),
    args: [
      path.join(appRoot, 'dist-electron/main/main.cjs'),
      '--no-sandbox',
      '--disable-gpu',
      '--certify-native-authoring-lifecycle',
    ],
    cwd: appRoot,
    env: {
      ...process.env,
      XDG_CONFIG_HOME: path.join(temp, 'config'),
      XDG_CACHE_HOME: path.join(temp, 'cache'),
      NOVELTEA_AUTHORING_NODE_ADDON: addon,
      NOVELTEA_CLI: cli,
    },
  });
  page = await app.firstWindow();
  page.setDefaultTimeout(15000);
  await page.waitForFunction(
    () => typeof window.noveltea?.createProject === 'function' && Boolean(document.body?.innerText),
  );
  const created = await page.evaluate(
    (directory) =>
      window.noveltea.createProject({
        projectName: 'Phase 5B Smoke',
        projectDirectory: directory,
      }),
    path.join(temp, 'Project'),
  );
  assert.equal(created.success, true, JSON.stringify(created));
  const project = created.projectPath;
  const manifest = path.join(project, 'project.yaml');
  const originalManifest = await readFile(manifest, 'utf8');
  const entry = 'entrypoint:\n  kind: scene\n  id: ' + id;
  const manifestWithEntry = /^entrypoint: null$/m.test(originalManifest)
    ? originalManifest.replace(/^entrypoint: null$/m, entry)
    : originalManifest.trimEnd() + '\n' + entry + '\n';
  await writeFile(manifest, manifestWithEntry);
  const wav = Buffer.alloc(44 + 48000 * 2 * 2);
  wav.write('RIFF', 0);
  wav.writeUInt32LE(wav.length - 8, 4);
  wav.write('WAVEfmt ', 8);
  wav.writeUInt32LE(16, 16);
  wav.writeUInt16LE(1, 20);
  wav.writeUInt16LE(1, 22);
  wav.writeUInt32LE(48000, 24);
  wav.writeUInt32LE(96000, 28);
  wav.writeUInt16LE(2, 32);
  wav.writeUInt16LE(16, 34);
  wav.write('data', 36);
  wav.writeUInt32LE(wav.length - 44, 40);
  await mkdir(path.join(project, 'assets/audio'), { recursive: true });
  await writeFile(path.join(project, 'assets/audio/radio.wav'), wav);
  const records = [
    [
      'assets',
      'radio',
      'Smoke Radio',
      {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/radio.wav' },
        aliases: [],
        extension: '.wav',
        mimeType: 'audio/wav',
        byteSize: wav.length,
        contentHash: 'sha256:' + createHash('sha256').update(wav).digest('hex'),
        imageMetadata: null,
        preview: { durationSeconds: 2 },
      },
    ],
    ['scenes', id, 'Smoke Scene', scene],
    ['dialogues', id, 'Smoke Dialogue', dialogue],
    ['stages', id, 'Smoke Stage', stage],
    ['tests', id, 'Smoke Test', test],
  ];
  const paths = {};
  const before = {};
  for (const [family, recordId, label, data] of records) {
    if (typeof recordId !== 'string') throw new Error('Expected a string record ID');
    const directory = path.join(project, 'records', family);
    await mkdir(directory, { recursive: true });
    paths[family] = path.join(directory, recordId + '.yaml');
    before[family] = encodeSparseRecordYaml(family, { id: recordId, label, data });
    await writeFile(paths[family], before[family]);
  }
  const readRecord = async (family) =>
    authoringRecordSchemas[family].parse(
      decodeSparseRecordYaml(family, await readFile(paths[family], 'utf8')),
    ).data;
  const initialValidation = spawnSync(
    cli,
    ['--project', project, '--json', '--no-daemon', 'validate'],
    { encoding: 'utf8' },
  );
  assert.equal(initialValidation.status, 0, initialValidation.stdout + initialValidation.stderr);
  const admitted = await page.evaluate(async (projectPath) => {
    const opened = await window.noveltea.openProject(projectPath);
    await window.noveltea.closeActiveProject();
    return {
      success: opened.success,
      tests: Object.keys(opened.contentProject?.tests ?? {}),
      diagnostics: opened.diagnostics,
    };
  }, project);
  assert.ok(admitted.tests.includes(id), JSON.stringify(admitted));
  await toolbar({ command: 'open-project', projectPath: project });
  await openRecord('Scenes', 'Smoke Scene');
  const cutoff = page.getByLabel('Cutoff (Hz)', { exact: true });
  await edit(cutoff, 450);
  await undoRedo(cutoff, 400, 450);
  await page.getByTitle('Radio Loop · 0–0 ms').click();
  const start = page.getByLabel('Playback start (ms)', { exact: true });
  await edit(start, 125);
  await undoRedo(start, 0, 125);
  const end = page.getByLabel('Loop end (ms)', { exact: true });
  await edit(end, 1500);
  await undoRedo(end, 1000, 1500);
  console.log('PASS: Scene filter, playback offset, custom loop, Undo/Redo');

  await openRecord('Dialogues', 'Smoke Dialogue');
  await edit(cutoff, 500);
  await undoRedo(cutoff, 400, 500);
  await edit(start, 250);
  await undoRedo(start, 0, 250);
  console.log('PASS: Dialogue filter and Voice offset, Undo/Redo');

  await openRecord('Stages', 'Smoke Stage');
  await page.getByRole('button', { name: 'speaker-node', exact: true }).click();
  const amplitude = page.getByLabel('Y amplitude', { exact: true });
  await edit(amplitude, 2.5);
  await undoRedo(amplitude, 0, 2.5);
  console.log('PASS: Stage speech-reactive amplitude, Undo/Redo');

  await openRecord('Tests', 'Smoke Test');
  await edit(cutoff, 550);
  await undoRedo(cutoff, 400, 550);
  await edit(end, 1750);
  await undoRedo(end, 1000, 1750);
  console.log('PASS: Test filter and desired-loop operands, Undo/Redo');

  await toolbar('save-all');
  await wait(
    async () =>
      (await readRecord('tests')).finalExpectations[1].desiredAudio.loopRange.endMs === 1750,
    'native Save All',
  );
  const expected = {
    scenes: structuredClone(scene),
    dialogues: structuredClone(dialogue),
    stages: structuredClone(stage),
    tests: structuredClone(test),
  };
  expected.scenes.events[0].params.cutoffHz = 450;
  expected.scenes.events[1].startMs = 125;
  expected.scenes.events[1].loopRange.endMs = 1500;
  expected.dialogues.blocks[0].segments[0].cues[0].params.cutoffHz = 500;
  expected.dialogues.blocks[0].segments[0].cues[1].startMs = 250;
  expected.stages.nodes[1].reactiveDrivers[0].amplitude[1] = 2.5;
  expected.tests.finalExpectations[0].audioFilter.cutoffHz = 550;
  expected.tests.finalExpectations[1].desiredAudio.loopRange.endMs = 1750;
  for (const [family, data] of Object.entries(expected)) {
    const label = records.find((record) => record[0] === family)[2];
    assert.deepEqual(
      await readRecord(family),
      authoringRecordSchemas[family].parse({ id, label, data }).data,
      family,
    );
    const actual = await readFile(paths[family], 'utf8');
    const canonical = encodeSparseRecordYaml(family, { id, label, data }, before[family]);
    assert.equal(actual, canonical, family + ' YAML changed beyond edited fields');
  }
  assert.equal(await readFile(paths.assets, 'utf8'), before.assets, 'Unedited asset bytes changed');
  const validation = spawnSync(cli, ['--project', project, '--json', '--no-daemon', 'validate'], {
    encoding: 'utf8',
  });
  assert.equal(validation.status, 0, validation.stdout + validation.stderr);
  await toolbar('close-project');
  await toolbar({ command: 'open-project', projectPath: project });
  await openRecord('Tests', 'Smoke Test');
  assert.equal(await end.inputValue(), '1750');
  console.log('PASS: native validation, exact scoped YAML serialization and reopened editor');
} catch (error) {
  if (page)
    console.error(
      (
        await page
          .locator('body')
          .innerText()
          .catch(() => '')
      ).slice(-10000),
    );
  throw error;
} finally {
  if (app) await app.close();
  await rm(temp, { recursive: true, force: true });
}
