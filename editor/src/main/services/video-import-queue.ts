import { mkdir, readFile, rename, writeFile } from 'node:fs/promises';
import path from 'node:path';
import {
  BACKGROUND_RESOURCE_LIMITS,
  DEFAULT_BACKGROUND_PROCESSING_PREFERENCES,
  emptyPersistedVideoPreparationState,
  MEDIA_FAILURE_KINDS,
  normalizeBackgroundProcessingPreferences,
  persistedVideoPreparationStateSchema,
  VIDEO_PREPARATION_PHASES,
  type BackgroundProcessingPreferences,
  type BackgroundProcessingSnapshot,
  type BackgroundTaskItem,
  type BackgroundTaskOperation,
  type MediaFailureKind,
  type PersistedVideoPreparationState,
  type VideoPreparationPhase,
} from '../../shared/background-processing';
import type {
  VideoPreparationStatus,
  VideoPreparedPictureSummary,
  VideoSourceTimingResult,
} from '../../shared/prepared-media-contracts';
import { invokeNovelTeaNativeOperation } from '../../shared/noveltea-cli-subprocess';
import { videoSourceTimingResultSchema } from '../../shared/prepared-media';
import { VIDEO_SETTINGS_DEBOUNCE_MS } from '../../shared/project-schema/authoring-video';

export interface VideoPreparationJob {
  projectRoot: string;
  session: string;
  sourcePath: string;
  revision: string;
  assetId?: string;
  clipLabel?: string;
  operation?: BackgroundTaskOperation;
  maxWidth?: number;
  maxHeight?: number;
}

export type VideoImportJob = VideoPreparationJob;

export interface VideoPreparationEncodeContext {
  signal: AbortSignal;
  threads: number;
  priority: 'low' | 'below-normal' | 'normal';
  onProgress: (update: { phase: VideoPreparationPhase; progress?: number }) => void;
}

export class VideoPreparationEncodeError extends Error {
  constructor(
    message: string,
    public readonly failureKind: MediaFailureKind = 'infrastructure',
  ) {
    super(message);
    this.name = 'VideoPreparationEncodeError';
  }
}

interface Entry {
  job: VideoPreparationJob;
  recipeKey: string;
  generation: number;
  status: VideoPreparationStatus;
  operation: BackgroundTaskOperation;
  demanded: boolean;
  visibleUntil?: number;
  timing?: VideoSourceTimingResult;
  lastValidPicture?: VideoPreparedPictureSummary;
  debounceTimer?: ReturnType<typeof setTimeout>;
  pendingDebounce: boolean;
  consumers: Set<string>;
  abortController?: AbortController;
  startedAtMs: number | null;
  finishedElapsedMs: number;
  deliberatelyCancelled: boolean;
  shuttingDown: boolean;
  settleOffered?: boolean;
}

function recipeKeyForJob(job: VideoPreparationJob): string {
  return `${job.revision}:${job.maxWidth ?? 0}x${job.maxHeight ?? 0}`;
}

function isMediaFailureKind(value: unknown): value is MediaFailureKind {
  return typeof value === 'string' && (MEDIA_FAILURE_KINDS as readonly string[]).includes(value);
}

function isVideoPreparationPhase(value: unknown): value is VideoPreparationPhase {
  return (
    typeof value === 'string' && (VIDEO_PREPARATION_PHASES as readonly string[]).includes(value)
  );
}

async function prepareNativeImportVideo(
  job: VideoPreparationJob,
  context: VideoPreparationEncodeContext,
): Promise<VideoSourceTimingResult> {
  const raw = await invokeNovelTeaNativeOperation(
    'prepare-import-video',
    {
      projectRoot: job.projectRoot,
      sourcePath: job.sourcePath,
      revision: job.revision,
      threads: context.threads,
      ...(job.maxWidth ? { maxWidth: job.maxWidth } : {}),
      ...(job.maxHeight ? { maxHeight: job.maxHeight } : {}),
    },
    {
      signal: context.signal,
      priority: context.priority,
      onProgress: (update) => {
        if (isVideoPreparationPhase(update.phase)) {
          context.onProgress({ phase: update.phase, progress: update.progress });
        }
      },
    },
  );
  if (raw && typeof raw === 'object' && 'ok' in raw && (raw as { ok: unknown }).ok === false) {
    const failed = raw as { error?: unknown; failureKind?: unknown };
    const message = typeof failed.error === 'string' ? failed.error : 'Video preparation failed.';
    const kind = isMediaFailureKind(failed.failureKind) ? failed.failureKind : 'infrastructure';
    throw new VideoPreparationEncodeError(message, kind);
  }
  const record = raw && typeof raw === 'object' ? (raw as Record<string, unknown>) : null;
  const normalized = record
    ? {
        sampleTimesMs: record.sampleTimesMs,
        endpointMs: record.endpointMs,
        ...(record.width !== undefined ? { width: record.width } : {}),
        ...(record.height !== undefined ? { height: record.height } : {}),
        ...(record.contentHash !== undefined ? { contentHash: record.contentHash } : {}),
      }
    : raw;
  return videoSourceTimingResultSchema.parse(normalized);
}

function stateFilePath(projectRoot: string): string {
  return path.join(projectRoot, '.noveltea', 'editor', 'video-preparation-state.json');
}

async function loadPersistedState(projectRoot: string): Promise<PersistedVideoPreparationState> {
  try {
    const text = await readFile(stateFilePath(projectRoot), 'utf8');
    const parsed = persistedVideoPreparationStateSchema.safeParse(JSON.parse(text));
    return parsed.success ? parsed.data : emptyPersistedVideoPreparationState();
  } catch {
    return emptyPersistedVideoPreparationState();
  }
}

let stateWriteNonce = 0;

async function savePersistedState(
  projectRoot: string,
  state: PersistedVideoPreparationState,
): Promise<void> {
  const target = stateFilePath(projectRoot);
  const temp = `${target}.${process.pid}.${Date.now()}.${++stateWriteNonce}.tmp`;
  await mkdir(path.dirname(target), { recursive: true });
  await writeFile(temp, JSON.stringify(state, null, 2), { encoding: 'utf8', mode: 0o600 });
  await rename(temp, target);
}

export class VideoImportQueue {
  private readonly entries = new Map<string, Entry>();
  private readonly listeners = new Set<(snapshot: BackgroundProcessingSnapshot) => void>();
  private preferences: BackgroundProcessingPreferences = {
    ...DEFAULT_BACKGROUND_PROCESSING_PREFERENCES,
  };
  private runningBackground = 0;
  private runningDemanded = 0;
  private generationCounter = 0;
  private session?: string;
  private projectRoot?: string;
  private persistStateEnabled: boolean;
  private readonly debounceMs: number;
  private persistChain: Promise<void> = Promise.resolve();

  constructor(
    private readonly encode: (
      job: VideoPreparationJob,
      context: VideoPreparationEncodeContext,
    ) => Promise<VideoSourceTimingResult> = prepareNativeImportVideo,
    private readonly current: (session: string) => boolean = () => true,
    options?: { persistState?: boolean; debounceMs?: number } | number,
  ) {
    if (typeof options === 'number') {
      this.persistStateEnabled = encode === prepareNativeImportVideo;
      this.debounceMs = options;
    } else {
      this.persistStateEnabled = options?.persistState ?? encode === prepareNativeImportVideo;
      this.debounceMs = options?.debounceMs ?? VIDEO_SETTINGS_DEBOUNCE_MS;
    }
  }

  getPreferences(): BackgroundProcessingPreferences {
    return { ...this.preferences };
  }

  setPreferences(next: Partial<BackgroundProcessingPreferences>): BackgroundProcessingPreferences {
    const merged = normalizeBackgroundProcessingPreferences({ ...this.preferences, ...next });
    const changed =
      merged.resourcePreset !== this.preferences.resourcePreset ||
      merged.paused !== this.preferences.paused;
    this.preferences = merged;
    if (changed) {
      this.pump();
      this.emit();
    }
    return { ...this.preferences };
  }

  setPaused(paused: boolean): BackgroundProcessingPreferences {
    return this.setPreferences({ paused });
  }

  subscribe(listener: (snapshot: BackgroundProcessingSnapshot) => void): () => void {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  }

  invalidate() {
    for (const entry of this.entries.values()) {
      if (entry.debounceTimer) clearTimeout(entry.debounceTimer);
      entry.shuttingDown = true;
      entry.abortController?.abort();
    }
    this.entries.clear();
    this.emit();
  }

  status(job: VideoPreparationJob): VideoPreparationStatus {
    const entry = this.lookup(job);
    // Explorer only polls mounted rows. Expire the priority when a row scrolls away.
    if (entry) entry.visibleUntil = Date.now() + 2500;
    if (!entry) return { state: 'idle' };
    return this.projectStatus(entry);
  }

  /**
   * Give jobs that may already be converted a moment to be confirmed from the cache, so a
   * preview is not built with placeholders and rebuilt at once. Resolves as soon as every job
   * finishes or starts encoding. Each job is waited for only once, so a long conversion
   * never delays later edits.
   */
  async settle(jobs: readonly VideoPreparationJob[], timeoutMs = 500): Promise<void> {
    const waiting = new Set<Entry>();
    for (const job of jobs) {
      const entry = this.lookup(job);
      if (!entry || entry.settleOffered) continue;
      entry.settleOffered = true;
      waiting.add(entry);
    }
    const settled = () => {
      for (const entry of waiting) {
        const { state, phase } = entry.status;
        const confirming = state === 'queued' || (state === 'preparing' && phase !== 'encoding');
        if (!confirming || entry.shuttingDown) waiting.delete(entry);
      }
      return waiting.size === 0 || this.preferences.paused;
    };
    if (settled()) return;
    await new Promise<void>((resolve) => {
      const finish = () => {
        clearTimeout(timer);
        unsubscribe();
        resolve();
      };
      const timer = setTimeout(finish, timeoutMs);
      const unsubscribe = this.subscribe(() => {
        if (settled()) finish();
      });
    });
  }

  timing(job: VideoPreparationJob) {
    return this.lookup(job)?.timing;
  }

  cancelledAssets(session: string, assetIds?: readonly string[]): BackgroundTaskItem[] {
    if (this.session !== session) return [];
    const filter = assetIds ? new Set(assetIds) : null;
    const items: BackgroundTaskItem[] = [];
    for (const entry of this.entries.values()) {
      if (entry.status.state !== 'cancelled') continue;
      if (filter && (!entry.job.assetId || !filter.has(entry.job.assetId))) continue;
      items.push(this.toTaskItem(entry));
    }
    return items;
  }

  snapshot(session?: string): BackgroundProcessingSnapshot {
    const now = Date.now();
    const tasks: BackgroundTaskItem[] = [];
    let activeCount = 0;
    let queuedCount = 0;
    let cancelledCount = 0;
    let failedCount = 0;
    let readyCount = 0;
    let progressSum = 0;
    let progressTotal = 0;

    if (!session || this.session === session) {
      for (const entry of this.entries.values()) {
        if (entry.status.state === 'idle') continue;
        const item = this.toTaskItem(entry, now);
        tasks.push(item);
        if (item.state === 'preparing') {
          activeCount++;
          progressTotal++;
          progressSum += item.progress ?? 0;
        } else if (item.state === 'queued' || item.state === 'paused') {
          queuedCount++;
          progressTotal++;
        } else if (item.state === 'cancelled') {
          cancelledCount++;
        } else if (item.state === 'failed') {
          failedCount++;
        } else if (item.state === 'ready') {
          readyCount++;
        }
      }
    }

    const order: Record<BackgroundTaskItem['state'], number> = {
      preparing: 0,
      queued: 1,
      paused: 2,
      failed: 3,
      cancelled: 4,
      ready: 5,
    };
    tasks.sort((left, right) => {
      const stateDelta = order[left.state] - order[right.state];
      if (stateDelta !== 0) return stateDelta;
      if (left.demanded !== right.demanded) return left.demanded ? -1 : 1;
      return left.clipLabel.localeCompare(right.clipLabel);
    });

    return {
      preset: this.preferences.resourcePreset,
      paused: this.preferences.paused,
      activeCount,
      queuedCount,
      cancelledCount,
      failedCount,
      readyCount,
      aggregateProgress: progressTotal > 0 ? Math.min(1, progressSum / progressTotal) : null,
      tasks,
    };
  }

  /**
   * Request preparation for a video job. When `options.debounce` is true (used
   * for settings edits), rapid changes coalesce behind `debounceMs` while
   * retaining the last valid prepared picture visibly marked as
   * `pendingReplacement`. If the effective working recipe key is unchanged
   * (e.g. an export-only quality or resolution change above the working
   * ceiling), existing working media is left untouched with zero new encodes.
   */
  request(
    job: VideoPreparationJob,
    demanded = false,
    preview?: Partial<VideoPreparationStatus>,
    consumerIdOrOptions?: string | { consumerId?: string; debounce?: boolean },
  ): VideoPreparationStatus {
    const consumerId =
      typeof consumerIdOrOptions === 'string'
        ? consumerIdOrOptions
        : (consumerIdOrOptions?.consumerId ?? (demanded ? 'interactive' : 'import'));
    const debounce =
      typeof consumerIdOrOptions === 'object' ? Boolean(consumerIdOrOptions.debounce) : false;

    this.ensureSession(job.session, job.projectRoot);
    // A replacement may change the path or overwrite the current source in place.
    for (const [path, prior] of this.entries) {
      const samePath = path === job.sourcePath;
      const sameAsset = job.assetId && prior.job.assetId === job.assetId;
      if ((samePath && prior.job.revision !== job.revision) || (sameAsset && !samePath)) {
        this.removeEntry(path, prior);
      }
    }
    const nextRecipeKey = recipeKeyForJob(job);
    const existing = this.lookup(job);
    if (existing && existing.recipeKey === nextRecipeKey) {
      if (job.assetId && !existing.job.assetId) existing.job.assetId = job.assetId;
      if (job.clipLabel && !existing.job.clipLabel) existing.job.clipLabel = job.clipLabel;
      if (preview) {
        if (preview.width && preview.height)
          existing.status.displaySize = { width: preview.width, height: preview.height };
        if (preview.thumbnail && !existing.status.thumbnail)
          existing.status.thumbnail = preview.thumbnail;
        if (preview.width && !existing.status.width) existing.status.width = preview.width;
        if (preview.height && !existing.status.height) existing.status.height = preview.height;
      }
      // Deliberate cancellation survives Stage/Project reopen until explicitly resumed.
      if (existing.status.state === 'cancelled') {
        return this.projectStatus(existing);
      }
      existing.consumers.add(consumerId);
      if (demanded) {
        existing.demanded = true;
        if (existing.operation === 'prepare-import') existing.operation = 'prepare-preview';
      }
      if (existing.pendingDebounce && demanded && !debounce) {
        if (existing.debounceTimer) clearTimeout(existing.debounceTimer);
        existing.debounceTimer = undefined;
        existing.pendingDebounce = false;
      }
      this.pump();
      return this.projectStatus(existing);
    }

    // Preserve the last valid prepared picture when replacing due to a settings edit.
    const preservedValid: VideoPreparedPictureSummary | undefined =
      existing && existing.job.revision === job.revision
        ? (existing.lastValidPicture ??
          (existing.status.state === 'ready'
            ? {
                contentHash: existing.status.contentHash,
                width: existing.status.width,
                height: existing.status.height,
                endpointMs: existing.status.endpointMs,
                recipeKey: existing.recipeKey,
              }
            : undefined))
        : undefined;

    if (existing?.debounceTimer) clearTimeout(existing.debounceTimer);

    const tooLarge = (preview?.width ?? 0) > 8192 || (preview?.height ?? 0) > 8192;
    const generation = ++this.generationCounter;
    const shouldDebounce = Boolean(debounce && this.debounceMs > 0 && !tooLarge);
    const status: VideoPreparationStatus = tooLarge
      ? {
          ...preview,
          state: 'failed',
          failureKind: 'invalid-content',
          message: 'Video dimensions exceed the 8192 × 8192 playback limit.',
          recipeKey: nextRecipeKey,
        }
      : {
          ...preview,
          displaySize:
            preview?.width && preview.height
              ? { width: preview.width, height: preview.height }
              : existing?.status.displaySize,
          thumbnail: preview?.thumbnail ?? existing?.status.thumbnail,
          width: preview?.width ?? existing?.status.width,
          height: preview?.height ?? existing?.status.height,
          state: 'queued',
          phase: 'queued',
          progress: null,
          recipeKey: nextRecipeKey,
          ...(preservedValid ? { pendingReplacement: true, lastValidPicture: preservedValid } : {}),
        };

    const consumers = existing ? new Set(existing.consumers) : new Set<string>();
    consumers.add(consumerId);

    const entry: Entry = {
      job,
      recipeKey: nextRecipeKey,
      generation,
      operation: job.operation ?? (demanded ? 'prepare-preview' : 'prepare-import'),
      demanded,
      consumers,
      startedAtMs: null,
      finishedElapsedMs: 0,
      deliberatelyCancelled: false,
      shuttingDown: false,
      status,
      timing: preservedValid ? existing?.timing : undefined,
      lastValidPicture: preservedValid,
      pendingDebounce: shouldDebounce,
    };
    this.entries.set(job.sourcePath, entry);

    if (shouldDebounce) {
      entry.debounceTimer = setTimeout(() => {
        if (this.entries.get(job.sourcePath) !== entry || entry.generation !== generation) return;
        entry.debounceTimer = undefined;
        entry.pendingDebounce = false;
        this.pump();
      }, this.debounceMs);
      this.emit();
      return this.projectStatus(entry);
    }

    this.emit();
    this.pump();
    return this.projectStatus(entry);
  }

  /** Cancel only one consumer's request. Underlying work stops only when no consumer remains. */
  cancelConsumer(job: VideoPreparationJob, consumerId: string): VideoPreparationStatus {
    const entry = this.lookup(job);
    if (!entry) return { state: 'idle' };
    entry.consumers.delete(consumerId);
    if (entry.consumers.size > 0) {
      this.emit();
      return this.projectStatus(entry);
    }
    return this.cancel(job);
  }

  /** Explicitly cancel preparation for this clip (deliberate user cancellation). */
  cancel(job: VideoPreparationJob): VideoPreparationStatus {
    const entry = this.lookup(job);
    if (!entry) return { state: 'idle' };
    if (entry.status.state === 'ready') return this.projectStatus(entry);
    if (entry.debounceTimer) {
      clearTimeout(entry.debounceTimer);
      entry.debounceTimer = undefined;
      entry.pendingDebounce = false;
    }
    entry.consumers.clear();
    entry.deliberatelyCancelled = true;
    entry.demanded = false;
    if (entry.startedAtMs !== null) {
      entry.finishedElapsedMs = Math.max(0, Date.now() - entry.startedAtMs);
      entry.startedAtMs = null;
    }
    entry.status = {
      ...entry.status,
      state: 'cancelled',
      phase: undefined,
      progress: null,
      failureKind: 'cancelled',
      message: undefined,
    };
    entry.abortController?.abort();
    void this.persistCurrentState();
    this.pump();
    this.emit();
    return this.projectStatus(entry);
  }

  /** Resume a deliberately cancelled clip or retry a failed clip. */
  resume(job: VideoPreparationJob, demanded = true, consumerId = 'resume'): VideoPreparationStatus {
    this.ensureSession(job.session, job.projectRoot);
    const entry = this.lookup(job);
    if (!entry) {
      return this.request(job, demanded, undefined, consumerId);
    }
    if (entry.status.state === 'ready' || entry.status.state === 'preparing') {
      entry.consumers.add(consumerId);
      if (demanded) entry.demanded = true;
      this.emit();
      return this.projectStatus(entry);
    }
    entry.deliberatelyCancelled = false;
    entry.shuttingDown = false;
    entry.demanded = demanded;
    entry.consumers.add(consumerId);
    entry.startedAtMs = null;
    entry.finishedElapsedMs = 0;
    entry.status = {
      thumbnail: entry.status.thumbnail,
      displaySize: entry.status.displaySize,
      width: entry.status.width,
      height: entry.status.height,
      recipeKey: entry.recipeKey,
      ...(entry.lastValidPicture
        ? { pendingReplacement: true, lastValidPicture: entry.lastValidPicture }
        : {}),
      state: 'queued',
      phase: 'queued',
      progress: null,
    };
    void this.persistCurrentState();
    this.pump();
    this.emit();
    return this.projectStatus(entry);
  }

  retry(job: VideoPreparationJob): VideoPreparationStatus {
    return this.resume(job, true, 'retry');
  }

  resumeCancelled(session: string, assetIds?: readonly string[]): number {
    if (this.session !== session) return 0;
    const filter = assetIds ? new Set(assetIds) : null;
    let resumed = 0;
    for (const entry of this.entries.values()) {
      if (entry.status.state !== 'cancelled') continue;
      if (filter && (!entry.job.assetId || !filter.has(entry.job.assetId))) continue;
      entry.deliberatelyCancelled = false;
      entry.shuttingDown = false;
      entry.demanded = true;
      entry.consumers.add('resume');
      entry.startedAtMs = null;
      entry.finishedElapsedMs = 0;
      entry.status = {
        thumbnail: entry.status.thumbnail,
        displaySize: entry.status.displaySize,
        width: entry.status.width,
        height: entry.status.height,
        recipeKey: entry.recipeKey,
        state: 'queued',
        phase: 'queued',
        progress: null,
      };
      resumed++;
    }
    if (resumed > 0) {
      void this.persistCurrentState();
      this.pump();
      this.emit();
    }
    return resumed;
  }

  /**
   * Restore persisted deliberate cancellations and requeue interrupted jobs on
   * Project reopen. Completed cached files are untouched and reused on demand.
   */
  async restoreProjectState(
    session: string,
    projectRoot: string,
    resolveCurrentAsset: (sourcePath: string) => {
      revision: string;
      assetId?: string;
      clipLabel?: string;
    } | null,
  ): Promise<{ restoredCancelled: number; requeuedInterrupted: number }> {
    this.ensureSession(session, projectRoot);
    const persisted = await loadPersistedState(projectRoot);
    let restoredCancelled = 0;
    let requeuedInterrupted = 0;

    for (const [sourcePath, record] of Object.entries(persisted.cancelled)) {
      const current = resolveCurrentAsset(sourcePath);
      if (!current || current.revision !== record.revision) continue;
      const job: VideoPreparationJob = {
        projectRoot,
        session,
        sourcePath,
        revision: current.revision,
        assetId: current.assetId ?? record.assetId,
        clipLabel: current.clipLabel ?? record.clipLabel,
      };
      const recipeKey = recipeKeyForJob(job);
      this.entries.set(sourcePath, {
        job,
        recipeKey,
        generation: ++this.generationCounter,
        operation: 'prepare-import',
        demanded: false,
        consumers: new Set(),
        startedAtMs: null,
        finishedElapsedMs: 0,
        deliberatelyCancelled: true,
        shuttingDown: false,
        pendingDebounce: false,
        status: {
          state: 'cancelled',
          failureKind: 'cancelled',
          recipeKey,
        },
      });
      restoredCancelled++;
    }

    for (const [sourcePath, record] of Object.entries(persisted.interrupted)) {
      if (this.entries.has(sourcePath)) continue;
      const current = resolveCurrentAsset(sourcePath);
      if (!current || current.revision !== record.revision) continue;
      const job: VideoPreparationJob = {
        projectRoot,
        session,
        sourcePath,
        revision: current.revision,
        assetId: current.assetId ?? record.assetId,
        clipLabel: current.clipLabel ?? record.clipLabel,
      };
      const recipeKey = recipeKeyForJob(job);
      this.entries.set(sourcePath, {
        job,
        recipeKey,
        generation: ++this.generationCounter,
        operation: record.demanded ? 'prepare-preview' : 'prepare-import',
        demanded: Boolean(record.demanded),
        consumers: new Set(['requeue-after-shutdown']),
        startedAtMs: null,
        finishedElapsedMs: 0,
        deliberatelyCancelled: false,
        shuttingDown: false,
        pendingDebounce: false,
        status: {
          state: 'queued',
          phase: 'queued',
          progress: null,
          recipeKey,
        },
      });
      requeuedInterrupted++;
    }

    // Clear interrupted records once loaded (deliberate cancellations remain persisted).
    if (this.persistStateEnabled && Object.keys(persisted.interrupted).length > 0) {
      await savePersistedState(projectRoot, {
        ...persisted,
        interrupted: {},
      }).catch(() => undefined);
    }

    this.pump();
    this.emit();
    return { restoredCancelled, requeuedInterrupted };
  }

  /**
   * Promptly stop active FFmpeg subprocesses on Project close or editor shutdown,
   * persisting interrupted jobs for automatic requeue while keeping deliberate
   * cancellations distinct.
   */
  async shutdown(): Promise<void> {
    const root = this.projectRoot;
    const finalState = root && this.persistStateEnabled ? this.buildPersistedState(true) : null;
    for (const entry of this.entries.values()) {
      if (entry.debounceTimer) clearTimeout(entry.debounceTimer);
      entry.shuttingDown = true;
      entry.abortController?.abort();
    }
    this.entries.clear();
    this.runningBackground = 0;
    this.runningDemanded = 0;
    this.session = undefined;
    this.projectRoot = undefined;
    if (root && finalState) {
      await this.enqueuePersist(root, finalState);
    }
    this.emit();
  }

  private ensureSession(session: string, projectRoot: string) {
    if (this.session !== session) {
      for (const entry of this.entries.values()) {
        if (entry.debounceTimer) clearTimeout(entry.debounceTimer);
        entry.shuttingDown = true;
        entry.abortController?.abort();
      }
      this.entries.clear();
      this.session = session;
      this.projectRoot = projectRoot;
    }
  }

  private removeEntry(key: string, entry: Entry) {
    if (entry.debounceTimer) clearTimeout(entry.debounceTimer);
    entry.shuttingDown = true;
    entry.abortController?.abort();
    this.entries.delete(key);
    void this.persistCurrentState();
  }

  private lookup(job: VideoPreparationJob): Entry | undefined {
    const entry = this.entries.get(job.sourcePath);
    return this.session === job.session && entry?.job.revision === job.revision ? entry : undefined;
  }

  private buildPersistedState(includeInterrupted: boolean): PersistedVideoPreparationState {
    const state = emptyPersistedVideoPreparationState();
    for (const entry of this.entries.values()) {
      if (entry.status.state === 'cancelled' && entry.deliberatelyCancelled) {
        state.cancelled[entry.job.sourcePath] = {
          revision: entry.job.revision,
          ...(entry.job.assetId ? { assetId: entry.job.assetId } : {}),
          ...(entry.job.clipLabel ? { clipLabel: entry.job.clipLabel } : {}),
          cancelledAtMs: Date.now(),
        };
      } else if (
        includeInterrupted &&
        (entry.status.state === 'queued' || entry.status.state === 'preparing')
      ) {
        state.interrupted[entry.job.sourcePath] = {
          revision: entry.job.revision,
          ...(entry.job.assetId ? { assetId: entry.job.assetId } : {}),
          ...(entry.job.clipLabel ? { clipLabel: entry.job.clipLabel } : {}),
          demanded: entry.demanded,
        };
      }
    }
    return state;
  }

  private enqueuePersist(
    projectRoot: string,
    state: PersistedVideoPreparationState,
  ): Promise<void> {
    this.persistChain = this.persistChain
      .then(() => savePersistedState(projectRoot, state))
      .catch(() => undefined);
    return this.persistChain;
  }

  private async persistCurrentState(): Promise<void> {
    if (!this.persistStateEnabled || !this.projectRoot) return;
    await this.enqueuePersist(this.projectRoot, this.buildPersistedState(false));
  }

  private projectStatus(entry: Entry, now = Date.now()): VideoPreparationStatus {
    const elapsedMs =
      entry.startedAtMs !== null ? Math.max(0, now - entry.startedAtMs) : entry.finishedElapsedMs;
    return {
      ...entry.status,
      elapsedMs,
      consumerCount: entry.consumers.size,
    };
  }

  private toTaskItem(entry: Entry, now = Date.now()): BackgroundTaskItem {
    const state: BackgroundTaskItem['state'] =
      entry.status.state === 'queued' && this.preferences.paused
        ? 'paused'
        : entry.status.state === 'idle'
          ? 'queued'
          : entry.status.state;
    const elapsedMs =
      entry.startedAtMs !== null ? Math.max(0, now - entry.startedAtMs) : entry.finishedElapsedMs;
    return {
      id: `${entry.job.sourcePath}:${entry.job.revision}`,
      assetId: entry.job.assetId,
      clipLabel: entry.job.clipLabel || path.basename(entry.job.sourcePath),
      sourcePath: entry.job.sourcePath,
      revision: entry.job.revision,
      operation: entry.operation,
      state,
      phase: entry.status.phase,
      progress: entry.status.progress ?? null,
      startedAtMs: entry.startedAtMs,
      elapsedMs,
      demanded: entry.demanded,
      consumerCount: entry.consumers.size,
      failureKind: entry.status.failureKind,
      message: entry.status.message,
    };
  }

  private emit() {
    if (this.listeners.size === 0) return;
    const snap = this.snapshot();
    for (const listener of this.listeners) {
      try {
        listener(snap);
      } catch {
        /* Isolate subscriber errors. */
      }
    }
  }

  private pump() {
    if (this.preferences.paused) return;
    const limits = BACKGROUND_RESOURCE_LIMITS[this.preferences.resourcePreset];
    const now = Date.now();
    while (this.runningBackground + this.runningDemanded < limits.maxTotalJobs) {
      let next: Entry | undefined;
      for (const entry of this.entries.values()) {
        if (entry.status.state !== 'queued' || entry.pendingDebounce) continue;
        if (entry.demanded) {
          next = entry;
          break;
        }
        if (
          this.runningBackground < limits.maxBackgroundJobs &&
          (!next || ((entry.visibleUntil ?? 0) > now && (next.visibleUntil ?? 0) <= now))
        ) {
          next = entry;
        }
      }
      if (!next) break;
      if (!this.current(next.job.session)) break;
      void this.run(next, limits);
    }
  }

  private async run(
    entry: Entry,
    limits: (typeof BACKGROUND_RESOURCE_LIMITS)[keyof typeof BACKGROUND_RESOURCE_LIMITS],
  ) {
    const isDemandedSlot = entry.demanded;
    if (isDemandedSlot) this.runningDemanded++;
    else this.runningBackground++;

    const generation = entry.generation;
    const recipeKey = entry.recipeKey;
    const abortController = new AbortController();
    entry.abortController = abortController;
    entry.startedAtMs = Date.now();
    entry.status.state = 'preparing';
    entry.status.phase = 'probing';
    entry.status.progress = null;
    entry.status.failureKind = undefined;
    entry.status.message = undefined;
    this.emit();

    const isStillCurrent = () => {
      const current = this.entries.get(entry.job.sourcePath);
      return Boolean(
        current &&
        current === entry &&
        current.generation === generation &&
        current.recipeKey === recipeKey &&
        this.current(entry.job.session),
      );
    };

    try {
      const result = await this.encode(entry.job, {
        signal: abortController.signal,
        threads: limits.ffmpegThreads,
        priority: limits.processPriority,
        onProgress: (update) => {
          if (!isStillCurrent() || entry.status.state !== 'preparing') return;
          entry.status.phase = update.phase;
          if (update.progress !== undefined) {
            entry.status.progress = Math.max(0, Math.min(1, update.progress));
          }
          this.emit();
        },
      });
      if (entry.deliberatelyCancelled || entry.shuttingDown || !isStillCurrent()) return;
      if (entry.startedAtMs !== null) {
        entry.finishedElapsedMs = Math.max(0, Date.now() - entry.startedAtMs);
        entry.startedAtMs = null;
      }
      entry.timing = result;
      const picture: VideoPreparedPictureSummary = {
        contentHash: result.contentHash,
        width: result.width ?? entry.status.width,
        height: result.height ?? entry.status.height,
        endpointMs: result.endpointMs,
        recipeKey,
      };
      entry.lastValidPicture = picture;
      entry.status = {
        ...entry.status,
        state: 'ready',
        phase: undefined,
        progress: 1,
        failureKind: undefined,
        message: undefined,
        endpointMs: result.endpointMs,
        width: picture.width,
        height: picture.height,
        contentHash: result.contentHash,
        recipeKey,
        pendingReplacement: false,
        lastValidPicture: picture,
      };
    } catch (error) {
      if (entry.deliberatelyCancelled || entry.shuttingDown || !isStillCurrent()) return;
      if (entry.startedAtMs !== null) {
        entry.finishedElapsedMs = Math.max(0, Date.now() - entry.startedAtMs);
        entry.startedAtMs = null;
      }
      const failureKind: MediaFailureKind =
        error instanceof VideoPreparationEncodeError
          ? error.failureKind
          : abortController.signal.aborted
            ? 'cancelled'
            : 'infrastructure';
      if (failureKind === 'cancelled') {
        entry.status = {
          ...entry.status,
          state: 'cancelled',
          phase: undefined,
          progress: null,
          failureKind: 'cancelled',
          message: undefined,
          pendingReplacement: false,
        };
      } else {
        entry.status = {
          ...entry.status,
          state: 'failed',
          phase: undefined,
          progress: null,
          failureKind,
          message: error instanceof Error ? error.message.slice(0, 1024) : String(error),
          pendingReplacement: false,
        };
      }
    } finally {
      if (entry.abortController === abortController) {
        entry.abortController = undefined;
      }
      if (isDemandedSlot) this.runningDemanded = Math.max(0, this.runningDemanded - 1);
      else this.runningBackground = Math.max(0, this.runningBackground - 1);
      this.emit();
      this.pump();
    }
  }
}
