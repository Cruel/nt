import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { expect, it, vi } from 'vite-plus/test';
import {
  VideoImportQueue,
  VideoPreparationEncodeError,
  type VideoPreparationEncodeContext,
  type VideoPreparationJob,
} from '../../main/services/video-import-queue';

it('admits a batch without waiting and lets one demanded clip overtake a held encode', async () => {
  const started: string[] = [];
  let release!: () => void;
  const held = new Promise<void>((resolve) => {
    release = resolve;
  });
  const queue = new VideoImportQueue(async (job) => {
    started.push(job.sourcePath);
    if (job.sourcePath === 'a') await held;
    if (job.sourcePath === 'bad')
      throw new VideoPreparationEncodeError('output exceeds limit', 'output-size-limit');
    return { sampleTimesMs: [0, 40], endpointMs: 80 };
  });
  const job = (sourcePath: string) => ({
    projectRoot: '/project',
    session: 's',
    sourcePath,
    revision: sourcePath,
    assetId: sourcePath,
  });
  for (const name of ['a', 'bad', 'urgent']) queue.request(job(name));
  expect(started).toEqual(['a']);
  expect(queue.request(job('urgent'), true).state).toBe('preparing');
  await vi.waitFor(() => expect(queue.request(job('urgent')).state).toBe('ready'));
  expect(started).toEqual(['a', 'urgent']);
  release();
  await vi.waitFor(() =>
    expect(queue.request(job('bad'))).toMatchObject({
      state: 'failed',
      failureKind: 'output-size-limit',
      message: 'output exceeds limit',
    }),
  );
  expect(started).toEqual(['a', 'urgent', 'bad']);
});

it('waits for a cached clip, but only until encoding starts and only once per clip', async () => {
  const job = (sourcePath: string) => ({
    projectRoot: '/project',
    session: 's',
    sourcePath,
    revision: sourcePath,
  });
  let finish!: () => void;
  let context!: VideoPreparationEncodeContext;
  const queue = new VideoImportQueue(async (_job, next) => {
    context = next;
    await new Promise<void>((resolve) => {
      finish = resolve;
    });
    return { sampleTimesMs: [0], endpointMs: 40 };
  });
  queue.request(job('cached'), true);
  const cached = queue.settle([job('cached')], 60_000);
  finish();
  await cached;
  expect(queue.status(job('cached')).state).toBe('ready');

  await vi.waitFor(() => expect(queue.request(job('new'), true).state).toBe('preparing'));
  const fresh = queue.settle([job('new')], 60_000);
  context.onProgress({ phase: 'encoding', progress: 0 });
  await fresh;
  expect(queue.status(job('new')).state).toBe('preparing');
  context.onProgress({ phase: 'probing' });
  await queue.settle([job('new')], 60_000);
  expect(queue.status(job('new')).state).toBe('preparing');
  finish();
});

it('keeps source display dimensions after preview downscaling and reuses the picture', async () => {
  const encode = vi.fn(async () => ({
    sampleTimesMs: [0],
    endpointMs: 100,
    width: 640,
    height: 360,
  }));
  const queue = new VideoImportQueue(encode);
  const job = { projectRoot: '/project', session: 's', sourcePath: 'source.mp4', revision: 'hash' };
  queue.request(job, false, { width: 1920, height: 1080 });
  await vi.waitFor(() => expect(queue.status(job).state).toBe('ready'));
  expect(queue.request(job, true)).toMatchObject({
    displaySize: { width: 1920, height: 1080 },
    lastValidPicture: { width: 640, height: 360 },
  });
  expect(encode).toHaveBeenCalledOnce();
});

it('reports impossible dimensions without dispatching or losing the admitted thumbnail', () => {
  const encode = vi.fn();
  const queue = new VideoImportQueue(encode);
  const job = { projectRoot: '/project', session: 's', sourcePath: 'oversized', revision: 'hash' };
  expect(queue.request(job, false, { width: 8193, height: 90, thumbnail: 'still' })).toMatchObject({
    state: 'failed',
    failureKind: 'invalid-content',
    thumbnail: 'still',
  });
  expect(encode).not.toHaveBeenCalled();
});

it('does not repopulate previously invalidated entries or accept an old revision on completion', async () => {
  let release!: () => void;
  const held = new Promise<void>((resolve) => {
    release = resolve;
  });
  const queue = new VideoImportQueue(async () => {
    await held;
    return { sampleTimesMs: [0], endpointMs: 30 };
  });
  const job = { projectRoot: '/project', session: 's', sourcePath: 'video', revision: 'original' };
  queue.request(job);
  queue.invalidate();
  release();
  await held;
  expect(queue.status(job).state).toBe('idle');
  expect(queue.timing({ ...job, revision: 'changed' })).toBeUndefined();
});

it('enforces Low, Balanced, and Maximum resource presets and global pause/resume', async () => {
  const threadsSeen: number[] = [];
  const started: string[] = [];
  const gates = new Map<string, () => void>();
  const queue = new VideoImportQueue(async (job, ctx: VideoPreparationEncodeContext) => {
    started.push(job.sourcePath);
    threadsSeen.push(ctx.threads);
    await new Promise<void>((resolve) => {
      gates.set(job.sourcePath, resolve);
    });
    return { sampleTimesMs: [0, 33], endpointMs: 66 };
  });
  const makeJob = (name: string): VideoPreparationJob => ({
    projectRoot: '/project',
    session: 's',
    sourcePath: name,
    revision: name,
    assetId: name,
  });

  // Global pause prevents new jobs from starting.
  queue.setPaused(true);
  queue.request(makeJob('clip-1'));
  queue.request(makeJob('clip-2'));
  expect(started).toEqual([]);
  expect(queue.snapshot('s')).toMatchObject({
    paused: true,
    activeCount: 0,
    queuedCount: 2,
  });

  // Low preset runs 1 job with 1 thread even when a second clip is demanded.
  queue.setPreferences({ resourcePreset: 'low', paused: false });
  expect(started).toEqual(['clip-1']);
  expect(threadsSeen).toEqual([1]);
  queue.request(makeJob('clip-2'), true);
  expect(started).toEqual(['clip-1']);

  // Switching to Maximum allows 2 background encodes (4 total) with 4 threads.
  queue.setPreferences({ resourcePreset: 'maximum', paused: false });
  expect(started).toEqual(['clip-1', 'clip-2']);
  expect(threadsSeen).toEqual([1, 4]);

  gates.get('clip-1')?.();
  gates.get('clip-2')?.();
  await vi.waitFor(() => expect(queue.snapshot('s').readyCount).toBe(2));
});

it('cancels only the relevant consumer and stops underlying work when no consumer remains', async () => {
  let aborted = false;
  let release!: () => void;
  const queue = new VideoImportQueue(async (_job, ctx) => {
    ctx.signal.addEventListener('abort', () => {
      aborted = true;
    });
    await new Promise<void>((resolve) => {
      release = resolve;
      ctx.signal.addEventListener('abort', () => resolve(), { once: true });
    });
    if (ctx.signal.aborted) {
      throw new VideoPreparationEncodeError('Video preparation was cancelled.', 'cancelled');
    }
    return { sampleTimesMs: [0, 40], endpointMs: 80 };
  });
  const job: VideoPreparationJob = {
    projectRoot: '/project',
    session: 's',
    sourcePath: 'assets/video/shared.mp4',
    revision: 'rev-shared',
    assetId: 'shared',
  };

  queue.request(job, false, undefined, 'stage-a');
  queue.request(job, true, undefined, 'stage-b');
  expect(queue.status(job).consumerCount).toBe(2);

  // Cancelling only consumer A keeps the underlying encode running for consumer B.
  const afterFirst = queue.cancelConsumer(job, 'stage-a');
  expect(afterFirst.state).toBe('preparing');
  expect(afterFirst.consumerCount).toBe(1);
  expect(aborted).toBe(false);

  // Cancelling consumer B stops the underlying encode and marks it cancelled.
  const afterSecond = queue.cancelConsumer(job, 'stage-b');
  expect(afterSecond.state).toBe('cancelled');
  expect(aborted).toBe(true);
  release();

  // Subsequent passive or stage reopen requests do not auto-restart deliberately cancelled work.
  expect(queue.request(job, true, undefined, 'stage-reopen').state).toBe('cancelled');

  // Explicit resume restarts the clip cleanly.
  aborted = false;
  expect(queue.resume(job).state).toBe('preparing');
  release();
  await vi.waitFor(() => expect(queue.status(job).state).toBe('ready'));
});

it('persists deliberate cancellations and requeues interrupted jobs across shutdown and reopen', async () => {
  const root = await mkdtemp(path.join(tmpdir(), 'noveltea-video-queue-state-'));
  try {
    const startedFirstRun: string[] = [];
    const abortedClips: string[] = [];
    const gates = new Map<string, () => void>();
    const makeEncode =
      (startedLog: string[]) =>
      async (job: VideoPreparationJob, ctx: VideoPreparationEncodeContext) => {
        startedLog.push(job.sourcePath);
        if (job.sourcePath === 'assets/video/done.mp4') {
          return { sampleTimesMs: [0, 33], endpointMs: 66 };
        }
        await new Promise<void>((resolve) => {
          gates.set(job.sourcePath, resolve);
          ctx.signal.addEventListener(
            'abort',
            () => {
              abortedClips.push(job.sourcePath);
              resolve();
            },
            { once: true },
          );
        });
        if (ctx.signal.aborted) {
          throw new VideoPreparationEncodeError('Video preparation was cancelled.', 'cancelled');
        }
        return { sampleTimesMs: [0, 33], endpointMs: 66 };
      };

    const queue1 = new VideoImportQueue(makeEncode(startedFirstRun), () => true, {
      persistState: true,
    });
    const assets: Record<string, { revision: string; assetId: string; clipLabel: string }> = {
      'assets/video/done.mp4': { revision: 'rev-done', assetId: 'done', clipLabel: 'done.mp4' },
      'assets/video/cancelled.mp4': {
        revision: 'rev-cancel',
        assetId: 'cancelled',
        clipLabel: 'cancelled.mp4',
      },
      'assets/video/interrupted.mp4': {
        revision: 'rev-interrupt',
        assetId: 'interrupted',
        clipLabel: 'interrupted.mp4',
      },
    };
    const jobFor = (sourcePath: string, session: string): VideoPreparationJob => ({
      projectRoot: root,
      session,
      sourcePath,
      revision: assets[sourcePath]!.revision,
      assetId: assets[sourcePath]!.assetId,
      clipLabel: assets[sourcePath]!.clipLabel,
    });

    queue1.request(jobFor('assets/video/done.mp4', 'session-1'));
    await vi.waitFor(() =>
      expect(queue1.status(jobFor('assets/video/done.mp4', 'session-1')).state).toBe('ready'),
    );

    queue1.request(jobFor('assets/video/cancelled.mp4', 'session-1'));
    queue1.cancel(jobFor('assets/video/cancelled.mp4', 'session-1'));
    queue1.request(jobFor('assets/video/interrupted.mp4', 'session-1'), true);
    expect(queue1.status(jobFor('assets/video/interrupted.mp4', 'session-1')).state).toBe(
      'preparing',
    );

    // Shutdown promptly terminates active work and persists interrupted vs. cancelled state.
    await queue1.shutdown();
    expect(abortedClips).toContain('assets/video/interrupted.mp4');

    // Reopen in a fresh queue instance.
    const startedReopen: string[] = [];
    const queue2 = new VideoImportQueue(makeEncode(startedReopen), () => true, {
      persistState: true,
    });
    const restored = await queue2.restoreProjectState(
      'session-2',
      root,
      (sourcePath) => assets[sourcePath] ?? null,
    );
    expect(restored).toEqual({ restoredCancelled: 1, requeuedInterrupted: 1 });
    expect(queue2.status(jobFor('assets/video/cancelled.mp4', 'session-2')).state).toBe(
      'cancelled',
    );
    expect(startedReopen).toEqual(['assets/video/interrupted.mp4']);

    // Bulk resume (used by Play / Export) restarts cancelled jobs cleanly.
    expect(queue2.resumeCancelled('session-2')).toBe(1);
    expect(queue2.cancelledAssets('session-2')).toEqual([]);
    await queue2.shutdown();
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});

it('coalesces rapid settings edits, retains last valid picture, and ignores export-only edits', async () => {
  vi.useFakeTimers();
  try {
    const encodes: { maxWidth?: number; maxHeight?: number }[] = [];
    const queue = new VideoImportQueue(
      async (job) => {
        encodes.push({ maxWidth: job.maxWidth, maxHeight: job.maxHeight });
        return {
          sampleTimesMs: [0, 40],
          endpointMs: 80,
          width: job.maxWidth ?? 1280,
          height: job.maxHeight ?? 720,
          contentHash: `${job.maxWidth ?? 1280}`.padEnd(64, 'a'),
        };
      },
      () => true,
      200,
    );
    const baseJob = {
      projectRoot: '/project',
      session: 's',
      sourcePath: 'assets/video/shot.mp4',
      revision: 'rev1',
      maxWidth: 1280,
      maxHeight: 720,
    };

    queue.request(baseJob, true);
    await vi.runAllTimersAsync();
    const initial = queue.status(baseJob);
    expect(initial.state).toBe('ready');
    expect(initial.pendingReplacement).toBe(false);
    expect(encodes).toHaveLength(1);

    // Export-only change (identical working bounds) must leave working media alone.
    const sameWorking = queue.request({ ...baseJob }, false, undefined, { debounce: true });
    expect(sameWorking.state).toBe('ready');
    expect(sameWorking.pendingReplacement).toBe(false);
    await vi.advanceTimersByTimeAsync(500);
    expect(encodes).toHaveLength(1);

    // Rapid working-bound edits coalesce into a single replacement while retaining lastValidPicture.
    const edit1 = queue.request({ ...baseJob, maxWidth: 854, maxHeight: 480 }, false, undefined, {
      debounce: true,
    });
    expect(edit1.state).toBe('queued');
    expect(edit1.pendingReplacement).toBe(true);
    expect(edit1.lastValidPicture?.width).toBe(1280);

    await vi.advanceTimersByTimeAsync(100);
    const edit2 = queue.request({ ...baseJob, maxWidth: 640, maxHeight: 360 }, false, undefined, {
      debounce: true,
    });
    expect(edit2.pendingReplacement).toBe(true);
    expect(edit2.lastValidPicture?.width).toBe(1280);
    expect(encodes).toHaveLength(1);

    await vi.advanceTimersByTimeAsync(250);
    expect(encodes).toEqual([
      { maxWidth: 1280, maxHeight: 720 },
      { maxWidth: 640, maxHeight: 360 },
    ]);
    const settled = queue.status({ ...baseJob, maxWidth: 640, maxHeight: 360 });
    expect(settled.state).toBe('ready');
    expect(settled.pendingReplacement).toBe(false);
    expect(settled.width).toBe(640);
  } finally {
    vi.useRealTimers();
  }
});

it('prevents an outdated in-flight encode from overwriting a newer replacement', async () => {
  const resolvers: Array<() => void> = [];
  const queue = new VideoImportQueue(
    (job) =>
      new Promise((resolve) => {
        resolvers.push(() =>
          resolve({
            sampleTimesMs: [0],
            endpointMs: 40,
            width: job.maxWidth ?? 1280,
            height: job.maxHeight ?? 720,
            contentHash: `${job.maxWidth ?? 1280}`.padEnd(64, 'b'),
          }),
        );
      }),
    () => true,
    0,
  );
  const jobA = {
    projectRoot: '/project',
    session: 's',
    sourcePath: 'assets/video/race.mp4',
    revision: 'rev1',
    maxWidth: 854,
    maxHeight: 480,
  };
  const jobB = { ...jobA, maxWidth: 640, maxHeight: 360 };

  queue.request(jobA, true);
  queue.request(jobB, true);
  expect(resolvers).toHaveLength(2);

  // Newer replacement finishes first, then older encode finishes late.
  resolvers[1]!();
  await vi.waitFor(() => expect(queue.status(jobB).state).toBe('ready'));
  expect(queue.status(jobB).width).toBe(640);

  resolvers[0]!();
  await Promise.resolve();
  expect(queue.status(jobB).state).toBe('ready');
  expect(queue.status(jobB).width).toBe(640);
});

it('supersedes outdated work on source replacement without invalidating unaffected cached videos', async () => {
  const aborted: string[] = [];
  const gates = new Map<string, () => void>();
  const queue = new VideoImportQueue(
    async (job, ctx) => {
      if (job.assetId === 'untouched') {
        return { sampleTimesMs: [0], endpointMs: 1000, width: 1280, height: 720 };
      }
      await new Promise<void>((resolve) => {
        gates.set(`${job.sourcePath}:${job.revision}`, resolve);
        ctx.signal.addEventListener(
          'abort',
          () => {
            aborted.push(`${job.sourcePath}:${job.revision}`);
          },
          { once: true },
        );
      });
      return {
        sampleTimesMs: [0],
        endpointMs: job.revision === 'rev-v2' ? 2000 : 5000,
        width: job.revision === 'rev-v2' ? 640 : 1920,
        height: job.revision === 'rev-v2' ? 360 : 1080,
      };
    },
    () => true,
    0,
  );

  const untouched: VideoPreparationJob = {
    projectRoot: '/project',
    session: 's',
    assetId: 'untouched',
    sourcePath: 'assets/video/untouched.mp4',
    revision: 'rev-keep',
  };
  const v1: VideoPreparationJob = {
    projectRoot: '/project',
    session: 's',
    assetId: 'hero',
    sourcePath: 'assets/video/hero-v1.mp4',
    revision: 'rev-v1',
  };
  const v2: VideoPreparationJob = {
    projectRoot: '/project',
    session: 's',
    assetId: 'hero',
    sourcePath: 'assets/video/hero-v2.mp4',
    revision: 'rev-v2',
  };

  queue.request(untouched, false);
  await vi.waitFor(() => expect(queue.status(untouched).state).toBe('ready'));

  queue.request(v1, true);
  expect(queue.status(v1).state).toBe('preparing');

  // Replace Source with a new path & revision: v1 is aborted and superseded, untouched stays ready.
  queue.request(v2, true);
  expect(aborted).toEqual(['assets/video/hero-v1.mp4:rev-v1']);
  expect(queue.status(untouched).state).toBe('ready');

  gates.get('assets/video/hero-v2.mp4:rev-v2')!();
  await vi.waitFor(() => expect(queue.status(v2).state).toBe('ready'));
  expect(queue.status(v2).endpointMs).toBe(2000);

  // Prior work finishing late must not publish or disturb v2 or untouched.
  gates.get('assets/video/hero-v1.mp4:rev-v1')!();
  await Promise.resolve();
  expect(queue.status(v1).state).toBe('idle');
  expect(queue.status(v2).state).toBe('ready');
  expect(queue.status(v2).endpointMs).toBe(2000);
  expect(queue.status(untouched).state).toBe('ready');
});
