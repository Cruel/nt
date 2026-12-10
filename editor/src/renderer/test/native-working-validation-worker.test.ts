import { describe, expect, it } from 'vite-plus/test';
import { NativeWorkingValidationWorker } from '../../main/services/native-working-validation-worker';
import type {
  WorkingValidationProjection,
  WorkingValidationRequest,
} from '../../shared/working-validation-worker-contract';

const fixture = String.raw`
let buffer = Buffer.alloc(0);
let acknowledged = null;
function reply(request, status, projection, diagnostics = [], extra = {}) {
  const payload = Buffer.from(JSON.stringify({
    protocolVersion: 1, requestId: request.requestId ?? '',
    status, acknowledgedProjectionId: projection, diagnostics, ...extra,
  }));
  const header = Buffer.alloc(4);
  header.writeUInt32BE(payload.length);
  process.stdout.write(header.subarray(0, 2));
  process.stdout.write(header.subarray(2));
  process.stdout.write(payload);
}
process.stdin.on('data', (chunk) => {
  buffer = Buffer.concat([buffer, chunk]);
  while (buffer.length >= 4 && buffer.length >= 4 + buffer.readUInt32BE()) {
    const size = buffer.readUInt32BE();
    const request = JSON.parse(buffer.subarray(4, 4 + size));
    buffer = buffer.subarray(4 + size);
    if (request.type === 'init') {
      reply(request, 'ok', null);
      continue;
    }
    if (request.targetProjectionId === 'crash') process.exit(11);
    if (request.targetProjectionId === 'hang') continue;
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

function projection(
  id: string,
  revision: number,
  text: string,
  label: string,
): WorkingValidationProjection {
  return {
    workingRevision: revision,
    projectionId: id,
    semanticValid: true,
    entrypointConfigured: true,
    sourceWatchEpoch: 1,
    domains: {
      completeProject: { digest: label, data: { label } },
      sourceRevisions: { digest: text, data: { 'dialogue.yaml': text } },
      overlays: { digest: text, data: { 'dialogue.yaml': text } },
      deletions: { digest: 'none', data: [] },
    },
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
  it('only materializes the latest settled projection', async () => {
    const transport = worker();
    const prepared: string[] = [];
    const prepare = (id: string, revision: number) => async () => {
      prepared.push(id);
      return projection(id, revision, id, id);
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
        domains: {
          completeProject: { digest: 'new' },
          overlays: { digest: 'new' },
          sourceRevisions: { digest: 'new' },
          deletions: 'unchanged',
        },
      });
      expect(await request(transport.validate(projection('warm', 4, 'new', 'new')))).toMatchObject({
        baseProjectionId: 'latest',
        domains: {
          completeProject: 'unchanged',
          sourceRevisions: 'unchanged',
          overlays: 'unchanged',
          deletions: 'unchanged',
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

  it('supersedes a running validation without waiting for its watchdog', async () => {
    const transport = worker();
    try {
      await request(transport.validate(projection('first', 1, 'old', 'old'), true));
      const obsolete = transport.validate(projection('hang', 2, 'old', 'new'), true);
      // The running exchange has been dispatched on the already initialized child.
      await new Promise<void>((resolve) => setImmediate(resolve));
      transport.supersede();
      expect(await obsolete).toEqual({ status: 'superseded' });
      expect(
        await request(transport.validate(projection('latest', 3, 'new', 'new'), true)),
      ).toMatchObject({ baseProjectionId: null, targetProjectionId: 'latest' });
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
        expect(restarted.domains.overlays).toEqual({
          digest: 'new',
          data: { 'dialogue.yaml': 'new' },
        });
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

  it.each(['request-limit', 'oversized', 'response-limit'])(
    'preserves the payload limit diagnostic and resynchronizes after %s',
    async (fault) => {
      const transport = worker();
      try {
        await request(transport.validate(projection('first', 1, 'old', 'old'), true));
        const text = fault === 'request-limit' ? 'x'.repeat(32 * 1024 * 1024) : 'new';
        await expect(
          transport.validate(projection(fault, 2, text, 'new'), true),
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
