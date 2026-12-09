import { spawn, type ChildProcessWithoutNullStreams } from 'node:child_process';
import { resolveNovelTeaCliPath } from '../../shared/noveltea-cli-subprocess';
import { WorkingValidationError } from './working-validation-error';
import {
  WORKING_VALIDATION_MAX_REQUEST_BYTES,
  WORKING_VALIDATION_MAX_RESPONSE_BYTES,
  WORKING_VALIDATION_PROTOCOL_VERSION,
  workingValidationAckSchema,
  workingValidationRequest,
  type WorkingValidationAck,
  type WorkingValidationProjection,
  type WorkingValidationRequest,
} from '../../shared/working-validation-worker-contract';

type Outcome =
  | { status: 'complete'; ack: WorkingValidationAck; projection: WorkingValidationProjection }
  | { status: 'superseded' };
type ProjectionPreparation =
  | WorkingValidationProjection
  | (() => Promise<WorkingValidationProjection | null>);
type Job = {
  projection: ProjectionPreparation;
  resolve: (result: Outcome) => void;
  reject: (error: Error) => void;
};
type Connection = {
  child: ChildProcessWithoutNullStreams;
  exited: Promise<void>;
  exchange?: { resolve: (ack: WorkingValidationAck) => void; reject: (error: Error) => void };
  acknowledged: WorkingValidationProjection | null;
  failure?: Error;
  termination?: Promise<void>;
};

function delay(ms: number): Promise<void> {
  return new Promise((resolve) => {
    const timer = setTimeout(resolve, ms);
    timer.unref();
  });
}

/** One session owns one child and at most one running and one queued projection. */
export class NativeWorkingValidationWorker {
  private connection: Connection | null = null;
  private running = false;
  private pending: Job | null = null;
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
      settleMs?: number;
      args?: string[];
    } = {},
  ) {}

  validate(projection: ProjectionPreparation, immediate = false): Promise<Outcome> {
    if (this.closed) return Promise.reject(new Error('Working validation Project closed.'));
    return new Promise((resolve, reject) => {
      this.pending?.resolve({ status: 'superseded' });
      this.pending = { projection, resolve, reject };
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

  cancelPending(): void {
    if (this.settle) clearTimeout(this.settle);
    this.settle = undefined;
    this.pending?.resolve({ status: 'superseded' });
    this.pending = null;
  }

  private pump(): void {
    if (this.running || this.closed || this.settle || !this.pending) return;
    const job = this.pending;
    this.pending = null;
    this.running = true;
    this.drain = Promise.resolve()
      .then(async () => {
        // Preparing a complete native projection is itself potentially
        // expensive. Only the actual scheduled pass should materialize it.
        const projection =
          typeof job.projection === 'function' ? await job.projection() : job.projection;
        if (!projection || this.closed) {
          job.resolve({ status: 'superseded' });
          return;
        }
        const ack = await this.run(projection);
        job.resolve(
          this.closed ? { status: 'superseded' } : { status: 'complete', ack, projection },
        );
      })
      .catch((error: unknown) =>
        job.reject(error instanceof Error ? error : new Error(String(error))),
      )
      .finally(() => {
        this.running = false;
        this.pump();
      });
  }

  private createConnection(): Connection {
    const child = spawn(
      this.options.executable ?? resolveNovelTeaCliPath(),
      this.options.args ?? ['__editor-native', 'working-validation-worker'],
      { windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'] },
    );
    let exited!: () => void;
    const connection: Connection = {
      child,
      exited: new Promise<void>((resolve) => {
        exited = resolve;
      }),
      acknowledged: null,
    };
    let buffer = Buffer.alloc(0);
    let stderr = '';
    const fail = (error: Error) => {
      connection.failure ??= error;
      connection.exchange?.reject(connection.failure);
      if (!connection.termination) void this.terminate(connection, false);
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
    });
    child.stdout.on('data', (chunk: Buffer) => {
      if (connection.failure) return;
      try {
        buffer = Buffer.concat([buffer, chunk]);
        while (buffer.length >= 4) {
          const size = buffer.readUInt32BE();
          if (size > WORKING_VALIDATION_MAX_RESPONSE_BYTES)
            throw new WorkingValidationError(
              'editor.native-validation.payload-too-large',
              'Working validation response exceeds the protocol size limit.',
            );
          if (size === 0) throw new Error('Invalid working validation response frame size.');
          if (buffer.length < 4 + size) return;
          const payload = new TextDecoder('utf-8', { fatal: true }).decode(
            buffer.subarray(4, 4 + size),
          );
          buffer = buffer.subarray(4 + size);
          const ack = workingValidationAckSchema.parse(JSON.parse(payload));
          const exchange = connection.exchange;
          if (!exchange) throw new Error('Unexpected working validation response.');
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
    request: WorkingValidationRequest,
  ): Promise<WorkingValidationAck> {
    if (connection.failure) throw connection.failure;
    const payload = Buffer.from(JSON.stringify(request), 'utf8');
    if (payload.length > WORKING_VALIDATION_MAX_REQUEST_BYTES)
      throw new WorkingValidationError(
        'editor.native-validation.payload-too-large',
        'Working validation request exceeds the protocol size limit.',
      );
    const frame = Buffer.allocUnsafe(payload.length + 4);
    frame.writeUInt32BE(payload.length);
    payload.copy(frame, 4);
    let watchdog: ReturnType<typeof setTimeout> | undefined;
    try {
      const ack = await new Promise<WorkingValidationAck>((resolve, reject) => {
        connection.exchange = { resolve, reject };
        watchdog = setTimeout(
          () => reject(new Error('Working validation worker timed out.')),
          this.options.watchdogMs ?? 30_000,
        );
        connection.child.stdin.write(frame, (error) => {
          if (error) reject(error);
        });
      });
      if (connection.failure && ack.status !== 'error') throw connection.failure;
      return ack;
    } finally {
      if (watchdog) clearTimeout(watchdog);
      connection.exchange = undefined;
    }
  }

  private async run(projection: WorkingValidationProjection): Promise<WorkingValidationAck> {
    let connection = this.connection;
    try {
      if (connection?.failure) {
        await this.terminate(connection, false);
        connection = null;
      }
      if (this.closed) throw new Error('Working validation Project closed.');
      if (!connection) {
        connection = this.createConnection();
        const init = await this.exchange(connection, {
          protocolVersion: WORKING_VALIDATION_PROTOCOL_VERSION,
          type: 'init',
          projectRoot: this.root,
          sessionId: this.sessionId,
        });
        if (init.status !== 'ok' || init.requestId !== '' || init.acknowledgedProjectionId !== null)
          throw new Error('Invalid working validation initialization acknowledgment.');
      }
      for (let attempt = 0; attempt < 2; attempt++) {
        if (this.closed) throw new Error('Working validation Project closed.');
        const id = String(++this.requestId);
        const ack = await this.exchange(
          connection,
          workingValidationRequest(id, projection, connection.acknowledged),
        );
        if (ack.requestId !== id)
          throw new Error('Working validation response request identity mismatch.');
        if (ack.status === 'resync-required' && attempt === 0) {
          connection.acknowledged = null;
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
        if (ack.status !== 'ok' || ack.acknowledgedProjectionId !== projection.projectionId)
          throw new Error(ack.error ?? 'Working validation response projection identity mismatch.');
        connection.acknowledged = projection;
        return ack;
      }
      throw new Error('Working validation full resynchronization failed.');
    } catch (error) {
      if (connection) await this.terminate(connection, false);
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
        if (this.connection === connection) this.connection = null;
      })();
    }
    return connection.termination;
  }

  async close(): Promise<void> {
    this.closed = true;
    this.cancelPending();
    if (this.connection) await this.terminate(this.connection, true);
    await this.drain;
  }
}
