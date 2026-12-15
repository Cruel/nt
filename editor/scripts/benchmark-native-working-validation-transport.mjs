#!/usr/bin/env node
// Current native-generation transport witness for #817. The pre-cutover
// implementation and its results remain available at commit 111be1c4b.
import assert from 'node:assert/strict';
import { spawn, execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { once } from 'node:events';
import { createReadStream, readFileSync } from 'node:fs';
import { cp, mkdir, mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { tmpdir, hostname, cpus, totalmem, release } from 'node:os';
import path from 'node:path';
import { WorkingValidationResponseFrames } from '../src/main/services/working-validation-response-frames.ts';
import { performance } from 'node:perf_hooks';
import {
  WORKING_VALIDATION_MAX_REQUEST_BYTES,
  WORKING_VALIDATION_MAX_RESPONSE_BYTES,
  WORKING_VALIDATION_REQUEST_CONTINUATION,
  workingValidationRequestParts,
} from '../src/shared/working-validation-worker-contract.ts';

const [
  cliArg,
  addonArg,
  fixtureArg,
  selected = 'all',
  mode = 'transport',
  repeatArg = '50',
  warmArg = '1',
] = process.argv.slice(2);
assert.ok(
  cliArg && addonArg && fixtureArg,
  'Expected <cli> <addon> <Project fixture> [workload] [transport|delta|admission|prediction|startup|startup-cold|play|model-play] [paragraph repeats] [warm samples]',
);
assert.ok(
  [
    'transport',
    'delta',
    'admission',
    'prediction',
    'startup',
    'startup-cold',
    'play',
    'model-play',
  ].includes(mode),
  'Unknown measurement mode',
);
const paragraphRepeats = Number(repeatArg);
assert.ok(Number.isSafeInteger(paragraphRepeats) && paragraphRepeats > 0);
const warmSamples = Number(warmArg);
assert.ok(Number.isSafeInteger(warmSamples) && warmSamples > 0 && warmSamples <= 100);
const [cli, addon, fixture] = [cliArg, addonArg, fixtureArg].map((file) => path.resolve(file));
const native = createRequire(import.meta.url)(addon);
const workloads = [
  { name: 'fixture-smoke', records: 312, bytes: 106000 },
  { name: '500-10m-short-lines', records: 500, bytes: 10_000_000, fixedRepeats: 5 },
  { name: 'feature-lab', records: 0, bytes: 0 },
  { name: 'model-reference', records: 0, bytes: 0 },
  { name: '500-10m', records: 500, bytes: 10_000_000 },
  { name: '5000-10m', records: 5000, bytes: 10_000_000 },
  { name: '5000-50m', records: 5000, bytes: 50_000_000 },
  { name: '500-50m-long', records: 500, bytes: 50_000_000, fixedRepeats: 2000 },
  { name: '500-10m-sparse-markup', records: 500, bytes: 10_000_000, sparseMarkup: true },
  {
    name: '500-50m-sparse-markup',
    records: 500,
    bytes: 50_000_000,
    sparseMarkup: true,
    singleLocale: true,
  },
];
const log = (value) => console.log(JSON.stringify(value));
const ms = (start) => Math.round((performance.now() - start) * 100) / 100;

async function sha256(file) {
  const hash = createHash('sha256');
  for await (const chunk of createReadStream(file)) hash.update(chunk);
  return hash.digest('hex');
}

function memory(pid) {
  try {
    const status = readFileSync(`/proc/${pid}/status`, 'utf8');
    return Number(status.match(/^VmHWM:\s+(\d+)/m)?.[1] ?? 0) * 1024;
  } catch {
    return null;
  }
}

async function prepare(root, workload) {
  await cp(fixture, root, { recursive: true });
  await rm(path.join(root, '.noveltea'), { recursive: true, force: true });
  if (workload.singleLocale) {
    // Single-locale transport stress variant, not the multilingual baseline.
    // Keep named/structured Messages and all runtime dependencies.
    await writeFile(
      path.join(root, 'i18n/project.yaml'),
      'defaultLocale: en\nlocales:\n  en:\n    fontStack: null\n    parentLocale: null\n    supported: true\nsourceLocale: en\n',
    );
    await rm(path.join(root, 'i18n/locales'), { recursive: true, force: true });
    await rm(path.join(root, 'i18n/assets'), { recursive: true, force: true });
  }
  const files = await readdir(path.join(root, 'records'), { recursive: true });
  const existing = files.filter((file) => file.endsWith('.yaml')).length;
  const added = Math.max(0, workload.records - existing);
  let textBytes = 0;
  let editedPassage;
  for (let index = 0; index < added; index++) {
    const id = `transport-dialogue-${index}`;
    // Actual authored lines, formatted text, existing Character dependency and
    // named localized message. Do not inflate the Project with inert metadata.
    const target = Math.ceil(workload.bytes / added);
    let lines = '';
    let current = 0;
    for (let line = 0; current < target; line++) {
      // The original workloads repeat formatting tags inside each passage.
      // Sparse-markup variants keep authored prose and localized messages,
      // but avoid a pathological number of independent typography runs.
      const paragraph = workload.sparseMarkup
        ? `Chapter ${index + 1}, exchange ${line + 1}. [b]The letter[/b] arrived before dawn. ` +
          'The guide waits by the window, considering the reply. Read it carefully. '.repeat(
            Math.ceil((target - current) / 73),
          )
        : (
            `Chapter ${index + 1}, exchange ${line + 1}. [b]The letter[/b] arrived before dawn. ` +
            'The guide waits by the window, considering the reply. [i]Read it carefully.[/i] '
          ).repeat(
            workload.fixedRepeats ??
              Math.min(paragraphRepeats, Math.ceil((target - current) / 140)),
          );
      const bytes = Buffer.byteLength(paragraph);
      if (index === 0 && line === 0)
        editedPassage = paragraph.replace('arrived before dawn', 'arrived after sunset');
      textBytes += bytes;
      current += bytes;
      lines +=
        `        - id: line-${line}\n          type: line\n          text:\n` +
        `            text: ${JSON.stringify(paragraph)}\n            markup: active-text\n`;
    }
    lines +=
      '        - id: localized\n          type: line\n          text:\n            localized: lab.read\n';
    await writeFile(
      path.join(root, 'records', 'dialogues', `${id}.yaml`),
      `id: ${id}\nlabel: Transport dialogue ${index}\ndata:\n  displayName: Transport dialogue ${index}\n` +
        '  defaultSpeaker: pilot-guide\n  entryBlockId: intro\n  blocks:\n' +
        '    - id: intro\n      type: sequence\n      segments:\n' +
        lines +
        '  edges: []\n  completion:\n    kind: scene\n    id: interview-completion\n',
    );
  }
  return {
    records: existing + added,
    textBytes,
    fixedParagraphRepeats: workload.fixedRepeats,
    sparseMarkup: workload.sparseMarkup,
    singleLocale: workload.singleLocale,
    editedPassage,
    id: added ? 'transport-dialogue-0' : 'interview-hidden',
  };
}

async function* replies(stdout) {
  const frames = new WorkingValidationResponseFrames(WORKING_VALIDATION_MAX_RESPONSE_BYTES);
  for await (const chunk of stdout) {
    for (const { payload, bytes } of frames.push(chunk)) {
      yield { value: JSON.parse(payload), bytes };
    }
  }
  frames.finish();
}

async function measure(workload) {
  const temp = await mkdtemp(path.join(tmpdir(), 'nt-828-generation-'));
  const root = path.join(temp, 'project');
  let handle;
  let child;
  let exited;
  try {
    const dataset = await prepare(root, workload);
    const { editedPassage, ...description } = dataset;
    log({ workload: workload.name, ...description });
    if (mode === 'startup') {
      // A disposable private daemon endpoint isolates normal CLI warm calls
      // from the maintainer's resident daemon and its existing Project state.
      assert.equal(
        process.platform,
        'linux',
        'Startup comparison needs a private Linux daemon endpoint',
      );
      const runtime = path.join(temp, 'r');
      assert.ok(
        Buffer.byteLength(path.join(runtime, 'noveltea', `daemon-${'0'.repeat(32)}.sock`)) < 108,
        'Private runtime path must fit the Unix socket address',
      );
      await mkdir(runtime, { mode: 0o700 });
      const env = {
        ...process.env,
        XDG_RUNTIME_DIR: runtime,
        NOVELTEA_VALIDATION_WORK_PROFILE: '1',
      };
      delete env.NOVELTEA_NO_DAEMON;
      const runCli = (state, flags = []) => {
        const start = performance.now();
        const output = JSON.parse(
          execFileSync(cli, ['--json', ...flags, '--project', root, 'validate'], {
            encoding: 'utf8',
            maxBuffer: 16 * 1024 * 1024,
            env,
          }),
        );
        assert.equal(output.success, true, JSON.stringify(output).slice(0, 2000));
        log({ state, totalMs: ms(start), work: output.validationWork });
      };
      for (const state of ['cli-disk-cold', 'cli-process-cold', 'cli-process-cold-repeat']) {
        runCli(state, ['--no-daemon']);
      }
      try {
        for (const state of ['cli-daemon-first', 'cli-daemon-warm', 'cli-daemon-warm-repeat'])
          runCli(state);
      } finally {
        execFileSync(cli, ['--json', 'daemon', 'stop'], { env, encoding: 'utf8', timeout: 20_000 });
      }
    }
    const started = performance.now();
    handle = native.open(root);
    let revision = JSON.parse(native.snapshot(handle)).workingRevision;
    log({ state: 'open', ms: ms(started), addonPeakRss: memory(process.pid) });
    if (mode === 'admission') {
      const start = performance.now();
      const validated = JSON.parse(native.validateWorking(handle, revision));
      log({
        state: 'admission-only',
        semanticValid: validated.semanticValid,
        ms: ms(start),
        diagnostics: validated.diagnostics.filter((item) => item.severity === 'error').slice(0, 10),
        work: validated.work,
        addonPeakRss: memory(process.pid),
      });
      return;
    }
    child = spawn(cli, ['__editor-native', 'working-validation-worker'], {
      stdio: ['pipe', 'pipe', 'pipe'],
    });
    exited = once(child, 'close');
    child.stderr.pipe(process.stderr);
    const response = replies(child.stdout);
    let acknowledged = null;
    let knownDiagnosticsId = null;
    const send = async (request, state) => {
      const parts = Array.isArray(request) ? request : [Buffer.from(JSON.stringify(request))];
      let sentBytes = 0;
      let frames = 0;
      for (const [index, part] of parts.entries()) {
        for (let offset = 0; offset < part.length;) {
          const size = Math.min(WORKING_VALIDATION_MAX_REQUEST_BYTES, part.length - offset);
          const end = offset + size;
          const header = Buffer.alloc(4);
          header.writeUInt32BE(
            size +
              (end < part.length || index + 1 < parts.length
                ? WORKING_VALIDATION_REQUEST_CONTINUATION
                : 0),
          );
          child.stdin.write(header);
          if (!child.stdin.write(part.subarray(offset, end))) await once(child.stdin, 'drain');
          sentBytes += size + 4;
          frames++;
          offset = end;
        }
      }
      if (state) log({ state: 'request-sent', requestId: state, sentBytes, frames });
      const next = await response.next();
      assert.equal(next.done, false, 'Worker closed before acknowledgment');
      return { ...next.value.value, sentBytes, frames, receivedBytes: next.value.bytes };
    };
    const initStarted = performance.now();
    assert.equal(
      (await send({ protocolVersion: 1, type: 'init', projectRoot: root, sessionId: 'generation' }))
        .status,
      'ok',
    );
    log({ state: 'worker-init', ms: ms(initStarted) });
    const observe = async (
      state,
      includePrediction = false,
      runtimePreparation,
      inspectArtifact,
    ) => {
      const start = performance.now();
      const validated = JSON.parse(native.validateWorking(handle, revision));
      const stage1Ms = ms(start);
      if (!validated.semanticValid) {
        log({
          state,
          stage1Ms,
          semanticValid: false,
          sentBytes: 0,
          diagnosticCount: validated.diagnostics.length,
          diagnostics: validated.diagnostics
            .filter((item) => item.severity === 'error')
            .slice(0, 5),
          work: validated.work,
          addonPeakRss: memory(process.pid),
        });
        return 'invalid';
      }
      const projectionStart = performance.now();
      const raw = native.workingValidationGeneration(handle, revision, acknowledged);
      const target = { ...JSON.parse(raw.metadata), payload: raw.payload };
      assert.equal(target.status, 'ok', raw.metadata);
      const projectionMs = ms(projectionStart);
      const request = workingValidationRequestParts(
        state,
        target,
        true,
        knownDiagnosticsId,
        includePrediction,
        runtimePreparation,
      );
      const exchangeStart = performance.now();
      const ack = await send(request, state);
      const workerMs = ms(exchangeStart);
      if (includePrediction) {
        assert.ok(ack.prediction, 'Missing native prediction index');
        assert.equal(ack.work?.semanticCompilations, 0, 'Warm prediction recompiled gameplay');
      }
      if (ack.status === 'ok') {
        assert.equal(ack.acknowledgedProjectionId, target.projectionId);
        acknowledged = target.projectionId;
        knownDiagnosticsId = ack.diagnosticsId ?? null;
        if (
          state === 'dirty-edit' ||
          state === 'repair' ||
          state === 'saved-after-edit' ||
          /^(?:prediction-)?warm-/.test(state)
        ) {
          assert.notEqual(
            target.baseProjectionId,
            null,
            'Ordinary synchronization must be incremental',
          );
          assert.equal(validated.work.completeProjectPreparations, 0);
          assert.equal(validated.work.completeProjectBytesSerialized, 0);
        }
        if (/^(?:prediction-)?warm-/.test(state) || state === 'saved-after-edit') {
          assert.equal(
            ack.work?.semanticCompilations,
            0,
            'Compatible warm request recompiled gameplay',
          );
        }
      }
      log({
        state,
        status: ack.status,
        error: ack.error,
        semanticValid: true,
        stage1Ms,
        projectionMs,
        workerMs,
        totalMs: ms(start),
        addonJsonBytes: Buffer.byteLength(raw.metadata) + raw.payload.byteLength,
        completeDomainTransfers: Number(target.baseProjectionId === null && ack.sentBytes > 0),
        frames: ack.frames,
        sentBytes: ack.sentBytes,
        receivedBytes: ack.receivedBytes,
        attemptedBytes: ack.attemptedBytes,
        diagnosticCount: ack.diagnostics?.length,
        diagnosticReuse: ack.diagnosticsUnchanged,
        predictionSlices: ack.prediction?.slices?.length,
        artifactStatus: ack.runtimeArtifact?.status,
        artifactId: ack.runtimeArtifact?.artifactId,
        artifactDiagnosticCount: ack.runtimeArtifact?.diagnosticCount,
        artifactDiagnostics:
          ack.runtimeArtifact?.status === 'blocked'
            ? ack.runtimeArtifact.diagnostics.slice(0, 8)
            : undefined,
        stage1Work: validated.work,
        downstreamWork: ack.work,
        addonPeakRss: memory(process.pid),
        workerPeakRss: memory(child.pid),
      });
      if (runtimePreparation) {
        assert.equal(
          ack.runtimeArtifact?.status,
          'prepared',
          JSON.stringify(ack.runtimeArtifact?.diagnostics),
        );
        assert.equal(target.baseProjectionId !== null, state !== 'cold-play');
        if (
          state === 'warm-play' ||
          state === 'warm-pseudo-play' ||
          state === 'equivalent-save-play'
        ) {
          assert.equal(ack.work?.semanticCompilations, 0);
          assert.equal(ack.work?.runtimeArtifactPreparations, 0);
          assert.ok(ack.receivedBytes < 64 * 1024, 'Warm Play returned an oversized descriptor');
        }
        const retain = await inspectArtifact?.(ack);
        if (!retain) {
          const released = await send({
            protocolVersion: 1,
            type: 'releaseRuntimeArtifact',
            requestId: state + '-release',
            leaseId: ack.runtimeArtifact.leaseId,
          });
          assert.equal(released.releasedRuntimeArtifact, true);
        }
      }
      return ack.status;
    };
    const repeatWarm = async (state, includePrediction = false, runtimePreparation) => {
      for (let sample = 0; sample < warmSamples; sample++) {
        assert.equal(await observe(state, includePrediction, runtimePreparation), 'ok');
      }
    };
    const patch = (operation, pointer, value) => {
      const start = performance.now();
      const result = JSON.parse(
        native.patch(handle, revision, JSON.stringify([{ operation, path: pointer, value }])),
      );
      assert.equal(result.accepted, true, JSON.stringify(result).slice(0, 1500));
      revision = result.workingRevision;
      log({ state: 'patch', pointer, ms: ms(start), addonPeakRss: memory(process.pid) });
    };
    if (mode === 'model-play') {
      const options = { shaderVariant: 'essl-300', previewLocale: null };
      const modelFiles = async (lease) => {
        const manifest = JSON.parse(await readFile(lease.manifestPath, 'utf8'));
        const files = manifest.files.filter((file) =>
          file.runtimePath.startsWith('assets/.prepared-models/'),
        );
        const hashes = {};
        for (const file of files) {
          const source = path.join(lease.root, 'resources', file.runtimePath);
          assert.equal('sha256:' + (await sha256(source)), file.sha256);
          hashes[file.runtimePath] = file.sha256;
        }
        return hashes;
      };
      let firstLease;
      let baseline;
      let modelCount;
      assert.equal(
        await observe('cold-play', false, options, async (ack) => {
          firstLease = ack.runtimeArtifact;
          baseline = await modelFiles(firstLease);
          modelCount = Object.keys(baseline).filter((file) => file.endsWith('/model.ntpm')).length;
          assert.ok(modelCount >= 2);
          assert.equal(ack.work.runtimeModelImports, modelCount);
          assert.equal(ack.work.runtimeModelCacheHits, 0);
          return true;
        }),
        'ok',
      );
      const unchangedModels = async (ack) => {
        assert.equal(ack.work.runtimeModelImports, 0);
        assert.equal(ack.work.runtimeModelCacheHits, modelCount);
        assert.deepEqual(await modelFiles(ack.runtimeArtifact), baseline);
      };
      const pseudo = { ...options, previewLocale: '__noveltea_pseudo__' };
      assert.equal(await observe('pseudo-play', false, pseudo, unchangedModels), 'ok');
      assert.equal(
        await observe(
          'variant-play',
          false,
          { ...options, shaderVariant: 'glsl-330' },
          unchangedModels,
        ),
        'ok',
      );
      patch('replace', '/project/name', 'Model Reference unsaved Play');
      assert.equal(await observe('dirty-play', false, options, unchangedModels), 'ok');
      const relative = 'assets/models/static-multimaterial.glb';
      const bytes = await readFile(path.join(root, relative));
      const original = Buffer.from('"baseColorFactor":[1,0,0,1]');
      const replacement = Buffer.from('"baseColorFactor":[0,1,0,1]');
      const offset = bytes.indexOf(original);
      assert.ok(offset >= 0 && original.length === replacement.length, 'Expected fixture material');
      replacement.copy(bytes, offset);
      await writeFile(path.join(root, relative), bytes);
      native.hint(handle, relative);
      native.observe(handle);
      revision = JSON.parse(native.snapshot(handle)).workingRevision;
      assert.equal(
        await observe('model-source-edit', false, options, async (ack) => {
          assert.equal(ack.work.runtimeModelImports, 1);
          assert.equal(ack.work.runtimeModelCacheHits, modelCount - 1);
          const changed = await modelFiles(ack.runtimeArtifact);
          const edited = 'assets/.prepared-models/static-multimaterial/model.ntpm';
          assert.notEqual(changed[edited], baseline[edited]);
          assert.deepEqual(
            Object.entries(changed).filter(([key]) => key !== edited),
            Object.entries(baseline).filter(([key]) => key !== edited),
          );
          assert.deepEqual(
            await modelFiles(firstLease),
            baseline,
            'Older lease bytes must survive a model edit',
          );
        }),
        'ok',
      );
      assert.equal(
        (
          await send({
            protocolVersion: 1,
            type: 'releaseRuntimeArtifact',
            requestId: 'model-baseline-release',
            leaseId: firstLease.leaseId,
          })
        ).releasedRuntimeArtifact,
        true,
      );
      return;
    }
    if (mode === 'play') {
      const options = { shaderVariant: 'essl-300', previewLocale: null };
      assert.equal(await observe('cold-play', false, options), 'ok');
      await repeatWarm('warm-play', false, options);
      const pseudo = { ...options, previewLocale: '__noveltea_pseudo__' };
      assert.equal(await observe('pseudo-play', false, pseudo), 'ok');
      await repeatWarm('warm-pseudo-play', false, pseudo);
      patch('replace', '/project/name', 'Feature Lab unsaved Play');
      assert.equal(await observe('dirty-play', false, options), 'ok');
      const saved = JSON.parse(native.saveOwners(handle, revision, '["project"]', false, 'keep'));
      assert.equal(saved.accepted, true, JSON.stringify(saved).slice(0, 1500));
      revision = saved.snapshot.workingRevision;
      assert.equal(await observe('equivalent-save-play', false, options), 'ok');
      return;
    }
    const first = await observe('cold-saved');
    assert.equal(first, 'ok', 'Initial generation was not acknowledged');
    if (mode !== 'delta') await repeatWarm('warm-saved');
    if (mode === 'startup' || mode === 'startup-cold') {
      await repeatWarm('prediction-warm-saved', true);
      return;
    }
    if (mode === 'prediction') await repeatWarm('prediction-warm-saved', true);
    const prefix = `/dialogues/${dataset.id}`;
    // Replace the actual line rather than edit only its label.
    if (mode === 'delta' && editedPassage) {
      patch('replace', `${prefix}/data/blocks/0/segments/0/text/source/text`, editedPassage);
    } else {
      const text =
        dataset.id === 'interview-hidden'
          ? 'Continue to the completion tour.'
          : 'A revised [b]letter[/b].';
      patch('replace', `${prefix}/data/blocks/0/segments/0/text`, text);
    }
    assert.equal(await observe('dirty-edit'), 'ok');
    if (mode === 'delta') return;
    await repeatWarm('warm-dirty');
    if (mode === 'prediction') await repeatWarm('prediction-warm-dirty', true);
    patch('replace', `${prefix}/data/defaultSpeaker`, 'transport-missing-character');
    assert.equal(await observe('invalid'), 'invalid');
    patch('replace', `${prefix}/data/defaultSpeaker`, 'pilot-guide');
    assert.equal(await observe('repair'), 'ok');
    const startSave = performance.now();
    const saved = JSON.parse(
      native.saveOwners(
        handle,
        revision,
        JSON.stringify([`dialogues/${dataset.id}`]),
        false,
        'keep',
      ),
    );
    assert.equal(saved.accepted, true, JSON.stringify(saved).slice(0, 1500));
    revision = saved.snapshot.workingRevision;
    log({ state: 'save', ms: ms(startSave) });
    assert.equal(await observe('saved-after-edit'), 'ok');
  } finally {
    if (child) {
      child.stdin.end();
      await exited;
    }
    if (handle) native.close(handle);
    await rm(temp, { recursive: true, force: true });
  }
}

log({
  revision: execFileSync('git', ['rev-parse', 'HEAD'], { encoding: 'utf8' }).trim(),
  cli,
  cliSha256: await sha256(cli),
  addon,
  addonSha256: await sha256(addon),
  host: hostname(),
  kernel: release(),
  node: process.version,
  cpu: cpus()[0]?.model,
  cpuCount: cpus().length,
  ramBytes: totalmem(),
  frameLimit: WORKING_VALIDATION_MAX_REQUEST_BYTES,
  paragraphRepeats,
  warmSamples,
  methodology:
    'real addon and persistent worker; synchronous addon call duration is a command-lane latency proxy, not renderer input latency; Linux VmHWM is per-process lifetime peak',
});
assert.ok(
  selected === 'all' || workloads.some(({ name }) => name === selected),
  'Unknown workload',
);
for (const workload of workloads.filter(
  ({ name }) =>
    (selected === 'all' &&
      name !== 'fixture-smoke' &&
      name !== '500-10m-short-lines' &&
      name !== 'model-reference') ||
    selected === name,
)) {
  try {
    await measure(workload);
  } catch (error) {
    log({ workload: workload.name, error: String(error) });
    process.exitCode = 1;
  }
}
