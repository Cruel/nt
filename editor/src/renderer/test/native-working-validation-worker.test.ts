import { describe, expect, it } from 'vite-plus/test';
import { existsSync } from 'node:fs';
import { NativeWorkingValidationWorker } from '../../main/services/native-working-validation-worker';
import type {
  AdmittedWorkingValidationOffer,
  WorkingValidationRequest,
} from '../../shared/working-validation-worker-contract';

const fixture = String.raw`
const fs = require('node:fs');
const path = require('node:path');
const owner = process.env.NOVELTEA_WORKING_RUNTIME_ROOT;
let header = Buffer.alloc(4);
let headerBytes = 0;
let frame = null;
let frameBytes = 0;
let more = false;
let parts = [];
let acknowledged = null;
let slow = null;
let leaseSequence = 0;
const leases = new Set();
function reply(request, status, projection, diagnostics = [], extra = {}) {
  const payload = Buffer.from(JSON.stringify({
    protocolVersion: 1, requestId: request.requestId ?? '',
    status, acknowledgedProjectionId: projection, diagnostics, ...extra,
  }));
  for (let offset = 0; offset < payload.length;) {
    const size = Math.min(16 * 1024 * 1024, payload.length - offset);
    const header = Buffer.alloc(4);
    header.writeUInt32BE(size + (offset + size < payload.length ? 0x80000000 : 0));
    process.stdout.write(header.subarray(0, 2));
    process.stdout.write(header.subarray(2));
    process.stdout.write(payload.subarray(offset, offset + size));
    offset += size;
  }
}
process.stdin.on('data', (chunk) => {
  let offset = 0;
  while (offset < chunk.length) {
    if (!frame) {
      const copied = Math.min(4 - headerBytes, chunk.length - offset);
      chunk.copy(header, headerBytes, offset, offset + copied);
      headerBytes += copied;
      offset += copied;
      if (headerBytes !== 4) continue;
      const word = header.readUInt32BE();
      const size = word & 0x7fffffff;
      if (!size || size > 32 * 1024 * 1024) process.exit(2);
      more = Boolean(word & 0x80000000);
      frame = Buffer.allocUnsafe(size);
      frameBytes = 0;
      headerBytes = 0;
    }
    const copied = Math.min(frame.length - frameBytes, chunk.length - offset);
    chunk.copy(frame, frameBytes, offset, offset + copied);
    frameBytes += copied;
    offset += copied;
    if (frameBytes !== frame.length) continue;
    parts.push(frame);
    frame = null;
    if (more) continue;
    const request = JSON.parse(Buffer.concat(parts));
    const frameCount = parts.length;
    parts = [];
    if (request.type === 'init') {
      reply(request, 'ok', null);
      continue;
    }
    if (request.type === 'cancel') {
      if (slow?.request.requestId === request.requestId) {
        clearTimeout(slow.timer);
        const cancelled = slow.request;
        slow = null;
        acknowledged = cancelled.targetProjectionId;
        reply(cancelled, 'superseded', acknowledged);
      }
      continue;
    }
    if (request.type === 'releaseRuntimeArtifact') {
      reply(request, 'ok', acknowledged, [], {
        releasedRuntimeArtifact: leases.delete(request.leaseId),
      });
      continue;
    }
    if (request.targetProjectionId === 'crash') process.exit(11);
    if (request.targetProjectionId === 'hang') continue;
    if (request.targetProjectionId === 'slow' || request.targetProjectionId === 'slow-readiness') {
      const timer = setTimeout(() => {
        slow = null;
        acknowledged = request.targetProjectionId;
        reply(request, 'ok', acknowledged, [{
          code: 'test.request', path: '/', severity: 'info', message: JSON.stringify(request),
        }], request.testOperation ? { testResult: { status: 'ready' } } : {});
      }, 250);
      slow = { request, timer };
      continue;
    }
    if (request.targetProjectionId === 'oversized') {
      const header = Buffer.alloc(4);
      header.writeUInt32BE(16 * 1024 * 1024 + 1);
      process.stdout.write(header);
      continue;
    }
    if (request.targetProjectionId === 'response-limit') {
      const payload = Buffer.from(JSON.stringify({
        protocolVersion: 1, requestId: request.requestId, status: 'error',
        acknowledgedProjectionId: null, diagnostics: [],
        error: 'editor.native-validation.payload-too-large',
      }));
      const header = Buffer.alloc(4);
      header.writeUInt32BE(payload.length);
      process.stdout.write(header);
      process.stdout.write(payload, () => process.exit(2));
      continue;
    }
    if (request.baseProjectionId !== null && request.baseProjectionId !== acknowledged) {
      reply(request, 'resync-required', acknowledged);
      continue;
    }
    acknowledged = request.targetProjectionId;
    if (request.runtimePreparation) {
      const leaseId = path.basename(owner) + '-lease-' + (++leaseSequence);
      const root = path.join(owner, 'artifact');
      fs.mkdirSync(root, { recursive: true });
      fs.writeFileSync(path.join(root, 'manifest.json'), '{}');
      leases.add(leaseId);
      reply(request, 'ok', acknowledged, [{
        code: 'test.request', path: '/', severity: 'info', message: JSON.stringify(request),
      }], {
        runtimeArtifact: {
          status: 'prepared', leaseId, artifactId: path.basename(owner), root,
          manifestPath: path.join(root, 'manifest.json'), sourceFingerprint: 'digest',
          diagnosticsPath: path.join(root, 'diagnostics.json'), diagnosticCount: 0,
          diagnostics: [],
        },
      });
      continue;
    }
    if (request.testOperation) {
      if (!request.testOperation.execute) {
        reply(request, 'ok', acknowledged, [{
          code: 'test.request', path: '/', severity: 'info', message: JSON.stringify(request),
        }], { testResult: { status: 'ready' } });
        continue;
      }
      for (const [completed, testId] of [[0, request.testOperation.testId], [1, null]]) {
        const payload = Buffer.from(JSON.stringify({
          protocolVersion: 1, type: 'testProgress', requestId: request.requestId,
          completed, total: 1, testId,
        }));
        const header = Buffer.alloc(4);
        header.writeUInt32BE(payload.length);
        process.stdout.write(header);
        process.stdout.write(payload);
      }
      const root = path.join(owner, 'native');
      fs.mkdirSync(root, { recursive: true });
      const responsePath = path.join(root, 'test-response.json');
      fs.writeFileSync(responsePath, JSON.stringify({
        ok: true, report: { id: request.testOperation.testId, passed: true }, diagnostics: [],
      }));
      reply(request, 'ok', acknowledged, [{
        code: 'test.request', path: '/', severity: 'info', message: JSON.stringify(request),
      }], { testResult: { status: 'executed', responsePath } });
      continue;
    }
    if (acknowledged === 'large-request') {
      reply(request, 'ok', acknowledged, [{
        code: 'test.request', path: '/', severity: 'info',
        message: JSON.stringify({
          frameCount, text: request.changes.replacements['/overlays/dialogue.yaml'].length,
          suffix: request.changes.replacements['/overlays/dialogue.yaml'].slice(-4),
        }),
      }]);
      continue;
    }
    if (request.includePrediction) {
      reply(request, 'ok', acknowledged, [], {
        prediction: { text: 'é'.repeat(9 * 1024 * 1024) + '終' },
      });
      continue;
    }
    if (acknowledged === 'retained') {
      if (request.knownDiagnosticsId === 'batch-1')
        reply(request, 'ok', acknowledged, [], {
          diagnosticsId: 'batch-1', diagnosticsUnchanged: true,
        });
      else
        reply(request, 'ok', acknowledged, [{
          code: 'font.gap', path: '/text', severity: 'error', message: 'Missing glyph',
        }], { diagnosticsId: 'batch-1' });
      continue;
    }
    if (acknowledged === 'wrong-diagnostic-id') {
      reply(request, 'ok', acknowledged, [], {
        diagnosticsId: 'wrong', diagnosticsUnchanged: true,
      });
      continue;
    }
    reply(request, 'ok', acknowledged, [{
      code: 'test.request', path: '/', severity: 'info', message: JSON.stringify(request),
    }]);
  }
});
`;

const inputs = new Map<string, { text: string; label: string }>();
function projection(
  id: string,
  revision: number,
  text: string,
  label: string,
): (base: string | null) => Promise<AdmittedWorkingValidationOffer> {
  return async (base) => {
    const prior = base === null ? undefined : inputs.get(base);
    inputs.set(id, { text, label });
    const replacements: Record<string, unknown> = {};
    if (prior?.label !== label) replacements['/project/label'] = label;
    if (prior?.text !== text) {
      replacements['/sourceRevisions/dialogue.yaml'] = text.length.toString();
      replacements['/overlays/dialogue.yaml'] = text;
    }
    return {
      status: 'ok',
      workingRevision: revision,
      projectionId: id,
      baseProjectionId: base,
      semanticValid: true,
      entrypointConfigured: true,
      sourceWatchEpoch: 1,
      payload: new TextEncoder().encode(JSON.stringify({ replacements, removals: [] })),
    };
  };
}

function worker(watchdogMs = 3000) {
  return new NativeWorkingValidationWorker(process.cwd(), 'test-session', {
    executable: process.execPath,
    args: ['-e', fixture],
    watchdogMs,
    settleMs: 20,
  });
}

async function request(
  outcome: ReturnType<NativeWorkingValidationWorker['validate']>,
): Promise<Extract<WorkingValidationRequest, { type: 'validate' }>> {
  const result = await outcome;
  if (result.status !== 'complete') throw new Error('Expected complete validation');
  return JSON.parse(result.ack.diagnostics[0]!.message);
}

describe('persistent working validation transport', () => {
  it('reclaims crashed worker artifacts and rejects old leases after recovery', async () => {
    const transport = worker();
    const options = { shaderVariant: 'essl-300', previewLocale: null } as const;
    const prepare = async (id: string) => {
      const result = await transport.prepareRuntime(projection(id, 1, 'text', 'label'), options);
      if (result.status !== 'complete' || result.ack.runtimeArtifact?.status !== 'prepared')
        throw new Error('Expected a runtime lease.');
      return result.ack.runtimeArtifact;
    };
    try {
      const before = await prepare('before-crash');
      expect(existsSync(before.manifestPath)).toBe(true);
      await expect(
        transport.prepareRuntime(projection('crash', 1, 'text', 'label'), options),
      ).rejects.toThrow(/exited|closed|pipe/i);
      expect(existsSync(before.root)).toBe(false);
      const after = await prepare('after-crash');
      expect(after.root).not.toBe(before.root);
      expect(after.leaseId).not.toBe(before.leaseId);
      expect(await transport.releaseRuntimeArtifact(before.leaseId)).toBe(false);
      expect(existsSync(after.manifestPath)).toBe(true);
      await transport.close();
      expect(existsSync(after.root)).toBe(false);
    } finally {
      await transport.close();
    }
  });

  it('prioritizes explicit runtime requests and releases each independent lease', async () => {
    const transport = worker();
    const options = { shaderVariant: 'essl-300', previewLocale: null } as const;
    try {
      await request(transport.validate(projection('base', 1, 'old', 'old'), true));
      const background = transport.validate(projection('background', 1, 'old', 'old'));
      const first = transport.prepareRuntime(projection('play', 1, 'old', 'old'), options);
      const second = transport.prepareRuntime(projection('play', 1, 'old', 'old'), options);
      const a = await first;
      const b = await second;
      if (
        a.status !== 'complete' ||
        b.status !== 'complete' ||
        a.ack.runtimeArtifact?.status !== 'prepared' ||
        b.ack.runtimeArtifact?.status !== 'prepared'
      )
        throw new Error('Expected two runtime artifact leases.');
      expect(JSON.parse(a.ack.diagnostics[0]!.message)).toMatchObject({
        baseProjectionId: 'base',
        runtimePreparation: options,
        changes: { replacements: {}, removals: [] },
      });
      expect(JSON.parse(b.ack.diagnostics[0]!.message)).toMatchObject({
        baseProjectionId: 'play',
        changes: { replacements: {}, removals: [] },
      });
      expect(a.ack.runtimeArtifact.leaseId).not.toBe(b.ack.runtimeArtifact.leaseId);
      expect(await transport.releaseRuntimeArtifact(a.ack.runtimeArtifact.leaseId)).toBe(true);
      expect(await transport.releaseRuntimeArtifact(a.ack.runtimeArtifact.leaseId)).toBe(false);
      expect(await transport.releaseRuntimeArtifact(b.ack.runtimeArtifact.leaseId)).toBe(true);
      expect(await request(background)).toMatchObject({ baseProjectionId: 'play' });
    } finally {
      await transport.close();
    }
  });

  it('preempts dispatched validation for Play and resumes it on the acknowledged base', async () => {
    const transport = worker();
    try {
      await request(transport.validate(projection('base', 1, 'old', 'old'), true));
      let backgroundDone = false;
      const background = transport
        .validate(projection('slow', 1, 'old', 'old'), true)
        .then((result) => {
          backgroundDone = true;
          return result;
        });
      await new Promise<void>((resolve) => setTimeout(resolve, 40));
      const play = await transport.prepareRuntime(projection('play', 1, 'old', 'old'), {
        shaderVariant: 'essl-300',
        previewLocale: null,
      });
      expect(backgroundDone).toBe(false);
      expect(play.status).toBe('complete');
      if (play.status !== 'complete') throw new Error('Expected Play');
      expect(JSON.parse(play.ack.diagnostics[0]!.message)).toMatchObject({
        baseProjectionId: 'slow',
      });
      expect(await request(background)).toMatchObject({ baseProjectionId: 'play' });
    } finally {
      await transport.close();
    }
  });

  it('runs explicit Tests ahead of active and queued readiness checks without losing them', async () => {
    const transport = worker();
    try {
      await request(transport.validate(projection('base', 1, 'old', 'old'), true));
      const order: string[] = [];
      const first = transport
        .requestTest(projection('slow-readiness', 1, 'old', 'old'), {
          testId: 'a',
          execute: false,
        })
        .then((result) => {
          order.push('a');
          return result;
        });
      await new Promise<void>((resolve) => setTimeout(resolve, 40));
      const second = transport
        .requestTest(projection('readiness-b', 1, 'old', 'old'), {
          testId: 'b',
          execute: false,
        })
        .then((result) => {
          order.push('b');
          return result;
        });
      const run = await transport.requestTest(projection('run', 1, 'old', 'old'), {
        testId: 'b',
        execute: true,
      });
      expect(run.status).toBe('complete');
      expect(order).toEqual([]);
      if (run.status !== 'complete') throw new Error('Expected Test execution');
      expect(JSON.parse(run.ack.diagnostics[0]!.message)).toMatchObject({
        baseProjectionId: 'slow-readiness',
      });
      for (const result of await Promise.all([first, second])) {
        expect(result).toMatchObject({
          status: 'complete',
          ack: { testResult: { status: 'ready' } },
        });
      }
      expect(order).toEqual(['a', 'b']);
    } finally {
      await transport.close();
    }
  });

  it('reassembles predictions beyond 16 MiB and retains the worker generation', async () => {
    const transport = worker();
    try {
      const result = await transport.validate(
        projection('large-prediction', 1, 'old', 'old'),
        true,
        true,
      );
      expect(result.status).toBe('complete');
      if (result.status !== 'complete') throw new Error('Expected prediction');
      expect(result.ack.prediction?.text).toBe('é'.repeat(9 * 1024 * 1024) + '終');
      expect(
        await request(transport.validate(projection('after-prediction', 1, 'old', 'old'), true)),
      ).toMatchObject({ baseProjectionId: 'large-prediction' });
    } finally {
      await transport.close();
    }
  });

  it('only materializes the latest settled projection', async () => {
    const transport = worker();
    const prepared: string[] = [];
    const prepare = (id: string, revision: number) => async (base: string | null) => {
      prepared.push(id);
      return projection(id, revision, id, id)(base);
    };
    try {
      const obsolete = transport.validate(prepare('obsolete', 1));
      const latest = transport.validate(prepare('latest', 2));
      expect(await obsolete).toEqual({ status: 'superseded' });
      expect((await request(latest)).targetProjectionId).toBe('latest');
      expect(prepared).toEqual(['latest']);
    } finally {
      await transport.close();
    }
  });

  it('coalesces pending revisions relative to the actual acknowledged projection', async () => {
    const transport = worker();
    try {
      const first = transport.validate(projection('first', 1, 'old', 'old'), true);
      const relevant = transport.validate(projection('relevant', 2, 'new', 'old'));
      const latest = transport.validate(projection('latest', 3, 'new', 'new'), true);
      expect(await relevant).toEqual({ status: 'superseded' });
      expect((await request(first)).baseProjectionId).toBeNull();
      expect(await request(latest)).toMatchObject({
        baseProjectionId: 'first',
        targetProjectionId: 'latest',
        changes: {
          replacements: {
            '/project/label': 'new',
            '/overlays/dialogue.yaml': 'new',
            '/sourceRevisions/dialogue.yaml': '3',
          },
          removals: [],
        },
      });
      expect(await request(transport.validate(projection('warm', 4, 'new', 'new')))).toMatchObject({
        baseProjectionId: 'latest',
        changes: {
          replacements: {},
          removals: [],
        },
      });
    } finally {
      await transport.close();
    }
  });

  it('reuses an acknowledged diagnostic batch by identity and rejects unknown identities', async () => {
    const transport = worker();
    try {
      const target = projection('retained', 1, 'same', 'same');
      const first = await transport.validate(target, true);
      const second = await transport.validate(target, true);
      if (first.status !== 'complete' || second.status !== 'complete')
        throw new Error('Expected complete validation');
      expect(first.ack.diagnostics).toHaveLength(1);
      expect(second.ack.diagnosticsUnchanged).toBe(true);
      expect(second.ack.diagnostics).toBe(first.ack.diagnostics);
      await expect(
        transport.validate(projection('wrong-diagnostic-id', 2, 'changed', 'same'), true),
      ).rejects.toThrow('diagnostic identity mismatch');
      const restarted = await transport.validate(target, true);
      if (restarted.status !== 'complete') throw new Error('Expected complete validation');
      expect(restarted.ack.diagnostics).toEqual(first.ack.diagnostics);
      expect(restarted.ack.diagnosticsUnchanged).toBeUndefined();
    } finally {
      await transport.close();
    }
  });

  it('supersedes publication without discarding an in-flight acknowledged generation', async () => {
    const transport = worker();
    try {
      await request(transport.validate(projection('first', 1, 'old', 'old'), true));
      const obsolete = transport.validate(projection('slow', 2, 'old', 'new'), true);
      // The running exchange has been dispatched on the already initialized child.
      await new Promise<void>((resolve) => setTimeout(resolve, 30));
      transport.supersede();
      expect(await obsolete).toEqual({ status: 'superseded' });
      expect(
        await request(transport.validate(projection('latest', 3, 'new', 'new'), true)),
      ).toMatchObject({ baseProjectionId: 'slow', targetProjectionId: 'latest' });
    } finally {
      await transport.close();
    }
  });

  it('prioritizes Test execution, cancels obsolete Tests and removes private reports', async () => {
    const transport = worker();
    const options = { testId: 'smoke', execute: true };
    try {
      await request(transport.validate(projection('base', 1, 'old', 'old'), true));
      const obsolete = transport.requestTest(projection('slow', 2, 'old', 'new'), options);
      await new Promise<void>((resolve) => setTimeout(resolve, 30));
      transport.supersede();
      expect(await obsolete).toEqual({ status: 'superseded' });
      const background = transport.validate(projection('background', 3, 'new', 'new'));
      const progress: number[] = [];
      const execution = transport.requestTest(
        projection('latest-test', 3, 'new', 'new'),
        options,
        (event) => progress.push(event.completed),
      );
      transport.supersedeValidation();
      expect(await background).toEqual({ status: 'superseded' });
      const result = await execution;
      if (result.status !== 'complete' || result.ack.testResult?.status !== 'executed')
        throw new Error('Expected a completed Test.');
      expect(JSON.parse(result.ack.diagnostics[0]!.message)).toMatchObject({
        baseProjectionId: 'slow',
        targetProjectionId: 'latest-test',
        testOperation: options,
      });
      expect(progress).toEqual([0, 1]);
      expect(result.testResponse?.report).toEqual({ id: 'smoke', passed: true });
      expect(existsSync(result.ack.testResult.responsePath)).toBe(false);
    } finally {
      await transport.close();
    }
  });

  it.each(['crash', 'oversized', 'hang'])(
    'fails closed and resynchronizes after %s',
    async (fault) => {
      const transport = worker(750);
      try {
        await request(transport.validate(projection('first', 1, 'old', 'old'), true));
        await expect(
          transport.validate(projection(fault, 2, 'new', 'old'), true),
        ).rejects.toThrow();
        const restarted = await request(
          transport.validate(projection('restart', 3, 'new', 'new'), true),
        );
        expect(restarted.baseProjectionId).toBeNull();
        expect(restarted.changes.replacements['/overlays/dialogue.yaml']).toBe('new');
      } finally {
        await transport.close();
      }
    },
  );

  it('settles pending work on close and rejects new work', async () => {
    const transport = worker();
    await request(transport.validate(projection('first', 1, 'old', 'old'), true));
    const pending = transport.validate(projection('pending', 2, 'new', 'old'));
    await transport.close();
    expect(await pending).toEqual({ status: 'superseded' });
    await expect(transport.validate(projection('closed', 3, 'new', 'new'))).rejects.toThrow(
      'closed',
    );
  });

  it('preserves the acknowledged base when native preparation fails before dispatch', async () => {
    const transport = worker();
    try {
      await request(transport.validate(projection('first', 1, 'old', 'old'), true));
      await expect(
        transport.validate(async () => {
          throw new Error('Native source fence changed');
        }, true),
      ).rejects.toThrow('Native source fence changed');
      expect(
        await request(transport.validate(projection('repaired', 3, 'new', 'new'), true)),
      ).toMatchObject({ baseProjectionId: 'first', targetProjectionId: 'repaired' });
    } finally {
      await transport.close();
    }
  });

  it('asks the native producer for a full offer when its acknowledged base is lost', async () => {
    const transport = worker();
    const bases: Array<string | null> = [];
    try {
      await request(transport.validate(projection('first', 1, 'old', 'old'), true));
      const next = projection('recovered', 2, 'new', 'new');
      const recovered = await request(
        transport.validate(async (base) => {
          bases.push(base);
          const offer = await next(base);
          return base === null
            ? offer
            : { ...offer, status: 'resync-required', projectionId: null };
        }, true),
      );
      expect(bases).toEqual(['first', null]);
      expect(recovered.baseProjectionId).toBeNull();
    } finally {
      await transport.close();
    }
  });

  it('transfers a logical request larger than one frame', async () => {
    const transport = worker(15000);
    try {
      const length = 34 * 1024 * 1024;
      const target = projection('large-request', 1, 'x'.repeat(length - 4) + '끝end', 'large');
      const result = await transport.validate(target, true);
      if (result.status !== 'complete') throw new Error('Expected complete validation');
      const witness = JSON.parse(result.ack.diagnostics[0]!.message);
      expect(witness.text).toBe(length);
      expect(witness.suffix).toBe('끝end');
      expect(witness.frameCount).toBeGreaterThan(1);
    } finally {
      await transport.close();
    }
  }, 20000);

  it.each(['oversized', 'response-limit'])(
    'preserves the payload limit diagnostic and resynchronizes after %s',
    async (fault) => {
      const transport = worker();
      try {
        await request(transport.validate(projection('first', 1, 'old', 'old'), true));
        await expect(
          transport.validate(projection(fault, 2, 'new', 'new'), true),
        ).rejects.toMatchObject({ code: 'editor.native-validation.payload-too-large' });
        expect(
          (await request(transport.validate(projection('restart', 3, 'new', 'new'), true)))
            .baseProjectionId,
        ).toBeNull();
      } finally {
        await transport.close();
      }
    },
  );
});
