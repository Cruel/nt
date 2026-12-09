// Real Node-API editor resident used by the cross-host cache election test.
import { createRequire } from 'node:module';
import { createInterface } from 'node:readline';
import { spawnSync } from 'node:child_process';

const require = createRequire(import.meta.url);
const native = require(process.argv[2]);
const handle = native.open(process.argv[3]);
const cli = process.argv[4];
native.startCacheMaintenance(handle);
const send = (value) => process.stdout.write(`${JSON.stringify(value)}\n`);
send({ ready: true });

for await (const command of createInterface({ input: process.stdin })) {
  try {
    switch (command) {
      case 'tick':
        native.observe(handle);
        native.maintainCache(handle);
        send({ ok: true });
        break;
      case 'validate': {
        const result = JSON.parse(native.validateClean(handle));
        send({ ok: true, valid: result.valid, cacheHit: result.cacheHit,
               diagnostics: result.diagnostics });
        break;
      }
      case 'working-validate': {
        const revision = () => JSON.parse(native.snapshot(handle)).workingRevision;
        const setLabel = (value) => {
          const response = JSON.parse(native.patch(handle, revision(), JSON.stringify([
            { operation: 'replace', path: '/rooms/start/label', value },
          ])));
          if (!response.accepted) throw new Error(response.error);
        };
        setLabel('Unsaved concurrent validation');
        try {
          const p = JSON.parse(native.workingValidationProjection(handle, revision()));
          const frame = (message) => {
            const bytes = Buffer.from(JSON.stringify(message));
            const header = Buffer.alloc(4);
            header.writeUInt32BE(bytes.length);
            return Buffer.concat([header, bytes]);
          };
          const run = spawnSync(cli, ['__editor-native', 'working-validation-worker'], {
            input: Buffer.concat([
              frame({ protocolVersion: 1, type: 'init', projectRoot: process.argv[3], sessionId: 'interop' }),
              frame({
                protocolVersion: 1, type: 'validate', requestId: 'working',
                baseProjectionId: null, targetProjectionId: p.projectionId,
                workingRevision: p.workingRevision, semanticValid: p.semanticValid,
                entrypointConfigured: p.entrypointConfigured,
                sourceWatchEpoch: p.sourceWatchEpoch, domains: p.domains,
              }),
              frame({ protocolVersion: 1, type: 'shutdown' }),
            ]),
            maxBuffer: 16 * 1024 * 1024,
            timeout: 30000,
          });
          if (run.status !== 0) throw new Error(run.stderr.toString());
          const responses = [];
          for (let at = 0; at < run.stdout.length;) {
            const size = run.stdout.readUInt32BE(at);
            responses.push(JSON.parse(run.stdout.subarray(at + 4, at + 4 + size).toString()));
            at += 4 + size;
          }
          const reply = responses[1];
          if (responses.length !== 2 || reply.status !== 'ok' || reply.acknowledgedProjectionId !== p.projectionId)
            throw new Error(JSON.stringify(responses));
          const diagnostics = JSON.parse(native.locateWorkingDiagnostics(
            handle, p.workingRevision, p.projectionId, JSON.stringify(reply.diagnostics),
          ));
          send({ ok: true, valid: p.semanticValid, diagnostics });
        } finally {
          setLabel('Start');
        }
        break;
      }
      case 'close':
        native.close(handle);
        send({ ok: true });
        process.exit(0);
        break;
      default:
        throw new Error(`Unknown command: ${command}`);
    }
  } catch (error) {
    send({ ok: false, error: String(error) });
  }
}
native.close(handle);
