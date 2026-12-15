// Real read-only Node-API editor resident used by the cross-host cache test.
import { createRequire } from 'node:module';
import { createInterface } from 'node:readline';
import { spawnSync } from 'node:child_process';
import {
  WORKING_VALIDATION_MAX_REQUEST_BYTES,
  WORKING_VALIDATION_MAX_RESPONSE_BYTES,
  WORKING_VALIDATION_REQUEST_CONTINUATION,
  workingValidationOfferSchema,
  workingValidationRequestParts,
} from '../../editor/src/shared/working-validation-worker-contract.ts';
import { WorkingValidationResponseFrames } from '../../editor/src/main/services/working-validation-response-frames.ts';

const require = createRequire(import.meta.url);
const native = require(process.argv[2]);
const handle = native.open(process.argv[3]);
const cli = process.argv[4];
const send = (value) => process.stdout.write(`${JSON.stringify(value)}\n`);
send({ ready: true });

for await (const command of createInterface({ input: process.stdin })) {
  try {
    switch (command) {
      case 'tick':
        native.observe(handle);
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
          const offer = native.workingValidationGeneration(handle, revision(), null);
          const p = workingValidationOfferSchema.parse({
            ...JSON.parse(offer.metadata), payload: offer.payload,
          });
          if (p.status !== 'ok') throw new Error(offer.metadata);
          const frame = (parts) => {
            const chunks = [];
            for (const [index, bytes] of parts.entries()) {
              for (let offset = 0; offset < bytes.length;) {
                const size = Math.min(WORKING_VALIDATION_MAX_REQUEST_BYTES, bytes.length - offset);
                const end = offset + size;
                const header = Buffer.alloc(4);
                header.writeUInt32BE(size + (
                  end < bytes.length || index + 1 < parts.length
                    ? WORKING_VALIDATION_REQUEST_CONTINUATION : 0
                ));
                chunks.push(header, bytes.subarray(offset, end));
                offset = end;
              }
            }
            return Buffer.concat(chunks);
          };
          const control = (message) => frame([Buffer.from(JSON.stringify(message))]);
          const run = spawnSync(cli, ['__editor-native', 'working-validation-worker'], {
            input: Buffer.concat([
              control({ protocolVersion: 1, type: 'init', projectRoot: process.argv[3], sessionId: 'interop' }),
              frame(workingValidationRequestParts('working', p, false)),
              control({ protocolVersion: 1, type: 'shutdown' }),
            ]),
            maxBuffer: 16 * 1024 * 1024,
            timeout: 30000,
          });
          if (run.status !== 0) throw new Error(run.stderr.toString());
          const frames = new WorkingValidationResponseFrames(WORKING_VALIDATION_MAX_RESPONSE_BYTES);
          const responses = Array.from(frames.push(run.stdout), ({ payload }) => JSON.parse(payload));
          frames.finish();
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
