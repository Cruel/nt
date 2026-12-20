import { execFile } from 'node:child_process';
import { mkdir, mkdtemp, readFile, realpath, rm, stat, writeFile } from 'node:fs/promises';
import { isAbsolute, join, relative, resolve } from 'node:path';
import type {
  VideoSourceTimingRequest,
  VideoSourceTimingResult,
} from '../../shared/prepared-media-contracts';
import {
  installedMediaTool,
  inspectMediaTool,
  type MediaTool,
  type MediaToolRunner,
} from './media-preparation-service';

export type VideoToolRunner = (
  executable: string,
  args: readonly string[],
) => ReturnType<MediaToolRunner> | Promise<ReturnType<MediaToolRunner>>;

export const runVideoMediaToolProcess: VideoToolRunner = (executable, args) =>
  new Promise((resolve, reject) => {
    execFile(
      executable,
      [...args],
      { windowsHide: true, maxBuffer: 64 * 1024 * 1024, timeout: 15 * 60_000 },
      (error, stdout, stderr) => {
        if (error)
          reject(
            new Error(
              error.code === 'ERR_CHILD_PROCESS_STDIO_MAXBUFFER'
                ? 'Video timing probe exceeded its diagnostic limit.'
                : error.killed
                  ? 'Video timing probe timed out.'
                  : stderr || error.message,
            ),
          );
        else resolve({ stdout, stderr });
      },
    );
  });

async function probeMedia(tool: MediaTool, args: string[], run: VideoToolRunner) {
  const checks = new Map<string, ReturnType<MediaToolRunner>>();
  for (const args of [
    ['-version'],
    ['-hide_banner', '-encoders'],
    ['-hide_banner', '-protocols'],
  ]) {
    checks.set(args.join(' '), await run(tool.executable, args));
  }
  inspectMediaTool(tool, (_, args) => checks.get(args.join(' '))!);
  return run(tool.executable, ['-nostdin', '-hide_banner', ...args]);
}

export function seconds(milliseconds: number): string {
  return (milliseconds / 1000).toFixed(6).replace(/0+$/u, '').replace(/\.$/u, '');
}

export async function readContainedVideoSource(
  projectRoot: string,
  sourcePath: string,
): Promise<Buffer> {
  if (
    isAbsolute(sourcePath) ||
    sourcePath.includes('\\') ||
    sourcePath.split('/').some((segment) => !segment || segment === '.' || segment === '..')
  )
    throw new Error('Video source must be a safe Project-relative path.');
  const root = await realpath(projectRoot);
  const source = await realpath(resolve(root, sourcePath));
  const contained = relative(root, source);
  if (contained.startsWith('..') || isAbsolute(contained))
    throw new Error('Video source must be contained in the Project.');
  const info = await stat(source);
  if (!info.isFile() || info.size > 512 * 1024 * 1024)
    throw new Error('Video source must be a regular file no larger than 512 MiB.');
  return readFile(source);
}

interface VideoSample {
  timeMs: number;
  durationMs: number | null;
}

// showinfo reports actual presentation timestamps after filtergraph transformations.
// Never reconstruct VFR timing from frame count, average FPS, or encoder progress.
export function readSampleTimes(log: string): VideoSample[] {
  const samples: VideoSample[] = [];
  for (const line of log.split(/\r?\n/u)) {
    if (!line.includes('Parsed_showinfo_') || !line.includes('pts_time:')) continue;
    const match = /\bpts_time:\s*([-+\d.eE]+)/u.exec(line);
    if (!match) throw new Error('FFmpeg reported a frame with an unknown presentation timestamp.');
    const timeMs = Number(match[1]) * 1000;
    const duration = /\bduration_time:\s*([-+\d.eE]+)/u.exec(line);
    const durationMs = duration ? Number(duration[1]) * 1000 : null;
    if (
      !Number.isFinite(timeMs) ||
      (durationMs !== null && (!Number.isFinite(durationMs) || durationMs < 0)) ||
      (samples.length > 0 && timeMs <= samples[samples.length - 1]!.timeMs)
    )
      throw new Error('Prepared video contains non-monotonic or invalid presentation timestamps.');
    samples.push({ timeMs, durationMs });
    if (samples.length > 65_536)
      throw new Error('Prepared video exceeds the native decoder sample limit.');
  }
  if (!samples.length) throw new Error('FFmpeg did not report video presentation timestamps.');
  // Do not silently normalize decoded output PTS: the native WebM reader requires
  // the first *muxed* sample to start at time zero, not merely a relative timeline.
  return samples;
}

function sourceDurationMs(samples: VideoSample[], log: string): number {
  const last = samples.at(-1)!;
  let duration = last.timeMs + (last.durationMs ?? 0);
  if (samples.length > 1 && (!last.durationMs || last.durationMs <= 0))
    duration = last.timeMs + last.timeMs - samples[samples.length - 2]!.timeMs;
  const header = /Duration:\s*(\d+):(\d+):(\d+(?:\.\d+)?)/u.exec(log);
  if (header && !last.durationMs && samples.length === 1) {
    const headerMs = (Number(header[1]) * 3600 + Number(header[2]) * 60 + Number(header[3])) * 1000;
    // Container durations can include trailing presentation hold time.
    if (headerMs > duration) duration = headerMs;
  }
  if (!Number.isFinite(duration) || duration <= 0)
    throw new Error('Cannot determine the video motion endpoint.');
  return Math.round(duration);
}

export function frameDurations(samples: VideoSample[], endpointMs: number): number[] {
  const durations: number[] = [];
  for (let index = 0; index < samples.length; index += 1) {
    const start = Math.round(samples[index]!.timeMs);
    const end = index + 1 < samples.length ? Math.round(samples[index + 1]!.timeMs) : endpointMs;
    if (end <= start)
      throw new Error(
        `Prepared video sample at ${start} ms extends past its ${end} ms endpoint (motion ${endpointMs} ms).`,
      );
    durations.push(end - start);
  }
  return durations;
}

export function sourceTimeline(
  request: VideoSourceTimingRequest,
  sourceSamples: readonly VideoSample[],
  sourceLog: string,
): { filter: string; samples: VideoSample[]; endpointMs: number } {
  if (!request.sourceRange)
    return {
      filter: 'setpts=PTS-STARTPTS',
      samples: [...sourceSamples],
      endpointMs: sourceDurationMs([...sourceSamples], sourceLog),
    };
  const { startMs, endMs } = request.sourceRange;
  let first = 0;
  while (first + 1 < sourceSamples.length && sourceSamples[first + 1]!.timeMs <= startMs)
    first += 1;
  let end = first + 1;
  while (end < sourceSamples.length && sourceSamples[end]!.timeMs < endMs) end += 1;
  const samples = sourceSamples.slice(first, end).map((sample, index) => ({
    ...sample,
    timeMs: index === 0 ? 0 : sample.timeMs - startMs,
  }));
  // Keep the sample already covering the range start, including if it began
  // before that boundary. Later PTS remain relative to the actual range start.
  // An output-level -ss/-t would trim only after the timestamp probe.
  const filter = `setpts=PTS-STARTPTS,select='between(n\\,${first}\\,${end - 1})',setpts='if(eq(N\\,0)\\,0\\,PTS-${seconds(startMs)}/TB)'`;
  return { filter, samples, endpointMs: endMs - startMs };
}

/** Read actual presentation samples for authoring-time rational FPS duplication decisions. */
export async function probeOpaqueVideoTimeline(
  projectRoot: string,
  request: VideoSourceTimingRequest,
  tool: MediaTool = installedMediaTool(),
  run: VideoToolRunner = runVideoMediaToolProcess,
  admittedSourceBytes?: Uint8Array,
): Promise<VideoSourceTimingResult> {
  const sourceBytes =
    admittedSourceBytes ?? (await readContainedVideoSource(projectRoot, request.sourcePath));
  const parent = join(projectRoot, '.noveltea', 'build', 'prepared-media');
  await mkdir(parent, { recursive: true });
  const contained = relative(await realpath(projectRoot), await realpath(parent));
  if (contained.startsWith('..') || isAbsolute(contained))
    throw new Error('Video probe output must be contained in the Project.');
  const directory = await mkdtemp(join(parent, 'probe-'));
  try {
    const source = join(directory, 'source.snapshot');
    await writeFile(source, sourceBytes);
    const probe = await probeMedia(
      tool,
      [
        '-i',
        source,
        '-map',
        '0:v:0',
        '-an',
        '-sn',
        '-dn',
        '-vf',
        'setpts=PTS-STARTPTS,showinfo',
        '-fps_mode',
        'passthrough',
        '-f',
        'null',
        '-',
      ],
      run,
    );
    const timeline = sourceTimeline(request, readSampleTimes(probe.stderr), probe.stderr);
    frameDurations(timeline.samples, timeline.endpointMs);
    return {
      sampleTimesMs: timeline.samples.map((sample) => sample.timeMs),
      endpointMs: timeline.endpointMs,
    };
  } finally {
    await rm(directory, { recursive: true, force: true });
  }
}
