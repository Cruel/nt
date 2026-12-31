import path from 'node:path';
import { readFile, realpath } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { Worker, type WorkerOptions } from 'node:worker_threads';
import type { WorkingValidationOffer } from '../../shared/working-validation-worker-contract';
import { WorkingValidationError } from './working-validation-error';
import {
  nativeAuthoringEventSchema,
  assertPatchAck,
  assertNativeSemanticGraphReply,
  type NativeSemanticGraph,
  type NativeSemanticGraphReply,
  type NativeSpeechTextReply,
  type PatchAck,
  type NativeAuthoringCleanValidation,
  type NativeAuthoringWorkingValidation,
  type NativeAuthoringCommand,
  type NativeAuthoringEvent,
  type NativeAuthoringPreparation,
  type NativeFocusedWorkingPreparation,
  type nativeWorkingDiagnosticLocationsSchema,
} from './native-authoring-worker-contract';
import type { z } from 'zod';
import type { ActiveProjectSessionService } from './active-project-session-service';

type Event = NativeAuthoringEvent;
type Snapshot = Extract<Event, { type: 'snapshot' }>;
type Delta = Extract<Event, { type: 'delta' }>;
type Response = Extract<Event, { type: 'response' }>;
type Located = z.infer<typeof nativeWorkingDiagnosticLocationsSchema>;
type Command = NativeAuthoringCommand extends infer T
  ? T extends NativeAuthoringCommand
    ? Omit<T, 'requestId'>
    : never
  : never;
interface WorkerTransport {
  on(event: 'message', listener: (message: unknown) => void): this;
  on(event: 'error', listener: (error: Error) => void): this;
  on(event: 'exit', listener: (code: number) => void): this;
  postMessage(value: unknown): void;
  terminate(): Promise<number>;
}

interface OpenSession {
  worker: WorkerTransport;
  exited: boolean;
  sessionId: string;
  generation: number;
  ready: boolean;
  sequence: number;
  requestId: number;
  pending: Map<
    number,
    {
      resolve: (value: Response['result']) => void;
      reject: (error: Error) => void;
      command: Command;
    }
  >;
  startResolve: (event: Snapshot) => void;
  startReject: (error: Error) => void;
}

export interface NativeAuthoringSessionOptions {
  addonPath: string;
  workerScript?: string;
  pollIntervalMs?: number;
  createWorker?: (script: string, options: WorkerOptions) => WorkerTransport;
}

/**
 * Opt-in certification bridge. Only the trusted main admission controller
 * can expose guarded native operations to preload/renderer IPC. The trusted
 * main-owned active session is the only source of the worker's filesystem root.
 */
export class NativeAuthoringSessionBridge {
  private sourceHasher?: {
    sourceRevision(bytes: Buffer): string;
    exchangeWorkingSource(stage: string, target: string, backup: string): string;
  };
  private current: OpenSession | null = null;
  private generation = 0;
  private readonly terminations = new Set<Promise<void>>();
  private readonly subscribers = new Set<(delta: Delta) => void>();
  private readonly failures = new Set<(error: Error) => void>();

  constructor(
    private readonly authority: Pick<
      ActiveProjectSessionService,
      'requireActiveProjectRoot' | 'isCurrent'
    >,
    private readonly options: NativeAuthoringSessionOptions,
  ) {}

  /** The same pinned native algorithm used by SourceAuthority, without a
   * second JavaScript digest implementation or an extra filesystem read. */
  sourceRevision(bytes: Uint8Array): string {
    this.sourceHasher ??= createRequire(this.options.addonPath)(this.options.addonPath) as {
      sourceRevision(bytes: Buffer): string;
      exchangeWorkingSource(stage: string, target: string, backup: string): string;
    };
    return this.sourceHasher.sourceRevision(Buffer.from(bytes));
  }

  /** Atomic replace-with-retained-old-file for the main-owned working-source
   * publisher. The renderer never supplies paths or invokes this operation. */
  exchangeWorkingSource(stage: string, target: string, backup: string): string {
    this.sourceHasher ??= createRequire(this.options.addonPath)(this.options.addonPath) as {
      sourceRevision(bytes: Buffer): string;
      exchangeWorkingSource(stage: string, target: string, backup: string): string;
    };
    return this.sourceHasher.exchangeWorkingSource(stage, target, backup);
  }

  /** Read only the one admitted text owner being recovered. Native staging
   * independently verifies these bytes again before accepting the overlay. */
  async currentTextSourceRevision(relativePath: string): Promise<string> {
    const state = this.current;
    if (!state?.ready || !this.authority.isCurrent(state.sessionId))
      throw new Error('Native Project session is unavailable for text recovery.');
    if (
      !relativePath ||
      path.posix.isAbsolute(relativePath) ||
      relativePath.split('/').some((part) => !part || part === '.' || part === '..') ||
      relativePath.includes('\\')
    )
      throw new Error('Invalid native text recovery path.');
    const root = await realpath(this.authority.requireActiveProjectRoot(state.sessionId));
    const candidate = path.join(root, relativePath);
    let source: string;
    try {
      source = await realpath(candidate);
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code !== 'ENOENT') throw error;
      source = path.join(await realpath(path.dirname(candidate)), path.basename(candidate));
    }
    const inside = path.relative(root, source);
    if (!inside || inside === '..' || inside.startsWith(`..${path.sep}`) || path.isAbsolute(inside))
      throw new Error('Native text recovery source escaped the Project.');
    let bytes: Buffer;
    try {
      bytes = await readFile(source);
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code === 'ENOENT') return 'absent';
      throw error;
    }
    if (bytes.length > 4 * 1024 * 1024)
      throw new Error('Native text recovery source exceeds the supported size.');
    return this.sourceRevision(bytes);
  }

  subscribe(handler: (delta: Delta) => void): () => void {
    this.subscribers.add(handler);
    return () => this.subscribers.delete(handler);
  }

  onFailure(handler: (error: Error) => void): () => void {
    this.failures.add(handler);
    return () => this.failures.delete(handler);
  }

  open(projectSessionId: string): Promise<Snapshot> {
    // Authorization precedes Worker construction and is checked again for every reply.
    let root: string;
    try {
      root = this.authority.requireActiveProjectRoot(projectSessionId);
    } catch (error) {
      return Promise.reject(error);
    }
    this.close();
    const generation = ++this.generation;
    const script =
      this.options.workerScript ??
      path.join(__dirname, '../authoring-worker/native-authoring-worker.cjs');
    const create =
      this.options.createWorker ??
      ((filename: string, options: WorkerOptions) => new Worker(filename, options));
    return new Promise<Snapshot>((resolve, reject) => {
      let worker: WorkerTransport;
      try {
        worker = create(script, {
          workerData: {
            root,
            sessionId: projectSessionId,
            generation,
            addonPath: this.options.addonPath,
            pollIntervalMs: this.options.pollIntervalMs ?? 200,
          },
        });
      } catch (error) {
        reject(error);
        return;
      }
      const state: OpenSession = {
        worker,
        exited: false,
        sessionId: projectSessionId,
        generation,
        ready: false,
        sequence: 0,
        requestId: 0,
        pending: new Map(),
        startResolve: resolve,
        startReject: reject,
      };
      this.current = state;
      worker.on('message', (raw) => this.receive(state, raw));
      worker.on('error', (error) => this.fail(state, error));
      worker.on('exit', (code) => {
        state.exited = true;
        this.fail(state, new Error(`Native Project worker exited (${code}).`));
      });
    });
  }

  request(
    command: Extract<Command, { operation: 'prepareWorking' }>,
  ): Promise<NativeAuthoringPreparation>;
  request(
    command: Extract<Command, { operation: 'prepareCompleteWorking' }>,
  ): Promise<NativeAuthoringPreparation>;
  request(
    command: Extract<Command, { operation: 'prepareFocusedWorking' }>,
  ): Promise<NativeFocusedWorkingPreparation>;
  request(
    command: Extract<Command, { operation: 'semanticGraph' }> & {
      knownGraphGeneration?: undefined;
    },
  ): Promise<NativeSemanticGraph>;
  request(
    command: Extract<Command, { operation: 'semanticGraph' }>,
  ): Promise<NativeSemanticGraphReply>;
  request(command: Extract<Command, { operation: 'speechText' }>): Promise<NativeSpeechTextReply>;
  request(
    command: Extract<Command, { operation: 'validateClean' }>,
  ): Promise<NativeAuthoringCleanValidation>;
  request(
    command: Extract<Command, { operation: 'validateWorking' }>,
  ): Promise<NativeAuthoringWorkingValidation>;
  request(
    command: Extract<Command, { operation: 'workingValidationProjection' }>,
  ): Promise<WorkingValidationOffer>;
  request(command: Extract<Command, { operation: 'locateWorkingDiagnostics' }>): Promise<Located>;
  request(command: Extract<Command, { operation: 'patch' }>): Promise<PatchAck>;
  request(
    command: Exclude<
      Command,
      {
        operation:
          | 'prepareWorking'
          | 'prepareCompleteWorking'
          | 'prepareFocusedWorking'
          | 'validateClean'
          | 'validateWorking'
          | 'workingValidationProjection'
          | 'locateWorkingDiagnostics'
          | 'semanticGraph'
          | 'speechText'
          | 'patch';
      }
    >,
  ): Promise<
    Exclude<
      Response['result'],
      | NativeAuthoringPreparation
      | NativeFocusedWorkingPreparation
      | NativeAuthoringCleanValidation
      | NativeAuthoringWorkingValidation
      | WorkingValidationOffer
      | Located
      | NativeSpeechTextReply
      | PatchAck
    >
  >;
  async request(command: Command): Promise<Response['result']> {
    const state = this.current;
    if (!state || !state.ready || !this.authority.isCurrent(state.sessionId))
      throw new Error('Native Project session is unavailable or stale.');
    const requestId = ++state.requestId;
    return new Promise<Response['result']>((resolve, reject) => {
      state.pending.set(requestId, { resolve, reject, command });
      try {
        state.worker.postMessage({ ...command, requestId });
      } catch (error) {
        state.pending.delete(requestId);
        reject(error);
      }
    });
  }

  close(): void {
    const old = this.current;
    if (!old) return;
    this.current = null;
    this.generation++;
    this.release(old, new Error('Native Project session closed or superseded.'));
  }

  /** Close synchronously to revoke the session, then wait for native handles to be released. */
  async closeAndWait(): Promise<void> {
    this.close();
    await Promise.all(
      [...this.terminations].map((termination) => termination.catch(() => undefined)),
    );
  }

  private receive(state: OpenSession, raw: unknown): void {
    if (!this.owns(state)) return;
    const parsed = nativeAuthoringEventSchema.safeParse(raw);
    if (!parsed.success) {
      this.fail(state, new Error('Invalid native Project worker event.'));
      return;
    }
    const event = parsed.data;
    if (event.sessionId !== state.sessionId || event.generation !== state.generation) {
      this.fail(state, new Error('Native Project worker identity mismatch.'));
      return;
    }
    if (event.type === 'failure') {
      this.fail(state, new Error(event.error));
    } else if (event.type === 'snapshot') {
      if (state.ready) {
        this.fail(state, new Error('Duplicate initial native Project snapshot.'));
        return;
      }
      state.ready = true;
      state.startResolve(event);
    } else if (event.type === 'delta') {
      if (!state.ready || event.sequence !== state.sequence + 1) {
        this.fail(state, new Error('Out-of-order native Project delta.'));
        return;
      }
      state.sequence = event.sequence;
      for (const listener of this.subscribers) {
        try {
          listener(event);
        } catch {
          /* Subscribers must not break worker ownership. */
        }
      }
    } else {
      const pending = state.pending.get(event.requestId);
      // Only detached semantic validation may be bypassed by later
      // replies. All other commands retain their original ordered contract.
      const blocked = [...state.pending].some(
        ([id, request]) => id < event.requestId && request.command.operation !== 'validateWorking',
      );
      if (!state.ready || !pending || blocked) {
        this.fail(state, new Error('Out-of-order native Project response.'));
        return;
      }
      if (event.type === 'requestFailure') {
        if (
          !['validateWorking', 'workingValidationProjection', 'locateWorkingDiagnostics'].includes(
            pending.command.operation,
          )
        ) {
          this.fail(state, new Error('Unexpected native validation request failure.'));
          return;
        }
        state.pending.delete(event.requestId);
        pending.reject(new WorkingValidationError(event.code, event.error));
        return;
      }
      // The graph DTO is independently scoped inside the response envelope;
      // a stale/cross-Project payload must not be admitted merely because
      // the worker transport's outer event header is current.
      const result = event.result;
      const projectionReply = result !== null && 'projectionId' in result && 'payload' in result;
      if (pending.command.operation === 'workingValidationProjection' || projectionReply) {
        if (
          pending.command.operation !== 'workingValidationProjection' ||
          !projectionReply ||
          result.workingRevision !== pending.command.expectedRevision ||
          result.baseProjectionId !== pending.command.baseProjectionId
        ) {
          this.fail(state, new Error('Native working validation projection identity mismatch.'));
          return;
        }
      }
      const locatedReply = result !== null && 'projectionId' in result && 'diagnostics' in result;
      if (pending.command.operation === 'locateWorkingDiagnostics' || locatedReply) {
        if (
          pending.command.operation !== 'locateWorkingDiagnostics' ||
          !locatedReply ||
          result.workingRevision !== pending.command.expectedRevision ||
          result.projectionId !== pending.command.projectionId
        ) {
          this.fail(state, new Error('Unexpected native working diagnostic locations response.'));
          return;
        }
      }
      const patchAck = result !== null && 'baseWorkingRevision' in result;
      if (pending.command.operation === 'patch' || patchAck) {
        try {
          if (pending.command.operation !== 'patch' || !patchAck)
            throw new Error('Native worker returned an unexpected PatchAck response.');
          assertPatchAck(
            result,
            pending.command.expectedRevision,
            pending.command.knownDiagnosticsGeneration,
          );
        } catch (error) {
          this.fail(state, error instanceof Error ? error : new Error(String(error)));
          return;
        }
      }
      const speechReply = result !== null && 'speechText' in result;
      if ((pending.command.operation === 'speechText') !== speechReply) {
        this.fail(state, new Error('Unexpected native speech text response.'));
        return;
      }
      const graphReply = result !== null && 'graphGeneration' in result && 'mode' in result;
      const focusedReply = result !== null && 'localizedAssets' in result;
      if (pending.command.operation === 'prepareFocusedWorking' || focusedReply) {
        if (
          pending.command.operation !== 'prepareFocusedWorking' ||
          !focusedReply ||
          (result.accepted && result.workingRevision !== pending.command.expectedRevision)
        ) {
          this.fail(state, new Error('Native focused working preparation identity mismatch.'));
          return;
        }
      }
      if (pending.command.operation === 'semanticGraph' || graphReply) {
        try {
          if (
            pending.command.operation !== 'semanticGraph' ||
            !graphReply ||
            result.projectSessionId !== state.sessionId ||
            result.generation !== state.generation
          )
            throw new Error('Native Project semantic graph identity mismatch.');
          assertNativeSemanticGraphReply(
            result,
            pending.command.expectedRevision,
            pending.command.knownGraphGeneration,
          );
        } catch (error) {
          this.fail(state, error instanceof Error ? error : new Error(String(error)));
          return;
        }
      }
      state.pending.delete(event.requestId);
      pending.resolve(event.result);
    }
  }

  private owns(state: OpenSession): boolean {
    if (this.current !== state || state.generation !== this.generation) return false;
    if (!this.authority.isCurrent(state.sessionId)) {
      this.close();
      return false;
    }
    return true;
  }

  private fail(state: OpenSession, error: Error): void {
    if (this.current !== state) return;
    this.current = null;
    this.generation++;
    this.release(state, error);
    for (const listener of this.failures) {
      try {
        listener(error);
      } catch {
        /* Failure reporting is best effort. */
      }
    }
  }

  private release(state: OpenSession, error: Error): void {
    if (!state.ready) state.startReject(error);
    for (const pending of state.pending.values()) pending.reject(error);
    state.pending.clear();
    const termination = new Promise<void>((resolve) => {
      if (state.exited) {
        resolve();
        return;
      }
      let finished = false;
      const complete = () => {
        if (finished) return;
        finished = true;
        clearTimeout(fallback);
        resolve();
      };
      // Keep a bounded fallback for a wedged or older worker that does not
      // understand shutdown. Normal close must not interrupt a native call.
      const fallback = setTimeout(() => {
        void state.worker
          .terminate()
          .catch(() => undefined)
          .then(complete);
      }, 5000);
      state.worker.on('exit', complete);
      try {
        state.worker.postMessage({ type: 'shutdown' });
      } catch {
        void state.worker
          .terminate()
          .catch(() => undefined)
          .then(complete);
      }
    });
    this.terminations.add(termination);
    void termination.then(
      () => this.terminations.delete(termination),
      () => this.terminations.delete(termination),
    );
  }
}
