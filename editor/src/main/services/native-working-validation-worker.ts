import { spawn, type ChildProcessWithoutNullStreams } from 'node:child_process';
import { constants, setPriority, tmpdir } from 'node:os';
import { mkdtempSync, realpathSync, rmSync } from 'node:fs';
import { readFile, rm, realpath } from 'node:fs/promises';
import path from 'node:path';
import { resolveNovelTeaCliPath } from '../../shared/noveltea-cli-subprocess';
import { WorkingValidationError } from './working-validation-error';
import {
  WORKING_VALIDATION_MAX_REQUEST_BYTES,
  WORKING_VALIDATION_MAX_RESPONSE_BYTES,
  WORKING_VALIDATION_PROTOCOL_VERSION,
  WORKING_VALIDATION_REQUEST_CONTINUATION,
  workingValidationAckSchema,
  workingValidationRequestParts,
  workingTestResponseSchema,
  workingTestProgressSchema,
  type WorkingTestProgress,
  type WorkingValidationAck,
  type WorkingValidationProjection,
  type WorkingValidationOffer,
  type WorkingValidationRequest,
  type WorkingRuntimePreparation,
  type WorkingExportAssessmentRequest,
  type WorkingTestOperation,
  type WorkingTestResponse,
} from '../../shared/working-validation-worker-contract';

type Outcome =
  | {
      status: 'complete';
      ack: WorkingValidationAck;
      projection: WorkingValidationProjection;
      testResponse?: WorkingTestResponse;
    }
  | { status: 'superseded' };
type ProjectionPreparation = (
  baseProjectionId: string | null,
) => Promise<WorkingValidationOffer | null>;
type Job = {
  projection: ProjectionPreparation;
  includePrediction: boolean;
  runtimePreparation?: WorkingRuntimePreparation;
  exportAssessment?: WorkingExportAssessmentRequest;
  testOperation?: WorkingTestOperation;
  onTestProgress?: (progress: WorkingTestProgress) => void;
  resolve: (result: Outcome) => void;
  reject: (error: Error) => void;
  superseded?: boolean;
  cancelDispatched?: () => void;
};
type Connection = {
  child: ChildProcessWithoutNullStreams;
  artifactRoot: string;
  exited: Promise<void>;
  exchange?: {
    resolve: (ack: WorkingValidationAck) => void;
    reject: (error: Error) => void;
    progress?: (event: WorkingTestProgress) => void;
  };
  acknowledged: string | null;
  retainedDiagnostics?: Pick<WorkingValidationAck, 'diagnosticsId' | 'diagnostics'>;
  leases: Set<string>;
  failure?: Error;
  termination?: Promise<void>;
};
type Release = {
  connection: Connection;
  leaseId: string;
  resolve: (released: boolean) => void;
  reject: (error: Error) => void;
};

function delay(ms: number): Promise<void> {
  return new Promise((resolve) => {
    const timer = setTimeout(resolve, ms);
    timer.unref();
  });
}

/** One session owns one child, one coalesced speculative validation, and
 * demand-ordered explicit artifact operations. Only one exchange is active. */
export class NativeWorkingValidationWorker {
  private connection: Connection | null = null;
  private running = false;
  private active: Job | null = null;
  private pending: Job | null = null;
  private readonly explicit: Job[] = [];
  private readonly releases: Release[] = [];
  private settle: ReturnType<typeof setTimeout> | undefined;
  private closed = false;
  private drain: Promise<void> = Promise.resolve();
  private requestId = 0;

  constructor(
    private readonly root: string,
    private readonly sessionId: string,
    private readonly options: {
      executable?: string;
      watchdogMs?: number;
      runtimeWatchdogMs?: number;
      settleMs?: number;
      args?: string[];
    } = {},
  ) {}

  validate(
    projection: ProjectionPreparation,
    immediate = false,
    includePrediction = false,
  ): Promise<Outcome> {
    if (this.closed) return Promise.reject(new Error('Working validation Project closed.'));
    return new Promise((resolve, reject) => {
      this.pending?.resolve({ status: 'superseded' });
      this.pending = { projection, includePrediction, resolve, reject };
      if (this.settle) clearTimeout(this.settle);
      this.settle = undefined;
      if (immediate) this.pump();
      else {
        this.settle = setTimeout(() => {
          this.settle = undefined;
          this.pump();
        }, this.options.settleMs ?? 250);
      }
    });
  }

  prepareRuntime(
    projection: ProjectionPreparation,
    runtimePreparation: WorkingRuntimePreparation,
  ): Promise<Outcome> {
    if (this.closed) return Promise.reject(new Error('Working validation Project closed.'));
    return new Promise((resolve, reject) => {
      this.explicit.push({
        projection,
        runtimePreparation,
        includePrediction: false,
        resolve,
        reject,
      });
      this.pump();
    });
  }

  assessExport(
    projection: ProjectionPreparation,
    exportAssessment: WorkingExportAssessmentRequest,
  ): Promise<Outcome> {
    if (this.closed) return Promise.reject(new Error('Working validation Project closed.'));
    return new Promise((resolve, reject) => {
      this.explicit.push({
        projection,
        exportAssessment,
        includePrediction: false,
        resolve,
        reject,
      });
      this.pump();
    });
  }

  requestTest(
    projection: ProjectionPreparation,
    testOperation: WorkingTestOperation,
    onTestProgress?: (event: WorkingTestProgress) => void,
  ): Promise<Outcome> {
    if (this.closed) return Promise.reject(new Error('Working validation Project closed.'));
    return new Promise((resolve, reject) => {
      this.explicit.push({
        projection,
        testOperation,
        onTestProgress,
        includePrediction: false,
        resolve,
        reject,
      });
      this.pump();
    });
  }

  releaseRuntimeArtifact(leaseId: string): Promise<boolean> {
    const connection = this.connection;
    if (this.closed || !connection || !connection.leases.has(leaseId))
      return Promise.resolve(false);
    return new Promise((resolve, reject) => {
      this.releases.push({ connection, leaseId, resolve, reject });
      this.pump();
    });
  }

  cancelPending(): void {
    if (this.settle) clearTimeout(this.settle);
    this.settle = undefined;
    this.pending?.resolve({ status: 'superseded' });
    this.pending = null;
  }

  /** Promote a compatible pending generation without replacing its promise
   * or resetting the acknowledged native base. */
  prioritizePending(): void {
    if (this.settle) clearTimeout(this.settle);
    this.settle = undefined;
    this.pump();
  }

  /** The authoring revision no longer needs this result. A dispatched
   * generation may still be acknowledged; don't turn ordinary supersession
   * into a lost synchronization or restart a healthy worker. */
  supersede(): void {
    this.cancelPending();
    for (const job of this.explicit.splice(0)) job.resolve({ status: 'superseded' });
    this.supersedeActive();
  }

  /** A speculative refresh must not cancel explicit work for an otherwise
   * current authoring generation. Real edits still call supersede(). */
  supersedeValidation(): void {
    this.cancelPending();
    if (
      !this.active?.runtimePreparation &&
      !this.active?.testOperation &&
      !this.active?.exportAssessment
    )
      this.supersedeActive();
  }

  private supersedeActive(): void {
    const job = this.active;
    if (!job || job.superseded) return;
    job.superseded = true;
    job.resolve({ status: 'superseded' });
    if (!this.closed) job.cancelDispatched?.();
    // A preparation still in the authoring queue cannot be interrupted;
    // its eventual return must not dispatch work for the superseded job.
    // A true worker failure or watchdog expiry still terminates the
    // connection. Dispatched work cooperatively acknowledges the applied
    // generation even when its remaining validation stages are skipped.
  }

  private pump(): void {
    if (this.running || this.closed) return;
    const release = this.releases.shift();
    if (release) {
      this.running = true;
      this.drain = this.releaseOnConnection(release.connection, release.leaseId)
        .then(release.resolve)
        .catch(release.reject)
        .finally(() => {
          this.running = false;
          this.pump();
        });
      return;
    }
    const job = this.explicit.shift() ?? (this.settle ? null : this.pending);
    if (!job) return;
    if (job === this.pending) this.pending = null;
    this.running = true;
    this.active = job;
    this.drain = Promise.resolve()
      .then(async () => {
        const outcome = await this.run(job);
        if (
          (this.closed || job.superseded) &&
          outcome?.ack.runtimeArtifact?.status === 'prepared'
        ) {
          const connection = this.connection;
          if (connection)
            await this.releaseOnConnection(connection, outcome.ack.runtimeArtifact.leaseId);
        }
        job.resolve(this.closed || job.superseded || !outcome ? { status: 'superseded' } : outcome);
      })
      .catch((error: unknown) => {
        if (!job.superseded) job.reject(error instanceof Error ? error : new Error(String(error)));
      })
      .finally(() => {
        this.active = null;
        this.running = false;
        this.pump();
      });
  }

  private createConnection(): Connection {
    const artifactRoot = mkdtempSync(path.join(realpathSync(tmpdir()), 'noveltea-runtime-owner-'));
    let child: ChildProcessWithoutNullStreams;
    try {
      child = spawn(
        this.options.executable ?? resolveNovelTeaCliPath(),
        this.options.args ?? ['__editor-native', 'working-validation-worker'],
        {
          windowsHide: true,
          stdio: ['pipe', 'pipe', 'pipe'],
          env: { ...process.env, NOVELTEA_WORKING_RUNTIME_ROOT: artifactRoot },
        },
      );
    } catch (error) {
      rmSync(artifactRoot, { recursive: true, force: true });
      throw error;
    }
    // A CPU-intensive validation pass must compete below interactive editor
    // work. Restricted hosts may reject priority changes; isolation still holds.
    if (child.pid !== undefined) {
      try {
        setPriority(child.pid, constants.priority.PRIORITY_BELOW_NORMAL);
      } catch {
        // Scheduling policy is best effort, never a validation requirement.
      }
    }
    let exited!: () => void;
    const connection: Connection = {
      child,
      artifactRoot,
      exited: new Promise<void>((resolve) => {
        exited = resolve;
      }),
      acknowledged: null,
      leases: new Set(),
    };
    // A response may be megabytes long and arrive in many small pipe
    // chunks. Allocate the bounded frame once instead of copying its entire
    // accumulated prefix for every chunk.
    const header = Buffer.allocUnsafe(4);
    let headerBytes = 0;
    let frame: Buffer | null = null;
    let frameBytes = 0;
    let stderr = '';
    const fail = (error: Error) => {
      connection.failure ??= error;
      connection.exchange?.reject(connection.failure);
      if (!connection.termination) void this.terminate(connection, false).catch(console.error);
    };
    child.stderr.on('data', (chunk: Buffer) => {
      stderr = (stderr + chunk.toString('utf8')).slice(-4096);
    });
    child.on('error', fail);
    child.stdin.on('error', fail);
    child.stdout.on('error', fail);
    child.on('close', (code, signal) => {
      exited();
      connection.failure ??= new Error(
        `Working validation worker exited (${code ?? signal}). ${stderr}`,
      );
      connection.exchange?.reject(connection.failure);
      if (!connection.termination) void this.terminate(connection, false).catch(console.error);
    });
    child.stdout.on('data', (chunk: Buffer) => {
      if (connection.failure) return;
      try {
        let offset = 0;
        while (offset < chunk.length) {
          if (!frame) {
            const copied = Math.min(4 - headerBytes, chunk.length - offset);
            chunk.copy(header, headerBytes, offset, offset + copied);
            offset += copied;
            headerBytes += copied;
            if (headerBytes !== 4) continue;
            const size = header.readUInt32BE();
            if (size > WORKING_VALIDATION_MAX_RESPONSE_BYTES)
              throw new WorkingValidationError(
                'editor.native-validation.payload-too-large',
                'Working validation response exceeds the protocol size limit.',
              );
            if (size === 0) throw new Error('Invalid working validation response frame size.');
            frame = Buffer.allocUnsafe(size);
            frameBytes = 0;
            headerBytes = 0;
          }
          const copied = Math.min(frame.length - frameBytes, chunk.length - offset);
          chunk.copy(frame, frameBytes, offset, offset + copied);
          frameBytes += copied;
          offset += copied;
          if (frameBytes !== frame.length) continue;
          const payload = new TextDecoder('utf-8', { fatal: true }).decode(frame);
          frame = null;
          frameBytes = 0;
          const message: unknown = JSON.parse(payload);
          const exchange = connection.exchange;
          if (!exchange) throw new Error('Unexpected working validation response.');
          if (message && typeof message === 'object' && 'type' in message) {
            if (!exchange.progress) throw new Error('Unexpected working Test progress.');
            exchange.progress(workingTestProgressSchema.parse(message));
            continue;
          }
          const ack = workingValidationAckSchema.parse(message);
          connection.exchange = undefined;
          exchange.resolve(ack);
        }
      } catch (error) {
        fail(error instanceof Error ? error : new Error(String(error)));
      }
    });
    this.connection = connection;
    return connection;
  }

  private async exchange(
    connection: Connection,
    request: Exclude<WorkingValidationRequest, { type: 'validate' }> | Uint8Array[],
    cancellation?: { job: Job; requestId: string },
  ): Promise<WorkingValidationAck> {
    if (connection.failure) throw connection.failure;
    const parts = Array.isArray(request) ? request : [Buffer.from(JSON.stringify(request), 'utf8')];
    let watchdog: ReturnType<typeof setTimeout> | undefined;
    try {
      const ack = await new Promise<WorkingValidationAck>((resolve, reject) => {
        const timeoutMs =
          cancellation?.job.runtimePreparation ||
          cancellation?.job.testOperation ||
          cancellation?.job.exportAssessment
            ? (this.options.runtimeWatchdogMs ?? this.options.watchdogMs ?? 300_000)
            : (this.options.watchdogMs ?? 30_000);
        const armWatchdog = () => {
          if (watchdog) clearTimeout(watchdog);
          watchdog = setTimeout(
            () => reject(new Error('Working validation worker timed out.')),
            timeoutMs,
          );
        };
        let priorProgress: WorkingTestProgress | undefined;
        const activeExchange = {
          resolve,
          reject,
          progress: cancellation?.job.testOperation?.execute
            ? (event: WorkingTestProgress) => {
                const { job, requestId } = cancellation;
                if (
                  event.requestId !== requestId ||
                  (job.testOperation?.testId !== null &&
                    (event.total !== 1 ||
                      (event.testId !== null && event.testId !== job.testOperation?.testId))) ||
                  (!priorProgress && event.completed !== 0) ||
                  (priorProgress &&
                    (event.total !== priorProgress.total ||
                      event.completed !== priorProgress.completed + 1))
                )
                  throw new Error('Working Test progress identity or sequence mismatch.');
                priorProgress = event;
                if (!job.superseded && !this.closed) {
                  armWatchdog();
                  job.onTestProgress?.(event);
                }
              }
            : undefined,
        };
        connection.exchange = activeExchange;
        armWatchdog();
        // Bound each write and respect pipe backpressure. A large logical
        // request has no frame-sized Project limit. The same watchdog covers
        // all chunks and the worker's response.
        const send = async () => {
          for (const [index, payload] of parts.entries()) {
            for (let offset = 0; offset < payload.length;) {
              if (connection.failure || connection.termination)
                throw connection.failure ?? new Error('Working validation worker closed.');
              const size = Math.min(WORKING_VALIDATION_MAX_REQUEST_BYTES, payload.length - offset);
              const end = offset + size;
              const frame = Buffer.allocUnsafe(4);
              frame.writeUInt32BE(
                size +
                  (end < payload.length || index + 1 < parts.length
                    ? WORKING_VALIDATION_REQUEST_CONTINUATION
                    : 0),
              );
              await new Promise<void>((written, failed) => {
                connection.child.stdin.cork();
                connection.child.stdin.write(frame);
                connection.child.stdin.write(payload.subarray(offset, end), (error) => {
                  if (error) failed(error);
                  else written();
                });
                connection.child.stdin.uncork();
              });
              offset = end;
            }
          }
        };
        void send()
          .then(() => {
            if (!cancellation || connection.exchange !== activeExchange) return;
            const { job, requestId } = cancellation;
            job.cancelDispatched = () => {
              if (connection.exchange !== activeExchange || connection.termination || this.closed)
                return;
              job.cancelDispatched = undefined;
              const payload = Buffer.from(
                JSON.stringify({
                  protocolVersion: WORKING_VALIDATION_PROTOCOL_VERSION,
                  type: 'cancel',
                  requestId,
                }),
              );
              const header = Buffer.allocUnsafe(4);
              header.writeUInt32BE(payload.length);
              // The logical validation frame has been completely written. A
              // cancellation cannot interleave with its continuation frames.
              connection.child.stdin.write(Buffer.concat([header, payload]), (error) => {
                if (error && connection.exchange === activeExchange) reject(error);
              });
            };
            if (job.superseded) job.cancelDispatched();
          })
          .catch(reject);
      });
      if (connection.failure && ack.status !== 'error') throw connection.failure;
      return ack;
    } finally {
      if (watchdog) clearTimeout(watchdog);
      if (cancellation) cancellation.job.cancelDispatched = undefined;
      connection.exchange = undefined;
    }
  }

  private async run(job: Job): Promise<Extract<Outcome, { status: 'complete' }> | null> {
    let connection = this.connection;
    let transportUncertain = false;
    try {
      if (connection?.failure) {
        await this.terminate(connection, false);
        connection = null;
      }
      if (this.closed) throw new Error('Working validation Project closed.');
      if (job.superseded) return null;
      if (!connection) {
        connection = this.createConnection();
        transportUncertain = true;
        const init = await this.exchange(connection, {
          protocolVersion: WORKING_VALIDATION_PROTOCOL_VERSION,
          type: 'init',
          projectRoot: this.root,
          sessionId: this.sessionId,
        });
        if (init.status !== 'ok' || init.requestId !== '' || init.acknowledgedProjectionId !== null)
          throw new Error('Invalid working validation initialization acknowledgment.');
        transportUncertain = false;
      }
      for (let attempt = 0; attempt < 2; attempt++) {
        if (this.closed) throw new Error('Working validation Project closed.');
        if (job.superseded) return null;
        // Only prepare against the actual acknowledged base, after the
        // connection and any pending coalescing are resolved.
        const offer = await job.projection(connection.acknowledged);
        if (!offer || this.closed || job.superseded) return null;
        if (offer.baseProjectionId !== connection.acknowledged)
          throw new Error('Native working generation base identity mismatch.');
        if (offer.status === 'resync-required' && attempt === 0) {
          connection.acknowledged = null;
          connection.retainedDiagnostics = undefined;
          continue;
        }
        if (offer.status !== 'ok' || !offer.semanticValid)
          throw new Error('Native working generation is not admitted.');
        const id = String(++this.requestId);
        transportUncertain = true;
        const ack = await this.exchange(
          connection,
          workingValidationRequestParts(
            id,
            offer,
            false,
            connection.retainedDiagnostics?.diagnosticsId ?? null,
            job.includePrediction,
            job.runtimePreparation,
            job.testOperation,
            job.exportAssessment,
          ),
          { job, requestId: id },
        );
        if (ack.requestId !== id)
          throw new Error('Working validation response request identity mismatch.');
        if (ack.status === 'superseded') {
          if (
            !job.superseded ||
            ack.acknowledgedProjectionId !== offer.projectionId ||
            ack.diagnostics.length ||
            ack.diagnosticsId ||
            ack.prediction !== undefined ||
            ack.diagnosticsUnchanged ||
            ack.testCatalog !== undefined ||
            ack.runtimeArtifact !== undefined ||
            ack.exportAssessment !== undefined ||
            ack.testResult !== undefined ||
            ack.releasedRuntimeArtifact !== undefined
          )
            throw new Error('Invalid working validation cancellation acknowledgment.');
          connection.acknowledged = offer.projectionId;
          connection.retainedDiagnostics = undefined;
          transportUncertain = false;
          return null;
        }
        if (ack.status === 'resync-required' && attempt === 0) {
          connection.acknowledged = null;
          connection.retainedDiagnostics = undefined;
          transportUncertain = false;
          continue;
        }
        if (ack.status === 'error') {
          if (ack.error === 'editor.native-validation.payload-too-large')
            throw new WorkingValidationError(
              ack.error,
              'Working validation response exceeds the protocol size limit.',
            );
          if (ack.error === 'editor.native-validation.source-generation-unproved')
            throw new WorkingValidationError(
              ack.error,
              'Working source generation could not be validated.',
            );
        }
        if (ack.status !== 'ok' || ack.acknowledgedProjectionId !== offer.projectionId)
          throw new Error(ack.error ?? 'Working validation response projection identity mismatch.');
        if (job.includePrediction !== (ack.prediction !== undefined))
          throw new Error('Working validation prediction response mismatch.');
        if (
          Boolean(job.runtimePreparation) !== (ack.runtimeArtifact !== undefined) ||
          Boolean(job.exportAssessment) !== (ack.exportAssessment !== undefined) ||
          Boolean(job.testOperation) !== (ack.testResult !== undefined) ||
          (job.testOperation?.execute === true && ack.testResult?.status === 'ready') ||
          (job.testOperation?.execute === false && ack.testResult?.status === 'executed') ||
          ack.testCatalog !== undefined ||
          ack.releasedRuntimeArtifact !== undefined
        )
          throw new Error('Working runtime preparation response mismatch.');
        if (ack.runtimeArtifact?.status === 'prepared') {
          const root = path.normalize(ack.runtimeArtifact.root);
          const relative = path.relative(connection.artifactRoot, root);
          if (
            !relative ||
            relative === '..' ||
            relative.startsWith('..' + path.sep) ||
            path.isAbsolute(relative) ||
            path.normalize(ack.runtimeArtifact.manifestPath) !== path.join(root, 'manifest.json') ||
            path.normalize(ack.runtimeArtifact.diagnosticsPath) !==
              path.join(root, 'diagnostics.json') ||
            ack.runtimeArtifact.diagnosticCount < ack.runtimeArtifact.diagnostics.length
          )
            throw new Error('Native runtime artifact escaped its worker-owned root.');
          if (connection.leases.has(ack.runtimeArtifact.leaseId))
            throw new Error('Duplicate native runtime artifact lease.');
          connection.leases.add(ack.runtimeArtifact.leaseId);
        }
        if (ack.diagnosticsUnchanged) {
          const retained = connection.retainedDiagnostics;
          if (
            !retained?.diagnosticsId ||
            ack.diagnosticsId !== retained.diagnosticsId ||
            ack.diagnostics.length !== 0
          )
            throw new Error('Working validation diagnostic identity mismatch.');
          ack.diagnostics = retained.diagnostics;
        }
        let testResponse: WorkingTestResponse | undefined;
        if (ack.testResult?.status === 'executed') {
          const responsePath = await realpath(ack.testResult.responsePath);
          const relative = path.relative(connection.artifactRoot, responsePath);
          if (
            relative.split(path.sep).length !== 2 ||
            relative.startsWith('..' + path.sep) ||
            path.isAbsolute(relative) ||
            path.basename(responsePath) !== 'test-response.json'
          )
            throw new Error('Native Test response escaped its worker-owned root.');
          try {
            if (!job.superseded)
              testResponse = workingTestResponseSchema.parse(
                JSON.parse(await readFile(responsePath, 'utf8')),
              );
          } finally {
            await rm(responsePath, { force: true });
          }
        }
        connection.retainedDiagnostics = ack.diagnosticsId
          ? { diagnosticsId: ack.diagnosticsId, diagnostics: ack.diagnostics }
          : undefined;
        connection.acknowledged = offer.projectionId;
        transportUncertain = false;
        const { payload: _payload, ...projection } = offer;
        return { status: 'complete', ack, projection, testResponse };
      }
      throw new Error('Working validation full resynchronization failed.');
    } catch (error) {
      // A native source fence can reject a candidate before dispatch. The
      // already acknowledged downstream generation remains usable in that
      // case; only uncertain transport/worker state requires a restart.
      if (connection && transportUncertain) await this.terminate(connection, false);
      throw error;
    }
  }

  private async releaseOnConnection(connection: Connection, leaseId: string): Promise<boolean> {
    if (!connection.leases.delete(leaseId) || connection.failure || connection.termination)
      return false;
    try {
      const requestId = String(++this.requestId);
      const ack = await this.exchange(connection, {
        protocolVersion: WORKING_VALIDATION_PROTOCOL_VERSION,
        type: 'releaseRuntimeArtifact',
        requestId,
        leaseId,
      });
      if (
        ack.requestId !== requestId ||
        ack.status !== 'ok' ||
        ack.acknowledgedProjectionId !== connection.acknowledged ||
        ack.releasedRuntimeArtifact !== true ||
        ack.diagnostics.length ||
        ack.runtimeArtifact !== undefined ||
        ack.testResult !== undefined ||
        ack.exportAssessment !== undefined
      )
        throw new Error('Working runtime artifact release response mismatch.');
      return true;
    } catch (error) {
      await this.terminate(connection, false);
      throw error;
    }
  }

  private terminate(connection: Connection, graceful: boolean): Promise<void> {
    if (!connection.termination) {
      connection.termination = (async () => {
        const child = connection.child;
        if (graceful) {
          child.stdin.end();
          await Promise.race([connection.exited, delay(2000)]);
        }
        if (child.exitCode === null && child.signalCode === null) {
          child.kill('SIGTERM');
          await Promise.race([connection.exited, delay(graceful ? 500 : 1000)]);
        }
        if (child.exitCode === null && child.signalCode === null) child.kill('SIGKILL');
        await connection.exited;
        // Never remove another connection's storage. Loaded widgets own
        // their verified WASM bytes; pending fetches fail rather than alias
        // a new worker generation.
        try {
          await rm(connection.artifactRoot, { recursive: true, force: true, maxRetries: 3 });
        } finally {
          if (this.connection === connection) this.connection = null;
        }
      })();
    }
    return connection.termination;
  }

  async close(): Promise<void> {
    // Signal a dispatched Test/validation before closing stdin, so a private
    // engine runner can be reaped by its owning native process.
    this.supersede();
    this.closed = true;
    for (const release of this.releases.splice(0)) release.resolve(false);
    if (this.connection) await this.terminate(this.connection, true);
    await this.drain;
  }
}
