import { createRequire } from 'node:module';
import { parentPort, workerData } from 'node:worker_threads';
import { workingValidationOfferSchema } from '../../shared/working-validation-worker-contract';
import { workingValidationFailureCode } from './working-validation-error';
import {
  nativeAuthoringCleanValidationSchema,
  nativeAuthoringWorkingValidationSchema,
  nativeAuthoringDiagnosticSchema,
  nativeAuthoringCommandSchema,
  nativeAuthoringObservationSchema,
  nativeAuthoringResultSchema,
  nativePatchAckSchema,
  assertPatchAck,
  nativeSaveUnitPathsSchema,
  nativeSpeechTextReplySchema,
  nativeAuthoringPreparationSchema,
  nativeFocusedWorkingPreparationSchema,
  nativeAuthoringSnapshotSchema,
  nativeSemanticGraphReplySchema,
  assertNativeSemanticGraphReply,
  type NativeAuthoringEvent,
} from './native-authoring-worker-contract';

interface NativeBinding {
  resolveSaveUnits(handle: unknown, revision: number, ids: string): string;
  open(root: string): unknown;
  close(handle: unknown): void;
  snapshot(handle: unknown): string;
  validateClean(handle: unknown): string;
  validateWorking(handle: unknown, revision: number): string;
  validateWorkingDetached(handle: unknown, revision: number): string | Promise<string>;
  workingValidationGeneration(
    handle: unknown,
    revision: number,
    base: string | null,
  ): {
    metadata: string;
    payload: Uint8Array;
  };
  locateWorkingDiagnostics(
    handle: unknown,
    revision: number,
    projectionId: string,
    diagnostics: string,
  ): string;
  inspect(handle: unknown, owner: string): string;
  reconcile(handle: unknown, owner: string): string;
  recoverOwner(
    handle: unknown,
    revision: number,
    owner: string,
    diskRevision: string,
    baseline: string,
    working: string,
  ): string;
  useDisk(handle: unknown, revision: number, owner: string, paths?: string): string;
  saveOwners(
    handle: unknown,
    revision: number,
    owners: string,
    keepMine: boolean,
    comments: string,
    paths?: string,
    textPaths?: string,
    assetTransition?: string,
    saveMode?: string,
  ): string;
  mutateSourceDirectory(
    handle: unknown,
    revision: number,
    kind: string,
    from: string,
    to: string,
  ): string;
  restoreConflicts(handle: unknown, revision: number, conflicts: string): string;
  useDiskOwners(handle: unknown, revision: number, paths: string): string;
  observe(handle: unknown): string;
  hint(handle: unknown, path: string): void;
  coverageLost(handle: unknown): void;
  patch(
    handle: unknown,
    revision: number,
    operations: string,
    preconditions?: string,
    layoutCopySources?: string,
    knownDiagnosticsGeneration?: number,
  ): string;
  save(handle: unknown, revision: string): string;
  prepareWorking(handle: unknown, revision: number, testId: string): string;
  prepareFocusedWorking(handle: unknown, revision: number, request: string): string;
  prepareCompleteWorking(
    handle: unknown,
    revision: number,
    testId: string,
    editorProjection: boolean,
  ): string;
  semanticGraph(handle: unknown, revision: number, knownGraphGeneration?: number): string;
  speechText(
    handle: unknown,
    revision: number,
    assetId: string,
    dialogue: string,
    line: string,
    voiceCue: string,
    textLocale: string,
  ): string;
  stageTextSource(
    handle: unknown,
    revision: number,
    path: string,
    text: string,
    diskPrecondition?: string,
  ): string;
  recoverDeletedTextSource(
    handle: unknown,
    revision: number,
    path: string,
    text: string,
    diskPrecondition: 'absent',
  ): string;
  saveTextSources(handle: unknown, revision: number, paths: string, preconditions: string): string;
}

interface WorkerStartup {
  addonPath: string;
  root: string;
  sessionId: string;
  generation: number;
  pollIntervalMs: number;
}

const parent = parentPort!;
if (!parent) throw new Error('Native authoring worker requires a parent.');
const start = workerData as WorkerStartup;
const identity = { sessionId: start.sessionId, generation: start.generation };
const send = (event: NativeAuthoringEvent) => {
  if (event.type === 'response' && event.result && 'payload' in event.result) {
    // The addon allocates a dedicated ArrayBuffer. Transfer its ownership,
    // rather than structured-cloning the native generation bytes.
    parent.postMessage(event, [event.result.payload.buffer as ArrayBuffer]);
  } else parent.postMessage(event);
};
let handle: unknown;
let binding: NativeBinding | undefined;
let stopped = false;
let sequence = 0;
let lastStatus: string | null = null;
let validationQueue: Promise<unknown> = Promise.resolve();

function fail(error: unknown) {
  if (stopped) return;
  send({ ...identity, type: 'failure', error: String(error) });
  shutdown();
}

function shutdown() {
  if (stopped) return;
  stopped = true;
  clearInterval(poller);
  try {
    if (binding && handle !== undefined) binding.close(handle);
  } finally {
    handle = undefined;
    parent.close();
  }
}

function observe() {
  if (!binding || handle === undefined) throw new Error('Native session is unavailable.');
  const observation = nativeAuthoringObservationSchema.parse(JSON.parse(binding.observe(handle)));
  const changedSourcePaths = [
    ...new Set([...observation.added, ...observation.changed, ...observation.removed]),
  ].sort();
  const changedRecords = [
    ...new Set(
      changedSourcePaths
        .map((value) => {
          const match = /^records\/([a-z]+)\/([a-z0-9-]+)\.yaml$/u.exec(value);
          return match ? `${match[1]}/${match[2]}` : value === 'project.yaml' ? 'project' : '';
        })
        .filter(Boolean),
    ),
  ].sort();
  const status = JSON.stringify({
    authoritative: observation.authoritative,
    scopedAuthority: observation.scopedAuthority,
    error: observation.error,
    invalidSources: observation.invalidSources,
    recordDiagnostics: observation.recordDiagnostics,
  });
  const firstUnhealthy =
    lastStatus === null && (!observation.authoritative || observation.invalidSources.length > 0);
  const statusChanged = lastStatus !== null && status !== lastStatus;
  lastStatus = status;
  if (changedSourcePaths.length || statusChanged || firstUnhealthy) {
    sequence++;
    send({ ...identity, type: 'delta', sequence, observation, changedRecords, changedSourcePaths });
  }
  return observation;
}

// JS and native operations are serialized on this dedicated worker's event loop.
// The native observer verifies exact source bytes; OS notifications are only hints.
// Zero explicitly disables background polling for deterministic command-driven
// certification. Normal editor sessions always request a positive interval.
const poller =
  start.pollIntervalMs === 0
    ? undefined
    : setInterval(
        () => {
          try {
            if (!stopped) {
              observe();
            }
          } catch (error) {
            fail(error);
          }
        },
        Math.max(50, start.pollIntervalMs),
      );

try {
  binding = createRequire(start.addonPath)(start.addonPath) as NativeBinding;
  handle = binding.open(start.root);
  const snapshot = nativeAuthoringSnapshotSchema.parse(JSON.parse(binding.snapshot(handle)));
  send({ ...identity, type: 'snapshot', sequence: 0, snapshot });
} catch (error) {
  fail(error);
}

parent.on('message', async (raw: unknown) => {
  // Process shutdown after the current synchronous native operation, instead
  // of forcibly terminating a worker inside the C++ addon on Windows.
  if (raw && typeof raw === 'object' && 'type' in raw && raw.type === 'shutdown') {
    shutdown();
    return;
  }
  if (stopped || !binding || handle === undefined) return;
  let validationRequestId: number | undefined;
  try {
    const command = nativeAuthoringCommandSchema.parse(raw);
    if (
      command.operation === 'validateWorking' ||
      command.operation === 'workingValidationProjection' ||
      command.operation === 'locateWorkingDiagnostics'
    )
      validationRequestId = command.requestId;
    let result: NativeAuthoringEvent & { type: 'response' };
    switch (command.operation) {
      case 'speechText':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeSpeechTextReplySchema.parse(
            JSON.parse(
              binding.speechText(
                handle,
                command.expectedRevision,
                command.assetId,
                command.key.dialogue,
                command.key.line,
                command.key.voiceCue,
                command.key.textLocale,
              ),
            ),
          ),
        };
        break;
      case 'semanticGraph': {
        const graph = nativeSemanticGraphReplySchema.parse({
          ...JSON.parse(
            command.knownGraphGeneration === undefined
              ? binding.semanticGraph(handle, command.expectedRevision)
              : binding.semanticGraph(
                  handle,
                  command.expectedRevision,
                  command.knownGraphGeneration,
                ),
          ),
          projectSessionId: start.sessionId,
          generation: start.generation,
        });
        assertNativeSemanticGraphReply(
          graph,
          command.expectedRevision,
          command.knownGraphGeneration,
        );
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: graph,
        };
        break;
      }
      case 'validateWorking': {
        const validate = validationQueue.then(() => {
          if (stopped || !binding || handle === undefined)
            throw new Error('Native authoring session closed.');
          return binding.validateWorkingDetached(handle, command.expectedRevision);
        });
        validationQueue = validate.catch(() => undefined);
        const response = await validate;
        if (stopped) return;
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringWorkingValidationSchema.parse(JSON.parse(response)),
        };
        break;
      }
      case 'workingValidationProjection': {
        const offer = binding.workingValidationGeneration(
          handle,
          command.expectedRevision,
          command.baseProjectionId,
        );
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: workingValidationOfferSchema.parse({
            ...JSON.parse(offer.metadata),
            payload: offer.payload,
          }),
        };
        break;
      }
      case 'locateWorkingDiagnostics':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: {
            workingRevision: command.expectedRevision,
            projectionId: command.projectionId,
            diagnostics: nativeAuthoringDiagnosticSchema
              .array()
              .parse(
                JSON.parse(
                  binding.locateWorkingDiagnostics(
                    handle,
                    command.expectedRevision,
                    command.projectionId,
                    JSON.stringify(command.diagnostics),
                  ),
                ),
              ),
          },
        };
        break;
      case 'validateClean':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringCleanValidationSchema.parse(
            JSON.parse(binding.validateClean(handle)),
          ),
        };
        break;
      case 'prepareFocusedWorking':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeFocusedWorkingPreparationSchema.parse(
            JSON.parse(
              binding.prepareFocusedWorking(
                handle,
                command.expectedRevision,
                JSON.stringify(command.request),
              ),
            ),
          ),
        };
        break;
      case 'prepareWorking':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringPreparationSchema.parse(
            JSON.parse(binding.prepareWorking(handle, command.expectedRevision, command.testId)),
          ),
        };
        break;
      case 'prepareCompleteWorking':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringPreparationSchema.parse(
            JSON.parse(
              binding.prepareCompleteWorking(
                handle,
                command.expectedRevision,
                command.testId,
                command.editorProjection,
              ),
            ),
          ),
        };
        break;
      case 'stageTextSource':
      case 'recoverDeletedTextSource':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(
              command.operation === 'recoverDeletedTextSource'
                ? binding.recoverDeletedTextSource(
                    handle,
                    command.expectedRevision,
                    command.path,
                    command.text,
                    'absent',
                  )
                : binding.stageTextSource(
                    handle,
                    command.expectedRevision,
                    command.path,
                    command.text,
                    ...(command.diskPrecondition !== undefined
                      ? ([command.diskPrecondition] as [string])
                      : ([] as [])),
                  ),
            ),
          ),
        };
        break;
      case 'saveTextSources':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(
              binding.saveTextSources(
                handle,
                command.expectedRevision,
                JSON.stringify(command.paths),
                JSON.stringify(command.diskPreconditions),
              ),
            ),
          ),
        };
        break;
      case 'observe':
        result = { ...identity, type: 'response', requestId: command.requestId, result: observe() };
        break;
      case 'hint':
        binding.hint(handle, command.path);
        result = { ...identity, type: 'response', requestId: command.requestId, result: null };
        break;
      case 'coverageLost':
        binding.coverageLost(handle);
        result = { ...identity, type: 'response', requestId: command.requestId, result: null };
        break;
      case 'inspect':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(binding.inspect(handle, command.owner)),
          ),
        };
        break;
      case 'reconcile':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(binding.reconcile(handle, command.owner)),
          ),
        };
        break;
      case 'recoverOwner':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(
              binding.recoverOwner(
                handle,
                command.expectedRevision,
                command.owner,
                command.diskRevision,
                JSON.stringify(command.baseline),
                JSON.stringify(command.working),
              ),
            ),
          ),
        };
        break;
      case 'useDisk':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(
              command.paths
                ? binding.useDisk(
                    handle,
                    command.expectedRevision,
                    command.owner,
                    JSON.stringify(command.paths),
                  )
                : binding.useDisk(handle, command.expectedRevision, command.owner),
            ),
          ),
        };
        break;
      case 'mutateSourceDirectory':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(
              binding.mutateSourceDirectory(
                handle,
                command.expectedRevision,
                command.kind,
                command.from,
                command.to,
              ),
            ),
          ),
        };
        break;
      case 'saveOwners':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(
              binding.saveOwners(
                handle,
                command.expectedRevision,
                JSON.stringify(command.owners),
                command.keepMine,
                command.comments,
                JSON.stringify(command.pathsByOwner ?? {}),
                JSON.stringify(command.textPaths ?? []),
                command.assetTransition ? JSON.stringify(command.assetTransition) : '',
                command.saveMode ?? 'journaled',
              ),
            ),
          ),
        };
        break;
      case 'resolveSaveUnits':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeSaveUnitPathsSchema.parse(
            JSON.parse(
              binding.resolveSaveUnits(
                handle,
                command.expectedRevision,
                JSON.stringify(command.saveUnitIds),
              ),
            ),
          ),
        };
        break;
      case 'restoreConflicts':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(
              binding.restoreConflicts(
                handle,
                command.expectedRevision,
                JSON.stringify(command.conflicts),
              ),
            ),
          ),
        };
        break;
      case 'useDiskOwners':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(
              binding.useDiskOwners(
                handle,
                command.expectedRevision,
                JSON.stringify(command.pathsByOwner),
              ),
            ),
          ),
        };
        break;
      case 'patch':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativePatchAckSchema.parse(
            JSON.parse(
              command.knownDiagnosticsGeneration !== undefined
                ? binding.patch(
                    handle,
                    command.expectedRevision,
                    JSON.stringify(command.patches),
                    JSON.stringify(command.diskPreconditions ?? {}),
                    JSON.stringify(command.layoutCopySources ?? {}),
                    command.knownDiagnosticsGeneration,
                  )
                : command.layoutCopySources
                  ? binding.patch(
                      handle,
                      command.expectedRevision,
                      JSON.stringify(command.patches),
                      JSON.stringify(command.diskPreconditions ?? {}),
                      JSON.stringify(command.layoutCopySources),
                    )
                  : command.diskPreconditions
                    ? binding.patch(
                        handle,
                        command.expectedRevision,
                        JSON.stringify(command.patches),
                        JSON.stringify(command.diskPreconditions),
                      )
                    : binding.patch(
                        handle,
                        command.expectedRevision,
                        JSON.stringify(command.patches),
                      ),
            ),
          ),
        };
        assertPatchAck(
          result.result as import('./native-authoring-worker-contract').PatchAck,
          command.expectedRevision,
          command.knownDiagnosticsGeneration,
        );
        break;
      case 'save':
        result = {
          ...identity,
          type: 'response',
          requestId: command.requestId,
          result: nativeAuthoringResultSchema.parse(
            JSON.parse(binding.save(handle, command.diskRevision)),
          ),
        };
        break;
    }
    send(result);
  } catch (error) {
    if (stopped) return;
    if (validationRequestId !== undefined) {
      send({
        ...identity,
        type: 'requestFailure',
        requestId: validationRequestId,
        code: workingValidationFailureCode(error),
        error: error instanceof Error ? error.message : String(error),
      });
    } else fail(error);
  }
});
