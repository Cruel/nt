import { expect, it, vi } from 'vite-plus/test';
import { VideoImportQueue } from '../../main/services/video-import-queue';

it('admits a batch without waiting and lets one demanded clip overtake a held encode', async () => {
  const started: string[] = [];
  let release!: () => void;
  const held = new Promise<void>((resolve) => {
    release = resolve;
  });
  const queue = new VideoImportQueue(async (job) => {
    started.push(job.sourcePath);
    if (job.sourcePath === 'a') await held;
    if (job.sourcePath === 'bad') throw Error('output exceeds limit');
    return { sampleTimesMs: [0, 40], endpointMs: 80 };
  });
  const job = (sourcePath: string) => ({
    projectRoot: '/project',
    session: 's',
    sourcePath,
    revision: sourcePath,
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
      message: 'output exceeds limit',
    }),
  );
  expect(started).toEqual(['a', 'urgent', 'bad']);
});

it('reports impossible dimensions without dispatching or losing the admitted thumbnail', () => {
  const encode = vi.fn();
  const queue = new VideoImportQueue(encode);
  const job = { projectRoot: '/project', session: 's', sourcePath: 'oversized', revision: 'hash' };
  expect(queue.request(job, false, { width: 8193, height: 90, thumbnail: 'still' })).toMatchObject({
    state: 'failed',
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
